#include "documents.h"
#include "domain.h"
#include <QApplication>
#include <QJsonArray>
#include <cmath>
#include <iostream>
#include <map>
#include <stdexcept>
using namespace shadowlogis;
namespace {
void require(bool ok,const char *message) { if(!ok) throw std::runtime_error(message); }
struct Printed { QString text; double x,y; };
// Minimal printer: accepts only commands listed in the ML320 Turbo user guide.
QList<Printed> interpret(const QByteArray &data,bool epson) {
    QList<Printed> out; double x=0,y=0,advance=7.2; bool condensed=false; int forms=0; double base=7.2;
    for(int i=0;i<data.size();++i) {
        const auto c=uchar(data[i]);
        require(c!=17 && c!=19,"DC1/DC3 reached the printer");
        if(c==27) {
            const char n=data[++i];
            if(n=='J') y+=uchar(data[++i])/3.0;
            else if(n=='C') { require(data[i+1]==0 && data[i+2]==12,"Form length must be 12 inches"); i+=2; }
            else if(n=='g') base=4.8;
            else if(n=='E' || n=='F') {}
            else if(epson && n=='P') base=7.2;
            else if(epson && n=='M') base=6;
            else if(epson && (n=='@' || n=='O')) {}
            else if(epson && (n=='x' || n=='k' || n=='p')) ++i;
            else if(!epson && n==':') base=6;
            else if(!epson && (n=='5' || n=='P')) ++i;
            else throw std::runtime_error("Command is not in the selected emulation");
        } else if(c==18) { condensed=false; if(!epson) base=7.2; }
        else if(c==15) { require(std::abs(base-7.2)<.01,"Condensed print must start from 10 cpi"); condensed=true; }
        else if(c=='\r') x=0;
        else if(c=='\f') { ++forms; require(i==data.size()-1,"Form feed must end the job"); }
        else if(c==24) require(!epson && i==0,"Unexpected cancel");
        else {
            require(c>=32 && c<127,"Unexpected printer byte"); advance=condensed ? 4.2 : base;
            if(c!=' ') { if(out.isEmpty() || std::abs(out.last().y-y)>.01 || std::abs(out.last().x+out.last().text.size()*advance-x)>.1) out.append({{},x,y}); out.last().text+=char(c); }
            x+=advance; require(x<=576.6,"Print passed the 8-inch carriage");
        }
    }
    require(forms==1,"Exactly one form per job"); return out;
}
}
int main(int argc,char **argv) {
    QApplication app(argc,argv);
    try {
        Record awb; awb.source="AWB.TPS";
        for(const auto &key : airCargoKeys()) awb.values[key]=QJsonArray{"0","0","0","0","0","0"};
        const auto set=[&](const char *key,const QJsonValue &value) { awb.values[QString("AWB:")+key]=value; };
        set("AWB_NUMBER","057-1234-5675"); set("AIRPORT_FROM","ORD"); set("SHIPPER_ARRAY",QJsonArray{"SHIPPERNAME","ROAD"});
        set("CONSIGNEE_ARRAY",QJsonArray{QString::fromUtf8("MONTRÉAL")}); set("HANDLING_INFORMATION","HANDLING");
        set("KG_LB",QJsonArray{"K","","","","",""}); set("NUMBER_OF_PIECES",QJsonArray{"2","0","0","0","0","0"}); set("GROSS_WEIGHT",QJsonArray{"150","0","0","0","0","0"});
        AirWaybillContext context; context.issuer="AIRLINE"; context.destination="PARIS";
        AirWaybillPrintOptions options; options.preprintedContinuous=true;
        for(bool epson : {false,true}) {
            const auto emulation=epson ? PrinterEmulation::EpsonFx : PrinterEmulation::IbmProprinter;
            // Every offset that fits must be clean, including -25 mm, whose
            // driver bitmap placed rows at byte 19 (DC3, print suppress).
            for(double offset : {-25.,-24.25,-22.,-20.}) {
                options.horizontalOffsetMm=offset; const double shift=offset*72/25.4;
                std::map<QString,Printed> found;
                for(const auto &p : interpret(airWaybillPrinterData(awb,context,options,emulation),epson)) found[p.text]=p;
                const auto at=[&](const char *text,double x,double top,double bottom) {
                    require(found.count(text),text); const auto p=found[text];
                    if(std::abs(p.x-(x+shift))>.7 || p.y<top || p.y>bottom)
                        throw std::runtime_error(QString("%1 is outside its form position: x=%2 y=%3 at offset %4 mm").arg(text).arg(p.x-shift).arg(p.y).arg(offset).toStdString());
                };
                at("057",92,80,102); at("1234-5675",92+8*7.2,80,102);
                at("SHIPPERNAME",92+1/3.,95,135); at("MONTREAL",92+1/3.,165,205);
                at("AIRLINE",359,148,165); at("PARIS",94,374,389); at("HANDLING",94,398,415); at("K",172,460,485);
            }
        }
        const auto rejects=[&](const char *expected) {
            try { airWaybillPrinterData(awb,context,options,PrinterEmulation::EpsonFx); }
            catch(const std::exception &e) { return QString::fromUtf8(e.what()).contains(expected); }
            return false;
        };
        options.horizontalOffsetMm=0; require(rejects("8-inch"),"Text beyond the carriage must be rejected");
        options.horizontalOffsetMm=-25; set("HANDLING_INFORMATION",QString::fromUtf8("東京")); require(rejects("no character"),"Unsupported characters must be rejected");
        return 0;
    } catch(const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
}
