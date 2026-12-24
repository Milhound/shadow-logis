#include "dotmatrix.h"
#include <QFile>
#include <QProcess>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace shadowlogis {
namespace {
constexpr char Esc=27;
constexpr double HeadWidth=8*72;
QByteArray printable(const QString &text) {
    // Printer code pages depend on its menu. Accents fall back to base letters.
    QByteArray out;
    for (const QChar c : text.normalized(QString::NormalizationForm_KD)) {
        if (c.category()==QChar::Mark_NonSpacing) continue;
        const auto u=c.unicode();
        if (u==0x2013 || u==0x2014 || u==0x2212) out+='-';
        else if (u==0x2018 || u==0x2019) out+='\'';
        else if (u==0x201c || u==0x201d) out+='"';
        else if (c.isSpace()) out+=' ';
        else if (u>=32 && u<127) out+=char(u);
        else throw std::runtime_error(("The dot-matrix printer font has no character \""+QString(c)+"\" in: "+text).toStdString());
    }
    while (out.endsWith(' ')) out.chop(1);
    return out;
}
class Encoder {
public:
    explicit Encoder(PrinterEmulation emulation) : epson(emulation==PrinterEmulation::EpsonFx) {
        if (epson) { command("@"); command("x1"); command("k0"); command(QByteArray("p0")); command("O"); }
        else { data+=char(24); command("50"); command("P0"); }
        command(QByteArray("C\0\x0c",3)); // 12-inch form, starting at the current top of form.
    }
    void pitch(int cpi) {
        data+=char(18); // DC2 cancels condensed print in both emulations.
        if (epson) command(cpi==12 ? "M" : cpi==15 ? "g" : "P");
        else if (cpi==12) command(":");
        else if (cpi==15) command("g");
        if (cpi==17) data+=char(15);
    }
    void feed(int units) { // 1/216 inch
        while (units>0) {
            int n=std::min(units,200);
            if (n==17 || n==19) --n; // Never send DC1/DC3, even as a parameter.
            command(QByteArray("J")+char(n)); units-=n;
        }
    }
    void moveTo(int units) { // 1/120 inch from the first column, using spaces only
        data+='\r';
        for (int twelve=0;twelve<6;++twelve) for (int fifteen=0;fifteen<6;++fifteen) {
            const int rest=units-10*twelve-8*fifteen;
            if (rest<0 || rest%12) continue;
            if (rest) { pitch(10); data+=QByteArray(rest/12,' '); }
            if (twelve) { pitch(12); data+=QByteArray(twelve,' '); }
            if (fifteen) { pitch(15); data+=QByteArray(fifteen,' '); }
            return;
        }
        throw std::runtime_error("Text starts too close to the printer's first column. Move the horizontal offset right.");
    }
    void write(const QByteArray &text,int cpi,bool bold) {
        pitch(cpi); if (bold) command("E");
        data+=text; if (bold) command("F");
    }
    QByteArray finish() { data+='\r'; data+='\f'; return data; }
private:
    QByteArray data;
    bool epson;
    void command(const QByteArray &bytes) { data+=Esc; data+=bytes; }
};
}

QByteArray encodeDotMatrixForm(QList<PlacedText> items, PrinterEmulation emulation) {
    std::stable_sort(items.begin(),items.end(),[](const auto &a,const auto &b) { return a.baseline<b.baseline; });
    Encoder out(emulation); int paper=0; double row=-100;
    for (const auto &item : items) {
        const auto text=printable(item.text); if (text.trimmed().isEmpty()) continue;
        // Largest resident pitch that fits the space reserved on the form.
        int cpi=0; double width=0;
        for (const auto &[candidate,actual] : {std::pair{10,10.0},{12,12.0},{15,15.0},{17,120/7.0}}) {
            if (candidate==10 && !item.bold) continue;
            width=text.size()*72/actual;
            if (width<=item.right-item.left+.5) { cpi=candidate; break; }
        }
        if (!cpi) throw std::runtime_error(("Text does not fit its box in the printer's fonts; shorten it: "+item.text).toStdString());
        double x=item.left;
        if (item.alignment & Qt::AlignRight) x=item.right-width;
        else if (item.alignment & Qt::AlignHCenter) x=(item.left+item.right-width)/2;
        const int column=int(std::lround(x*60/72))*2;
        if (column<0) throw std::runtime_error("Text starts left of the printer's first column. Move the horizontal offset right.");
        if (column*72/120.0+width>HeadWidth+.5)
            throw std::runtime_error("Text extends past the printer's 8-inch print width. The first column is usually about 1 inch in from the edge of 9.5-inch paper; try a horizontal offset near -25 mm.");
        if (item.baseline-row>1.5) row=item.baseline; // Share one pass per printed row.
        const int target=std::max(0,int(std::lround((row-7)*3))); // Baseline to top of a 7-dot character.
        if (target>=12*216) throw std::runtime_error("Text falls below the 12-inch form.");
        out.moveTo(0); out.feed(target-paper); paper=std::max(paper,target);
        out.moveTo(column); out.write(text,cpi,item.bold);
    }
    return out.finish();
}

bool rawPrintingAvailable() {
#ifdef Q_OS_WIN
    return false;
#else
    return QFile::exists("/usr/bin/lp");
#endif
}

void sendRawPrintJob(const QByteArray &data, const QString &printer, const QString &title) {
    if (!rawPrintingAvailable()) throw std::runtime_error("Direct text printing is not available on this computer.");
    if (printer.isEmpty()) throw std::runtime_error("Choose a printer.");
    QProcess lp; lp.start("/usr/bin/lp",{"-d",printer,"-o","raw","-t",title});
    if (!lp.waitForStarted(5000)) throw std::runtime_error("The print command could not start.");
    lp.write(data); lp.closeWriteChannel();
    if (!lp.waitForFinished(30000)) { lp.kill(); lp.waitForFinished(2000); throw std::runtime_error("The print command did not finish. Check the print queue before trying again."); }
    if (lp.exitStatus()!=QProcess::NormalExit || lp.exitCode()!=0)
        throw std::runtime_error(("The printer queue rejected the job: "+QString::fromLocal8Bit(lp.readAllStandardError()).trimmed()).toStdString());
}
}
