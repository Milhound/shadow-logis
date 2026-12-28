// In-place cargo editing, export references, the forwarding-agent address book
// and dock receipt / bill of lading conversion, on synthetic data.
#define SHADOW_LOGIS_GUI_TESTING
#include "../native/main.cpp"
#include "fixtures.h"
#include <QKeyEvent>
#include <QPdfDocument>
#include <QFileDialog>
#include <QPainter>
#include <QPdfView>
#include <cstdlib>
namespace {
void require(bool ok,const QString &why) { if(!ok) throw std::runtime_error(why.toStdString()); }
enum { Pcs,Description,Marks,Kg,Lb,Cbm,Cft };
template<typename T> T *child(QWidget *parent,const char *name) { auto *found=parent->findChild<T *>(name); require(found,QString("Missing ")+name); return found; }
QTableWidget *cargoTable(QWidget *editor) { return child<QTableWidget>(editor,"cargoTable"); }
void save(RecordEditor &editor) {
    editor.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save)->click();
    require(editor.result()==QDialog::Accepted,"Save failed: "+child<QLabel>(&editor,"saveError")->text());
}
// Leaves the cell open, as when a macOS button is clicked without taking focus.
void typeInto(QTableWidget *table,int row,int column,const QString &text) {
    table->setCurrentCell(row,column); emit table->cellClicked(row,column); QApplication::processEvents();
    auto *open=table->window()->focusWidget(); require(open && table->viewport()->isAncestorOf(open),"One click did not open the cell");
    if(auto *line=qobject_cast<QLineEdit *>(open)) line->setText(text); else qobject_cast<QPlainTextEdit *>(open)->setPlainText(text);
}
}
QImage firstPage(const QString &path) {
    QPdfDocument pdf; require(pdf.load(path)==QPdfDocument::Error::None,"PDF did not load"); const auto drawn=pdf.render(0,QSize(1224,1584));
    QImage page(drawn.size(),QImage::Format_RGB32); page.fill(Qt::white); QPainter paint(&page); paint.drawImage(0,0,drawn); return page;
}
// Counts horizontal rules crossing the description column, in points down the page.
int cargoRules(const QImage &page,int top,int bottom) {
    int found=0; bool previous=false;
    for(int y=top*2;y<bottom*2;++y) {
        int dark=0; for(int x=370;x<840;++x) dark+=qGray(page.pixel(x,y))<200;
        const bool rule=dark>440; found+=rule && !previous; previous=rule;
    }
    return found;
}
int main(int argc,char **argv) {
    QApplication app(argc,argv); installAppearance(app);
    try {
        QTimer::singleShot(60000,&app,[] { std::exit(2); });
        QTemporaryDir tmp; QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,tmp.path());
        const auto shots=argc==2 ? QString::fromLocal8Bit(argv[1]) : tmp.path();
        const auto db=tmp.filePath("cargo.sqlite"); createSyntheticWorkspace(db); Store store(db); store.setLogoPromptSkipped(true); // Prompt tested separately below.
        auto booking=store.blankRecord("BOOKING.TPS"); booking.values["BOO:REFERENCE_NUMBER"]="INLINE-1"; booking.values["BOO:COMMODITY_1"]="Machine parts";
        booking.values["BOO:QTY"]="2"; booking.values["BOO:KGS"]="850"; booking.values["BOO:LBS"]="1874"; booking.values["BOO:SHIPPER_ARRAY"]=QJsonArray{"Example Exporter","100 Example Street","","",""};
        booking=store.record(store.save(booking));

        // A new bill: seeded and added rows are editable before the first save.
        RecordEditor fresh(store,documentFromBooking(booking,store.blankRecord("OBL.TPS"))); fresh.show(); app.processEvents();
        auto *table=cargoTable(&fresh); require(table->rowCount()==1 && table->item(0,Kg)->text()=="850","Shipment cargo not offered for editing");
        child<QPushButton>(&fresh,"cargoAdd")->click(); app.processEvents(); require(table->rowCount()==2 && table->currentRow()==1,"Add row did not add one row");
        auto *open=fresh.focusWidget(); require(qobject_cast<QLineEdit *>(open),"Add row did not open the packages cell");
        qobject_cast<QLineEdit *>(open)->setText("3");
        QKeyEvent tab(QEvent::KeyPress,Qt::Key_Tab,Qt::NoModifier); QApplication::sendEvent(open,&tab); app.processEvents();
        auto *text=qobject_cast<QPlainTextEdit *>(fresh.focusWidget()); require(text && table->item(1,Pcs)->text()=="3","Tab did not move on to the description");
        text->setPlainText("HS code 1234\nSecond line"); typeInto(table,1,Kg,"100");
        child<QPushButton>(&fresh,"cargoAdd")->click(); app.processEvents(); // Left empty: must not be stored.
        require(table->item(1,Lb)->text()=="220.46","A new row did not calculate pounds");
        const auto count=store.records({"OBL.TPS"}).size(); require(store.records({"OBLLINE.TPS"}).isEmpty() && fresh.isVisible(),"Cargo was stored before Save");
        save(fresh); require(store.records({"OBL.TPS"}).size()==count+1,"Bill not saved");
        auto bill=store.record(fresh.value.id); auto lines=store.cargoLines(bill);
        require(lines.size()==2 && lines[0].values["OLI:WEIGHT_LBS"]=="1874" && lines[1].values["OLI:DESCRIPTION"]=="HS code 1234\nSecond line" && lines[1].values["OLI:PCS"]=="3" && lines[1].values["OLI:WEIGHT_KGS"]=="100","New document cargo saved incorrectly");
        require(lines[0].values["OLI:BL_LINENUMBER"]=="1" && lines[1].values["OLI:BL_LINENUMBER"]=="2","Cargo rows out of order");
        auto blank=store.blankCargo(bill); store.save(blank);
        auto odd=store.blankCargo(bill); odd.values["OLI:DESCRIPTION"]="Declared weights"; odd.values["OLI:WEIGHT_KGS"]="10.50"; odd.values["OLI:WEIGHT_LBS"]="99"; store.save(odd);
        lines=store.cargoLines(bill);

        // Cancel discards; opening and closing a cell leaves stored values alone.
        { RecordEditor editor(store,bill); editor.show(); app.processEvents(); typeInto(cargoTable(&editor),0,Description,"DISCARD"); editor.reject(); }
        { RecordEditor editor(store,bill); editor.show(); app.processEvents(); auto *t=cargoTable(&editor); require(t->rowCount()==3,"Blank saved row not hidden"); typeInto(t,2,Kg,"10.50"); save(editor); }
        auto after=store.cargoLines(bill); for(int i=0;i<lines.size();++i) require(after[i].values==lines[i].values && after[i].version==lines[i].version,"Unedited cargo was rewritten");
        bill=store.record(bill.id);

        // Several rows, one Save, with the last cell still open.
        {
            RecordEditor editor(store,bill); editor.show(); app.processEvents(); auto *t=cargoTable(&editor);
            typeInto(t,0,Description,"Revised machine parts"); typeInto(t,0,Kg,"900"); typeInto(t,1,Marks,"BOX 1-3");
            typeInto(t,2,Kg,"20"); typeInto(t,1,Pcs,"1,200"); typeInto(t,1,Marks,"BOX 1-3"); app.processEvents();
            require(t->item(1,Pcs)->text()=="3","An invalid number replaced a stored value");
            require(t->item(0,Lb)->text()=="1984.16","Matching pounds did not follow kilograms");
            require(t->item(2,Lb)->text()=="99","An unrelated stored weight was guessed");
            typeInto(t,1,Pcs,"4"); auto *scroll=child<QScrollArea>(&editor,"documentEditorScroll");
            scroll->ensureWidgetVisible(child<QGroupBox>(&editor,"documentCargoSection"),0,0); app.processEvents(); editor.grab().save(shots+"/inline-cargo.png");
            bool pendingShown=false; QTimer watch;
            QObject::connect(&watch,&QTimer::timeout,&editor,[&] {
                auto *modal=qobject_cast<QDialog *>(QApplication::activeModalWidget()); if(!modal) return;
                if(modal->objectName()=="preprintedBolSetup") { modal->accept(); return; }
                if(auto *pdf=modal->findChild<QPdfView *>("previewView")) {
                    pendingShown=pdf->document()->getAllText(0).text().contains("Revised machine parts") && pdf->zoomMode()==QPdfView::ZoomMode::Custom && qAbs(pdf->zoomFactor()-1)<.001;
                    watch.stop(); modal->reject();
                }
            }); watch.start(50); child<QPushButton>(&editor,"editorPreviewPrint")->click(); watch.stop();
            require(pendingShown,"Preview omitted pending cargo or did not open at 100%");
            require(store.cargoLines(bill)[0].values==lines[0].values,"Preview saved cargo"); save(editor);
        }
        after=store.cargoLines(bill);
        require(after[0].values["OLI:DESCRIPTION"]=="Revised machine parts" && after[0].values["OLI:WEIGHT_KGS"]=="900" && after[1].values["OLI:PCS"]=="4" && after[1].values["OLI:MARKS_NUMBERS"]=="BOX 1-3" && after[3].values["OLI:WEIGHT_KGS"]=="20" && after[3].values["OLI:WEIGHT_LBS"]=="99","One Save did not store every edited row");
        require(after[2].values==lines[2].values && after[2].version==lines[2].version && store.history(after[0].id).size()==1,"Blank row changed or history missing");

        // A conflicting cargo edit rejects the whole save, header included.
        bill=store.record(bill.id);
        {
            RecordEditor editor(store,bill); editor.show(); app.processEvents(); child<QLineEdit>(&editor,"OBL:VESSEL_NAME")->setText("LOST"); typeInto(cargoTable(&editor),0,Description,"LOST");
            auto rival=after[0]; rival.values["OLI:DESCRIPTION"]="RIVAL"; store.save(rival);
            editor.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save)->click();
            require(editor.isVisible() && child<QLabel>(&editor,"saveError")->isVisible(),"Conflicting cargo was accepted"); editor.reject();
        }
        require(store.record(bill.id).values==bill.values && store.cargoLines(bill)[0].values["OLI:DESCRIPTION"]=="RIVAL","A rejected save was partly stored");

        // Export references above the forwarding agent, filled from the address book.
        auto agent=store.blankRecord("CUSTOMER.TPS"); agent.values["CUS:NAME"]="Example Forwarding"; agent.values["CUS:ADDRESS"]="1 Agent Road"; agent.values["CUS:CITY_STATE"]="Sample City"; agent.values["CUS:COUNTRY"]="Canada"; const auto agentId=store.save(agent);
        const auto pick=[&](RecordEditor &editor) {
            QTimer::singleShot(0,&editor,[&] {
                auto *dialog=child<QDialog>(&editor,"customerPicker"); require(dialog->windowTitle()=="Choose agent" && child<QPushButton>(&editor,"chooseFORWARDER")->text()=="Choose agent…","Forwarding agent picker mislabeled"); auto *list=child<QListWidget>(dialog,"customerChoices");
                for(int i=0;i<list->count();++i) if(list->item(i)->data(Qt::UserRole).toLongLong()==agentId) list->setCurrentRow(i);
                dialog->accept();
            }); child<QPushButton>(&editor,"chooseFORWARDER")->click();
        };
        for(const auto &[source,prefix] : QList<QPair<QString,QString>>{{"OBL.TPS","OBL:"},{"DODR.TPS","DOD:"},{"CERTORGN.TPS","CRO:"}}) {
            RecordEditor editor(store,source=="OBL.TPS" ? bill : documentFromBooking(booking,store.blankRecord(source))); editor.show(); app.processEvents();
            auto *refs=editor.findChild<QPlainTextEdit *>(prefix+"REFERENCE_ARRAY"); auto *forwarder=child<QPlainTextEdit>(&editor,"NATIVE:FORWARDER_ADDRESS"); require(refs,"Export references missing from "+source);
            const auto a=refs->mapTo(&editor,QPoint()),b=forwarder->mapTo(&editor,QPoint());
            require(refs->isVisible() && a.x()==b.x() && a.y()+refs->height()<b.y() && b.y()-a.y()<200,"Export references are not above the forwarding agent in "+source);
            pick(editor); require(forwarder->toPlainText()=="Example Forwarding\n1 Agent Road\nSample City\nCanada","Address book did not fill the forwarding agent");
            if(source=="OBL.TPS") { refs->setPlainText("EXPORT-REF-9"); editor.grab().save(shots+"/bill-parties.png"); save(editor); } else editor.reject();
        }
        bill=store.record(bill.id); require(bill.values["NATIVE:FORWARDER_ADDRESS"].toString().startsWith("Example Forwarding"),"Forwarding agent not saved");

        // Bill -> dock receipt from its tab, then receipt -> bill from the shipment editor.
        bill.values["OBL:VESSEL_NAME"]="Example Vessel"; auto onward=bill.values["OBL:ONWARD_ARRAY"].toArray(); onward[0]="Rail to Sample City"; bill.values["OBL:ONWARD_ARRAY"]=onward; bill=store.record(store.save(bill));
        const auto shared=[&](const Record &r) {
            const QString p=r.source=="OBL.TPS" ? "OBL:" : "DOD:",c=cargoSource(r.source).second; QStringList all{valueText(r.values["NATIVE:FORWARDER_ADDRESS"]),valueText(r.values[p+(r.source=="OBL.TPS" ? "ONWARD_ARRAY" : "ON_NAME")]).trimmed()};
            for(const auto &key : {"SHIPPER_ARRAY","CONSIGNEE_ARRAY","REFERENCE_ARRAY","VESSEL_NAME","BL_NUMBER"}) all<<valueText(r.values[p+key]).trimmed();
            for(const auto &line : store.cargoLines(r)) for(const auto &key : {"PCS","DESCRIPTION","MARKS_NUMBERS","WEIGHT_KGS","WEIGHT_LBS"}) all<<valueText(line.values[c+key]);
            return all;
        };
        Window window(db); window.resize(1200,900); window.show(); app.processEvents();
        auto *shipments=child<QTableView>(&window,"shipmentsTable");
        for(int i=0;i<shipments->model()->rowCount();++i) if(shipments->model()->index(i,0).data(Qt::UserRole).toLongLong()==booking.id) shipments->selectRow(i);
        auto *tabs=child<QTabBar>(&window,"shipmentDocumentTabs"); auto *convert=child<QPushButton>(&window,"convertDocumentButton"); auto *picker=child<QComboBox>(&window,"shipmentDocumentVersion");
        require(!convert->isVisible(),"Conversion offered without a document"); tabs->setCurrentIndex(1); require(!convert->isVisible(),"Conversion offered for an air waybill");
        tabs->setCurrentIndex(2); app.processEvents(); require(convert->isVisible() && convert->isEnabled() && convert->text().contains("dock receipt"),"Create dock receipt unavailable on a bill"); window.grab().save(shots+"/bill-tab.png");
        const auto saveModal=[&](QObject *context) { QTimer::singleShot(0,context,[&] { auto *editor=dynamic_cast<RecordEditor *>(QApplication::activeModalWidget()); if(editor) editor->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save)->click(); }); };
        saveModal(&window); convert->click();
        require(tabs->currentIndex()==3 && picker->currentData().toLongLong(),"New dock receipt not shown");
        const auto dock=store.record(picker->currentData().toLongLong()); require(dock.source=="DODR.TPS" && shared(dock)==shared(bill),"Dock receipt differs from its bill of lading");
        require(convert->text().contains("bill of lading"),"Reverse conversion unavailable");
        require(store.record(bill.id).values==bill.values,"Conversion changed the original");
        RecordEditor shipment(store,store.record(booking.id)); shipment.show(); app.processEvents();
        auto *type=child<QComboBox>(&shipment,"editorDocumentType"); type->setCurrentIndex(type->findData("DODR.TPS")); auto *nested=child<QPushButton>(&shipment,"editorDocumentConvert"); require(nested->isVisible() && nested->isEnabled(),"Shipment editor conversion unavailable");
        saveModal(&shipment); nested->click(); require(type->currentData()=="OBL.TPS","New bill not shown");
        const auto second=store.record(child<QComboBox>(&shipment,"editorDocumentVersion")->currentData().toLongLong());
        require(second.id!=bill.id && second.source=="OBL.TPS" && shared(second)==shared(dock),"Bill of lading differs from its dock receipt"); shipment.reject();

        // Cargo prints as one body on both full forms, with only the heading rule.
        require(store.cargoLines(dock).size()>=3,"Rule check needs several cargo rows");
        exportDockReceipt(dock,tmp.filePath("dock.pdf"),store.cargoLines(dock)); const auto plain=firstPage(tmp.filePath("dock.pdf")); plain.save(shots+"/dock.png");
        exportOceanBillOfLading(bill,tmp.filePath("bill.pdf"),store.cargoLines(bill),OceanBillPrintOptions{.textOnly=false}); const auto full=firstPage(tmp.filePath("bill.pdf")); full.save(shots+"/bill.png");
        for(const auto &name : {"dock.pdf","bill.pdf"}) { QPdfDocument pdf; require(pdf.load(tmp.filePath(name))==QPdfDocument::Error::None,"Form PDF"); const auto words=pdf.getAllText(0).text().split(QRegularExpression("\\s+")); require(!words.contains("HM") && words.contains("DESCRIPTION"),"Unused HM column is still printed"); }
        require(cargoRules(plain,408,612)==1 && cargoRules(full,408,612)==1,"Rules still separate the cargo rows");

        // Prompt at startup, on opening and on previewing a receipt; the choice is remembered.
        const auto logoFile=[&](const char *name,const QColor &color) { QImage picture(400,120,QImage::Format_RGB32); picture.fill(color); const auto path=tmp.filePath(name); require(picture.save(path),"Synthetic logo"); return path; };
        const auto blue=logoFile("blue.png",QColor("#1040c0")),red=logoFile("red.png",QColor("#c01010")); QString chosen; QImage shown;
        require(store.companyProfile().isEmpty(),"Logo unexpectedly set"); const auto dockValues=store.record(dock.id).values;
        const auto during=[&](const std::function<void()> &action,const char *answer) { // Records each dialog the action opens.
            QStringList seen; QTimer watch; shown={};
            QObject::connect(&watch,&QTimer::timeout,&app,[&] {
                auto *modal=qobject_cast<QDialog *>(QApplication::activeModalWidget()); if(!modal) return;
                if(auto *box=qobject_cast<QMessageBox *>(modal)) {
                    if(box->objectName()=="logoPrompt") { seen<<"prompt"; for(auto *button : box->buttons()) if(button->text().contains(answer)) { button->click(); return; } }
                    else { seen<<(box->informativeText().contains("Company profile") ? "guidance" : "unexpected"); box->accept(); }
                } else if(auto *files=qobject_cast<QFileDialog *>(modal)) {
                    seen<<"files"; if(chosen.isEmpty()) files->reject(); else { child<QLineEdit>(files,"fileNameEdit")->setText(chosen); static_cast<QDialog *>(files)->accept(); }
                } else if(auto *pdf=modal->findChild<QPdfView *>("previewView")) {
                    seen<<"preview"; const auto drawn=pdf->document()->render(0,QSize(1224,1584)); shown=QImage(drawn.size(),QImage::Format_RGB32); shown.fill(Qt::white); { QPainter paint(&shown); paint.drawImage(0,0,drawn); } modal->reject();
                } else { seen<<"editor"; modal->reject(); }
            }); watch.start(20); action(); return seen;
        };
        const auto start=[&] { window.askForLogo(); };
        const auto openReceipt=[&] { RecordEditor editor(store,store.record(dock.id),&window); editor.exec(); };
        const auto preview=[&] { previewShippingDocument(store,dock.id,&window); };
        const auto logoColor=[&] { return shown.pixelColor(180,76); };
        store.setLogoPromptSkipped(false);
        require(during(start,"Choose")==QStringList({"prompt","files"}) && !store.logoPromptSkipped(),"Startup did not ask for an unset logo, or canceling saved a choice");
        require(during(openReceipt,"Choose")==QStringList({"prompt","files","editor"}) && during(preview,"Choose")==QStringList({"prompt","files","preview"}),"Dock receipt did not ask for an unset logo");
        require(during(start,"Skip")==QStringList({"prompt","guidance"}) && store.logoPromptSkipped(),"Skip was not saved or did not explain how to add a logo later");
        require(during(start,"Skip").isEmpty() && during(openReceipt,"Skip")==QStringList{"editor"} && during(preview,"Skip")==QStringList{"preview"},"Skipped prompt appeared again");
        require(logoColor()==QColor(Qt::white),"Logo printed before one was set"); { Store reopened(db); require(reopened.logoPromptSkipped() && reopened.companyProfile().isEmpty(),"Skip choice lost or mixed into the profile"); }
        store.setLogoPromptSkipped(false); chosen=blue;
        require(during(start,"Choose")==QStringList({"prompt","files"}) && during(start,"Choose").isEmpty(),"Choosing a logo at startup failed, or it asked again");
        require(during(preview,"Choose")==QStringList{"preview"} && logoColor().blue()>150 && logoColor().red()<80,"A saved dock receipt did not pick up the new logo"); shown.save(shots+"/dock-logo.png");
        // Replacing it through the actual Company profile window updates saved receipts too.
        {
            CompanyProfileDialog profile(store,&window); chosen=red; during([&] { child<QPushButton>(&profile,"uploadCompanyLogo")->click(); },"");
            child<QLineEdit>(&profile,"profile_company_name")->setText("Example Logistics"); profile.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save)->click(); require(profile.result()==QDialog::Accepted,"Company profile not saved");
        }
        during(preview,""); require(logoColor().red()>150 && logoColor().blue()<80,"Changing the logo in Company profile did not update a saved dock receipt");
        const auto branded=applyCompanyProfile(documentFromBooking(booking,store.blankRecord("DODR.TPS")),store.companyProfile()); auto changed=store.companyProfile(); const auto before=changed; changed["company_name"]="Renamed"; changed["logo_png"]=QString::fromLatin1(companyLogo(blue).toBase64()); store.saveCompanyProfile(changed,before);
        const auto printed=withCompanyBranding(branded,store.companyProfile()).values["NATIVE:COMPANY_PROFILE"].toObject(); require(printed["company_name"]=="Example Logistics" && printed["logo_png"]==changed["logo_png"],"Logo refresh changed the company details of a saved receipt");
        // A 280 x 150 px logo leaves room for the address, also on a receipt saved without one.
        {
            QImage picture(280,150,QImage::Format_RGB32); picture.fill(QColor("#1040c0")); const auto path=tmp.filePath("logo280.png"); require(picture.save(path),"Synthetic logo");
            for(const auto &address : {QString("100 Example Street\nSuite 200\nSample City, TX 77001\nUnited States"),QString("Example Business Park\nBuilding 7\n100 Example Street\nSuite 200\nSample City, TX 77001\nUnited States")}) {
                const auto prior=store.companyProfile(); auto profile=prior; profile["company_name"]="Example Logistics"; profile["address"]=address; profile["contact_name"]="Example Contact"; profile["phone"]="555-0100"; profile["email"]="contact@example.invalid"; profile["logo_png"]=QString::fromLatin1(companyLogo(path).toBase64()); store.saveCompanyProfile(profile,prior);
                const auto output=tmp.filePath("address.pdf"); exportDockReceipt(withCompanyBranding(store.record(dock.id),store.companyProfile()),output,store.cargoLines(dock)); const auto page=firstPage(output);
                page.save(shots+(address.startsWith("100") ? "/dock-address.png" : "/dock-long-address.png")); QPdfDocument pdf; require(pdf.load(output)==QPdfDocument::Error::None,"Address PDF"); const auto text=pdf.getAllText(0).text();
                for(const auto &line : address.split('\n')+QStringList{"Example Logistics","contact@example.invalid","DOCK RECEIPT"}) require(text.contains(line),"Dock receipt header omitted "+line);
                int logoRight=0; for(int x=0;x<600;++x) { const auto c=page.pixelColor(x,76); if(c.blue()>150 && c.red()<80) logoRight=x; } require(logoRight>200 && logoRight<340,"Logo overlaps the company address");
            }
        }
        { RecordEditor editor(store,store.record(dock.id)); require(!editor.findChild<QPushButton *>("addCompanyLogo"),"Logo requested although already set"); }
        require(store.record(dock.id).values==dockValues,"Showing the current logo rewrote a saved receipt");
        // New receipts store no logo; a copy inside an older one is ignored, even with no profile logo.
        const auto stored=store.record(store.save(prepareMarineCounterpart(store,store.record(booking.id),bill.id))).values["NATIVE:COMPANY_PROFILE"].toObject();
        require(!stored.isEmpty() && !stored.contains("logo_png"),"A dock receipt stored its own logo");
        auto old=store.record(dock.id); old.values["NATIVE:COMPANY_PROFILE"]=QJsonObject{{"company_name","Example Logistics"},{"logo_png","OLD COPY"}};
        require(withCompanyBranding(old,store.companyProfile()).values["NATIVE:COMPANY_PROFILE"].toObject()["logo_png"]==store.companyProfile()["logo_png"] && !withCompanyBranding(old,{}).values["NATIVE:COMPANY_PROFILE"].toObject().contains("logo_png"),"An old logo copy was used");

        // The Cargo window saves all rows together, and Cancel discards.
        for(const bool keep : {false,true}) {
            QTimer::singleShot(0,&app,[&,keep] { auto *dialog=qobject_cast<QDialog *>(QApplication::activeModalWidget()); typeInto(cargoTable(dialog),0,Description,"FROM CARGO WINDOW"); dialog->findChild<QDialogButtonBox *>()->button(keep ? QDialogButtonBox::Save : QDialogButtonBox::Cancel)->click(); });
            showCargoDialog(store,second,&window); require((store.cargoLines(second)[0].values["OLI:DESCRIPTION"]=="FROM CARGO WINDOW")==keep,"Cargo window Save/Cancel failed");
        }
        std::cout<<"Inline cargo and marine conversion tests passed\n"; return 0;
    } catch(const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
}
