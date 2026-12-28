// Shipment duplication, through the store and the actual dialog, on synthetic data.
#define SHADOW_LOGIS_GUI_TESTING
#include "../native/main.cpp"
#include "fixtures.h"
#include <cstdlib>
namespace {
void require(bool ok,const QString &why) { if(!ok) throw std::runtime_error(why.toStdString()); }
void sql(const QString &path,const QString &statement) {
    const auto name=QUuid::createUuid().toString();
    { auto db=QSqlDatabase::addDatabase("QSQLITE",name); db.setDatabaseName(path); require(db.open(),"Open test database"); QSqlQuery q(db); require(q.exec(statement),"Test SQL failed"); db.close(); }
    QSqlDatabase::removeDatabase(name);
}
const QStringList Sources{"BOOKING.TPS","AWB.TPS","OBL.TPS","DODR.TPS","PLIST.TPS","CERTORGN.TPS","SIGHT.TPS","OBLLINE.TPS","DODRLINE.TPS","PLLINE.TPS","CERTLINE.TPS"};
QMap<qint64,QJsonObject> snapshot(const Store &store) { QMap<qint64,QJsonObject> all; for(const auto &r : store.records(Sources,true)) all[r.id]=r.values; return all; }
bool rejected(const std::function<void()> &action,const char *text) {
    try { action(); } catch(const std::exception &e) { return QString::fromUtf8(e.what()).contains(text); } return false;
}
}
int main(int argc,char **argv) {
    QApplication app(argc,argv); installAppearance(app);
    try {
        QTimer::singleShot(60000,&app,[] { std::exit(2); });
        QTemporaryDir tmp; QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,tmp.path());
        const auto db=tmp.filePath("duplicate.sqlite"); createSyntheticWorkspace(db); Store store(db);
        // Fill every field of every type, so a new or missed field is noticed.
        auto booking=store.blankRecord("BOOKING.TPS"); const auto date=dateStorage("2026-01-15");
        const auto fill=[&](Record &r) {
            const auto blank=store.blankRecord(r.source);
            for(const auto &[key,label] : editableFields(r.source)) {
                if(key.endsWith("REFERENCE_NUMBER") || !r.values.contains(key)) continue;
                const auto value=isDateField(key) ? date : r.values[key].isArray() ? QString() : blank.values[key].toString()=="0" ? QString("7") : QString("KEEP");
                if(!r.values[key].isArray()) r.values[key]=value;
                else if(r.source!="AWB.TPS" || !airCargoKeys().contains(key)) { auto rows=r.values[key].toArray(); rows[0]=blank.values[key].toArray()[0].toString()=="0" ? "7" : "KEEP"; r.values[key]=rows; }
            }
        };
        fill(booking); booking.values["BOO:REFERENCE_NUMBER"]="REPEAT-1"; booking=store.record(store.save(booking));
        for(const auto &source : {"AWB.TPS","OBL.TPS","DODR.TPS","PLIST.TPS","CERTORGN.TPS","SIGHT.TPS"}) {
            auto document=documentFromBooking(booking,store.blankRecord(source)); fill(document);
            if(document.source=="AWB.TPS") {
                const auto rows=[&](const char *key,int slot,const char *v) { auto a=document.values[key].toArray(); a[slot]=v; document.values[key]=a; };
                rows("AWB:NUMBER_OF_PIECES",0,"7"); rows("AWB:GROSS_WEIGHT",0,"150.00"); rows("AWB:KG_LB",0,"K"); rows("AWB:CHARGEABLE_WEIGHT",0,"151.00"); rows("AWB:GROSS_WEIGHT",5,"99.00");
                rows("AWB:RATE_CHARGE",0,"2.50"); rows("AWB:LINE_TOTAL",0,"377.50"); rows("AWB:OTHER_CHARGE_AMOUNTS",0,"25.00");
                document.values["AWB:DIMS_STD_METRIC"]="M"; document.values["NATIVE:CARGO_VOLUME_CBM"]="3.5";
                document.values["NATIVE:DIMENSION_CALCULATION"]=QJsonObject{{"enabled",true},{"basis","kg/cbm"},{"divisor","167"},{"cargo_rows",QJsonArray{0,1,2,3,4}},{"auto_chargeable",QJsonArray{true,false,false,false,false}},{"cbm_rows",QJsonArray{"3.5","0","0","0","0"}}};
            }
            document=store.record(store.save(document));
            for(auto line : store.cargoLines(document)) { fill(line); line.values.remove("NATIVE:UNIT_RULES"); store.save(line); }
            if(document.source=="OBL.TPS") { auto extra=store.blankCargo(document); fill(extra); store.save(extra); }
        }
        const auto before=snapshot(store);
        const auto result=store.duplicateShipment(booking," REPEAT-2 ");
        require(result.documents==6 && result.skipped==0,"All six document types must be copied");
        const auto after=snapshot(store); for(auto it=before.begin();it!=before.end();++it) require(after.value(it.key())==it.value(),"Duplicating changed an existing record");
        const auto copy=store.record(result.id); require(recordReference(copy)=="REPEAT-2","New reference missing");
        require(copy.values["BOO:QUOTE_NUMBER"]!=booking.values["BOO:QUOTE_NUMBER"],"Quote number was reused");
        const auto compare=[&](const Record &from,const Record &to) {
            const auto blank=store.blankRecord(from.source);
            for(const auto &[key,label] : editableFields(from.source)) {
                if(!from.values.contains(key)) continue;
                const auto where=from.source+" "+key;
                if(key.endsWith("REFERENCE_NUMBER")) require(valueText(to.values[key])=="REPEAT-2",where+" has the old reference");
                else if(isShipmentSpecificField(key)) require(!blank.values.contains(key) || to.values[key]==blank.values[key],where+" was not cleared");
                else require(to.values[key]==from.values[key],where+" was not copied");
                if(isDateField(key)) require(fieldText(key,to.values[key]).isEmpty(),where+" kept a date");
            }
        };
        compare(booking,copy);
        const auto of=[&](qint64 id,const QString &source) { for(const auto &l : store.linkedDocuments(id)) if(l.record.source==source) { require(l.match==DocumentMatch::NativeLink,"Copy is not linked to its shipment"); return store.record(l.record.id); } throw std::runtime_error("Document missing"); };
        for(const auto &source : {"AWB.TPS","OBL.TPS","DODR.TPS","PLIST.TPS","CERTORGN.TPS","SIGHT.TPS"}) {
            const auto from=of(booking.id,source), to=of(copy.id,source); compare(from,to);
            const auto sequence=editableFields(source).first().first.section(':',0,0)+":ID_SEQUENCE"; require(from.values[sequence]!=to.values[sequence],"Document sequence was reused");
            const auto a=store.cargoLines(from), b=store.cargoLines(to); require(a.size()==b.size(),"Cargo rows were lost or added"); for(int i=0;i<a.size();++i) compare(a[i],b[i]);
        }
        require(store.cargoLines(of(copy.id,"OBL.TPS")).size()==2,"Ocean cargo rows missing");
        auto awb=of(copy.id,"AWB.TPS");
        require(valueText(awb.values["AWB:RATE_CHARGE"]).startsWith("2.50") && valueText(awb.values["AWB:OTHER_CHARGE_AMOUNTS"]).startsWith("25.00"),"Rates and fees must carry over");
        require(valueText(awb.values["AWB:LINE_TOTAL"]).split('\n').first().toDouble()==0 && awb.values["AWB:GROSS_WEIGHT"].toArray()[5].toString().toDouble()==0,"Weight totals must not carry over");
        require(awb.values["NATIVE:DIMENSION_CALCULATION"].toObject()["cbm_rows"].toArray()[0].toString()=="0","Volume calculation kept old CBM");
        // Copies must remain editable, with calculations still enabled.
        awb.values["AWB:HANDLING_INFORMATION"]=awb.values["AWB:HANDLING_INFORMATION"]; store.save(awb);
        auto edited=copy; edited.values["BOO:QTY"]="3"; store.save(edited);

        // References already used anywhere are refused, including deleted shipments.
        const auto count=snapshot(store).size();
        require(rejected([&]{store.duplicateShipment(booking,"  ");},"Enter a reference"),"Blank reference accepted");
        require(rejected([&]{store.duplicateShipment(booking,"repeat-2");},"already in use"),"Existing reference accepted");
        auto orphan=store.blankRecord("OBL.TPS"); orphan.values["OBL:REFERENCE_NUMBER"]="ORPHAN-1"; store.save(orphan);
        require(rejected([&]{store.duplicateShipment(booking,"ORPHAN-1");},"already in use"),"A reference with archived documents was accepted");
        store.setShipmentDeleted(store.record(copy.id),true);
        require(rejected([&]{store.duplicateShipment(booking,"REPEAT-2");},"already in use"),"Deleted reference accepted");
        require(rejected([&]{store.duplicateShipment(store.record(result.id),"REPEAT-9");},"active shipment"),"Deleted shipment duplicated");
        auto stale=booking; stale.version+=1; require(rejected([&]{store.duplicateShipment(stale,"REPEAT-9");},"changed"),"Stale shipment duplicated");
        // A failure on the last kind of record leaves nothing behind.
        sql(db,"CREATE TRIGGER fail_copy BEFORE INSERT ON records WHEN NEW.source='PLLINE.TPS' BEGIN SELECT RAISE(ABORT,'synthetic failure'); END");
        require(rejected([&]{store.duplicateShipment(booking,"REPEAT-9");},"synthetic failure"),"Failure was not reported");
        sql(db,"DROP TRIGGER fail_copy"); require(snapshot(store).size()==count+1,"A failed copy left records behind");

        // Imported documents match by reference rather than by native link.
        Window window(db); window.show(); app.processEvents();
        auto *table=window.findChild<QTableView *>("shipmentsTable"); auto *button=window.findChild<QPushButton *>("duplicateShipment");
        require(button && button->isVisible() && !button->isEnabled(),"Duplicate must need a selected shipment");
        for(int row=0;row<table->model()->rowCount();++row) if(table->model()->index(row,0).data().toString()=="TEST-GOODS") table->selectRow(row);
        app.processEvents(); require(button->isEnabled(),"Duplicate is unavailable for a selected shipment");
        QString seen; bool stayed=false;
        QTimer::singleShot(0,&window,[&] {
            auto *dialog=qobject_cast<QDialog *>(QApplication::activeModalWidget()); if(!dialog) return;
            auto *reference=dialog->findChild<QLineEdit *>("duplicateReference"); auto *create=dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
            seen=dialog->findChild<QLabel *>("duplicateDocuments")->text();
            reference->setText("TEST-HISTORY"); create->click(); stayed=dialog->isVisible() && dialog->findChild<QLabel *>("duplicateError")->isVisible();
            QApplication::processEvents();
            for(auto *label : dialog->findChildren<QLabel *>()) if(label->isVisible() && label->height()<(label->wordWrap() ? label->heightForWidth(label->width()) : label->sizeHint().height())) stayed=false;
            if(argc==2) dialog->grab().save(QString::fromLocal8Bit(argv[1]));
            reference->setText("TEST-GOODS-2"); create->click(); if(dialog->isVisible()) dialog->reject();
        });
        button->click(); app.processEvents();
        require(stayed,"A used reference must keep the dialog open with a fully visible message");
        require(seen.contains("Air waybills: 1") && seen.contains("Certificates of origin: 1"),"Dialog does not list the documents");
        const auto selected=table->model()->index(table->currentIndex().row(),0); require(selected.data().toString()=="TEST-GOODS-2","New shipment is not selected");
        require(store.linkedDocuments(selected.data(Qt::UserRole).toLongLong()).size()==2,"Imported documents were not copied");
        window.close(); return 0;
    } catch(const std::exception &e) { QTextStream(stderr)<<"FAILED: "<<e.what()<<'\n'; return 1; }
}
