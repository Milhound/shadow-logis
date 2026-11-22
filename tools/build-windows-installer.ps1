# Package the verified deployment produced by build-windows.ps1.
[CmdletBinding()]
param(
    [string]$Stage,
    [string]$Wix = 'wix.exe',
    [string]$Destination,
    [version]$MinimumRuntimeVersion = '14.44.35208.0'
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Invoke-Checked {
    param([string]$Program, [string[]]$Arguments)
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Program failed with exit code $LASTEXITCODE" }
}

$Project = Split-Path -Parent $PSScriptRoot
$PackageRoot = Join-Path $Project 'package'
if (!$Stage) { $Stage = Join-Path $PackageRoot 'windows' }
$Stage = (Resolve-Path -LiteralPath $Stage).Path
Invoke-Checked 'python.exe' @((Join-Path $PSScriptRoot 'verify_windows_bundle.py'), $Stage)

$VersionOutput = & (Join-Path $Stage 'bin/shadow-logis-cli.exe') --version
if ($LASTEXITCODE -ne 0 -or $VersionOutput -notmatch '\b([0-9]+\.[0-9]+\.[0-9]+)\s*$') {
    throw 'Could not read the application version from the deployment.'
}
$AppVersion = $Matches[1]
$AppIcon = Join-Path $Project 'native/branding/app-icon.ico'
$Authoring = Join-Path $Project 'native/windows'
if (!$Destination) { $Destination = Join-Path $PackageRoot "windows-installer-$AppVersion" }
if (Test-Path -LiteralPath $Destination) { throw "Installer output already exists at $Destination" }

$Work = Join-Path $PackageRoot ('.windows-installer-' + [guid]::NewGuid().ToString('N'))
$Output = Join-Path $Work 'output'
New-Item -ItemType Directory -Path $Output -Force | Out-Null
$Redist = Join-Path $Work 'vc_redist.x64.exe'
Invoke-Checked 'curl.exe' @('--fail', '--location', '--silent', '--show-error',
    '--output', $Redist, 'https://aka.ms/vc14/vc_redist.x64.exe')
$Signature = Get-AuthenticodeSignature -LiteralPath $Redist
if ($Signature.Status -ne 'Valid' -or $Signature.SignerCertificate.Subject -notmatch '(^|, )O=Microsoft Corporation(,|$)') {
    throw 'The Visual C++ Redistributable did not have a valid Microsoft signature.'
}
$VersionInfo = (Get-Item -LiteralPath $Redist).VersionInfo
$RedistVersion = [version]::new($VersionInfo.FileMajorPart, $VersionInfo.FileMinorPart,
    $VersionInfo.FileBuildPart, $VersionInfo.FilePrivatePart)
if ($RedistVersion -lt $MinimumRuntimeVersion) {
    throw "Microsoft supplied runtime $RedistVersion but the package requires $MinimumRuntimeVersion."
}

$Msi = Join-Path $Output "Shadow-Logis-${AppVersion}-x64.msi"
$Setup = Join-Path $Output "Shadow-Logis-${AppVersion}-x64-Setup.exe"
Invoke-Checked $Wix @('build', '-arch', 'x64', '-d', "Stage=$Stage",
    '-d', "AppVersion=$AppVersion", '-d', "AppIcon=$AppIcon",
    '-pdb', (Join-Path $Work 'installer.wixpdb'), '-o', $Msi, (Join-Path $Authoring 'installer.wxs'))
Invoke-Checked $Wix @('build', '-arch', 'x64', '-ext', 'WixToolset.BootstrapperApplications.wixext',
    '-ext', 'WixToolset.Util.wixext', '-d', "AppVersion=$AppVersion", '-d', "AppIcon=$AppIcon",
    '-d', "Msi=$Msi", '-d', "Redist=$Redist", '-d', "MinimumRuntimeVersion=$MinimumRuntimeVersion",
    '-pdb', (Join-Path $Work 'setup.wixpdb'), '-o', $Setup, (Join-Path $Authoring 'setup.wxs'))
Move-Item -LiteralPath $Output -Destination $Destination
Get-FileHash -LiteralPath (Join-Path $Destination (Split-Path -Leaf $Msi)),
    (Join-Path $Destination (Split-Path -Leaf $Setup))
