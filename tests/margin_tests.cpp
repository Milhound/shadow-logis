// Every laser document keeps at least a quarter inch clear on all four sides.
#include "fixtures.h"
#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QImage>
#include <QPainter>
#include <QPdfDocument>
#include <functional>
#include <iostream>
using namespace shadowlogis;
int main(int argc,char **argv) {
    QApplication app(argc,argv);
    try {
        QTemporaryDir temp; const auto folder=argc==2 ? QString::fromLocal8Bit(argv[1]) : temp.path(); QDir().mkpath(folder);
        const auto db=temp.filePath("margins.sqlite"); createSyntheticWorkspace(db); Store store(db);
        Record booking; for(const auto &r : store.records({"BOOKING.TPS"})) if(recordReference(r)=="TEST-GOODS") booking=r;
        QImage picture(280,150,QImage::Format_RGB32); picture.fill(QColor("#1040c0")); QByteArray png; { QBuffer buffer(&png); buffer.open(QIODevice::WriteOnly); picture.save(&buffer,"PNG"); }
        const QJsonObject profile{{"company_name","Example Logistics and International Freight Forwarding"},{"address","Example Business Park\nBuilding 7\n100 Example Street\nSuite 200\nSample City, TX 77001\nUnited States"},
            {"contact_name","Example Contact"},{"phone","555-0100"},{"email","contact@example.invalid"},{"logo_png",QString::fromLatin1(png.toBase64())}};
        const auto document=[&](const char *source) { return store.record(store.save(documentFromBooking(booking,store.blankRecord(source)))); };
        const auto bill=document("OBL.TPS"),dock=document("DODR.TPS"),certificate=document("CERTORGN.TPS"),awb=document("AWB.TPS");
        auto draft=store.blankRecord("SIGHT.TPS"); draft.values["SIG:REFERENCE_NUMBER"]="TEST-GOODS"; draft.values["SIG:USAMOUNT"]="100.00";
        const QList<QPair<QString,std::function<void(const QString &)>>> outputs{
            {"dock-receipt",[&](const QString &p) { exportDockReceipt(dock,p,store.cargoLines(dock)); }},
            {"dock-receipt-logo",[&](const QString &p) { exportDockReceipt(withCompanyBranding(dock,profile),p,store.cargoLines(dock)); }},
            {"ocean-bill",[&](const QString &p) { OceanBillPrintOptions full; full.textOnly=false; exportOceanBillOfLading(bill,p,store.cargoLines(bill),full); }},
            {"truck-bill",[&](const QString &p) { exportVicsBillOfLading(bill,p,store.cargoLines(bill)); }},
            {"certificate",[&](const QString &p) { exportCertificateOfOrigin(certificate,p,store.cargoLines(certificate),{}); }},
            {"air-waybill",[&](const QString &p) { exportAirWaybill(awb,p,airWaybillContext(store,awb)); }},
            {"sight-draft",[&](const QString &p) { exportSightDraft(draft,p); }}};
        bool good=true;
        for(const auto &[name,write] : outputs) {
            const auto path=folder+"/"+name+".pdf"; write(path); QPdfDocument pdf; if(pdf.load(path)!=QPdfDocument::Error::None) throw std::runtime_error("PDF did not load");
            for(int number=0;number<pdf.pageCount();++number) {
                const auto size=(pdf.pagePointSize(number)*2).toSize(); const auto drawn=pdf.render(number,size); // 144 dpi
                QImage page(size,QImage::Format_RGB32); page.fill(Qt::white); { QPainter paint(&page); paint.drawImage(0,0,drawn); }
                int left=size.width(),top=size.height(),right=-1,bottom=-1;
                for(int y=0;y<size.height();++y) for(int x=0;x<size.width();++x) if(qGray(page.pixel(x,y))<200) { left=std::min(left,x); right=std::max(right,x); top=std::min(top,y); bottom=std::max(bottom,y); }
                const QList<int> margins{top,left,size.height()-1-bottom,size.width()-1-right}; bool ok=right>=0; for(const int margin : margins) ok&=margin>=36;
                std::cout<<(ok ? "ok  " : "LOW ")<<name.toStdString()<<" p"<<number+1<<" top/left/bottom/right in:"; for(const int margin : margins) std::cout<<' '<<margin/144.0; std::cout<<'\n'; good&=ok;
            }
        }
        if(!good) throw std::runtime_error("A laser document prints within a quarter inch of the paper edge.");
        std::cout<<"PASS: quarter-inch margins\n"; return 0;
    } catch(const std::exception &e) { std::cerr<<"FAILED: "<<e.what()<<'\n'; return 1; }
}
