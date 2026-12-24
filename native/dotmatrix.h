#pragma once
#include <QByteArray>
#include <QList>
#include <QString>

namespace shadowlogis {
enum class PrinterEmulation { IbmProprinter, EpsonFx };
// One line of text in the physical points of the 9.5 x 12 inch form.
struct PlacedText {
    QString text;
    double left=0, right=0, baseline=0;
    Qt::Alignment alignment=Qt::AlignLeft;
    bool bold=false;
};
// Encodes text with the printer's own fonts for a narrow-carriage OKI ML320
// Turbo. x=0 is the printhead's first column; no graphics are ever sent.
QByteArray encodeDotMatrixForm(QList<PlacedText> items, PrinterEmulation emulation);
// Sends bytes unfiltered to a CUPS queue (macOS and Linux).
bool rawPrintingAvailable();
void sendRawPrintJob(const QByteArray &data, const QString &printer, const QString &title);
}
