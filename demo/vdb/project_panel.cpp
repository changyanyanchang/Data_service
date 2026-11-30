#include "project_panel.h"
#include "dataset_picker.h"
#include "local_model_catalog.h"
#include <QCryptographicHash>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QThread>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>
#include <algorithm>

using namespace paleo::data;
using namespace paleo::data::vdb;
namespace {
QString q(const std::string& s){return QString::fromStdString(s);}
std::string value(const QLineEdit* field){return field->text().trimmed().toStdString();}
std::string uuid(){return QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();}
std::vector<std::string> items(const QString& s){
    std::vector<std::string> result;
    for(const auto& x:s.split(',',Qt::SkipEmptyParts))result.push_back(x.trimmed().toStdString());
    return result;
}
QLineEdit* field(QFormLayout* f,const QString& title,const QString& hint={}){
    auto* e=new QLineEdit;e->setPlaceholderText(hint);f->addRow(title,e);return e;
}
QComboBox* combo(QFormLayout* f,const QString& title){auto* c=new QComboBox;f->addRow(title,c);return c;}
QString stageName(VdbJobStage s){
    const QStringList names={"已冻结","上传文件","提交中","等待转换","已转换","接收方已回读","待核对提交","失败"};
    return names.value(int(s));
}
struct ProfileFields{
    QCheckBox* enabled;QComboBox* layout;QLineEdit *member,*required,*evidence,*date,*lasWell,*offsetEvidence;
    explicit ProfileFields(QFormLayout* f,const QString& direction){
        enabled=new QCheckBox("启用"+direction);f->addRow(enabled);
        layout=combo(f,direction+" JSON 布局");layout->addItems({"未登记 / 原始文件","单个记录","记录数组","对象内记录数组"});
        member=field(f,"数组成员名");required=field(f,"现场必填字段","多个 VDB 字段编码用半角逗号分隔");
        evidence=field(f,"布局确认依据");date=field(f,"日期格式");lasWell=field(f,"已核验 LAS 井名");
        offsetEvidence=field(f,"井斜偏移基准依据","仅井斜模型，填写确认 DX/DY 为相对井口东/北米制偏移的登记依据");
    }
    VdbCodecProfile read(const std::string& code)const{
        VdbCodecProfile p;p.typeCode=code;p.layout=VdbJsonLayout(layout->currentIndex());
        p.arrayMember=value(member);p.requiredWireCodes=items(required->text());p.layoutEvidence=value(evidence);
        p.datePattern=value(date);p.boundLasWellName=value(lasWell);
        if(code=="VDB_4" && !value(offsetEvidence).empty()){
            p.offsetReference="wellhead";p.offsetReferenceEvidence=value(offsetEvidence);
        }
        return p;
    }
    void fill(bool active,const VdbCodecProfile& p) const{
        enabled->setChecked(active);layout->setCurrentIndex(int(p.layout));member->setText(q(p.arrayMember));
        QStringList fields;for(const auto& code:p.requiredWireCodes)fields<<q(code);
        required->setText(fields.join(','));evidence->setText(q(p.layoutEvidence));date->setText(q(p.datePattern));
        lasWell->setText(q(p.boundLasWellName));
        offsetEvidence->setText(q(p.offsetReferenceEvidence));
    }
};
class ProjectPanel final:public QWidget{
    using Callback=std::function<void()>;
    using Action=std::function<Callback(const WorkstationClient&)>;
    using Connection=std::function<AgentConnection()>;
    const QString directory_;
    Connection connection_;
    const std::string channel_,agentPath_;
    const std::optional<SimulatorAgentPorts> simulatorAgent_;
    const std::optional<VdbProjectPreset> preset_;
    QString localModelCatalog_;
    WorkspaceRef project_;
    QLabel* identity_;
    QTabWidget* tabs_;
    QPlainTextEdit* log_;
    QLineEdit *binding_,*projectId_,*workArea_,*typeId_,*typeCode_,*registration_,*manifest_;
    QComboBox *source_,*package_,*related_;
    VdbDatasetPicker *inDataset_,*outDataset_,*selectedPicker_=nullptr;
    QPlainTextEdit* catalogDetails_;
    QStringList catalogConnection_;
    QStringList localBindingContext_;
    QStringList localBindingContext() const {
        return {typeId_->text(), typeCode_->text(), projectId_->text(), workArea_->text(),
                package_->currentData().toString(), related_->currentData().toString()};
    }
    QSpinBox *packagePage_,*member_,*offset_;
    QLineEdit *bot_,*bo_,*targetCrs_,*start_,*end_,*zone_,*owners_,*scan_,*rev_,*head_,*record_,*wire_,*editValue_;
    QLineEdit *resource_,*name_,*outBo_,*outBot_,*crs_,*receivers_,*logId_,*evidence_,*command_;
    QPlainTextEdit* metadata_;
    QCheckBox *autoSend_,*autoReceive_;
    QTableWidget *inbox_,*jobs_;
    std::vector<ReceiveTask> inRows_;
    std::vector<VdbJob> outRows_;
    long long inAfter_=0,outAfter_=0;
    bool busy_=false;

    void note(const QString& msg){log_->setPlainText(msg);}
    template<class F> void button(QFormLayout* f,const QString& text,F callback){
        auto* b=new QPushButton(text);f->addRow(b);
        connect(b,&QPushButton::clicked,this,[this,callback]{try{callback();}catch(const std::exception& e){note(QString::fromUtf8(e.what()));}});
    }
    QFormLayout* tab(const QString& title){
        auto* scroll=new QScrollArea;scroll->setWidgetResizable(true);
        auto* content=new QWidget;auto* form=new QFormLayout(content);scroll->setWidget(content);tabs_->addTab(scroll,title);return form;
    }
    void run(Action action,bool requireProject=true){
        if(busy_)return;
        if(requireProject && project_.storeId.empty()){note("请先核验当前工区。");return;}
        busy_=true;setEnabled(false);note("正在处理…");
        QPointer<ProjectPanel> guard(this);
        auto* thread=QThread::create([action=std::move(action),guard,channel=channel_,agentPath=agentPath_,simulator=simulatorAgent_]{
            Callback done;QString error;
            try{WorkstationClient client(channel);client.startAgent(agentPath,simulator);done=action(client);}
            catch(const std::exception& e){error=QString::fromUtf8(e.what());}
            QMetaObject::invokeMethod(qApp,[guard,done=std::move(done),error]{
                if(!guard)return;
                guard->busy_=false;guard->setEnabled(true);
                if(!error.isEmpty())guard->note(error);else if(done)done();
            },Qt::QueuedConnection);
        });
        connect(thread,&QThread::finished,thread,&QObject::deleteLater);thread->start();
    }
    static Callback message(ProjectPanel* panel,const QString& text){return [panel,text]{panel->note(text);};}
    static QTableWidget* table(QFormLayout* f,const QStringList& titles){
        auto* t=new QTableWidget(0,int(titles.size()));t->setHorizontalHeaderLabels(titles);
        t->setSelectionBehavior(QAbstractItemView::SelectRows);t->setEditTriggers(QAbstractItemView::NoEditTriggers);
        t->horizontalHeader()->setStretchLastSection(true);t->setMinimumHeight(180);f->addRow(t);return t;
    }
    static void addRow(QTableWidget* t,const QStringList& values){
        int row=t->rowCount();t->insertRow(row);
        for(int col=0;col<values.size();++col)t->setItem(row,col,new QTableWidgetItem(values[col]));
    }
    void clearCatalogs(){
        inDataset_->clear();outDataset_->clear();selectedPicker_=nullptr;
        typeId_->clear();typeCode_->clear();catalogDetails_->clear();
    }
    void clearPicker(VdbDatasetPicker* picker){
        picker->clear();
        if(selectedPicker_==picker){
            typeId_->clear();typeCode_->clear();catalogDetails_->clear();selectedPicker_=nullptr;
        }
    }
    QStringList catalogConnection()const{
        const auto s=connection_().settings;
        return {q(s.software),q(s.softwareVersion),q(s.expectedBaseUrl),QString::number(int(s.trust)),
                q(s.trustAnchorFile),q(s.intermediateCaFile)};
    }
    void showEvent(QShowEvent* event) override{
        QWidget::showEvent(event);
        const auto current=catalogConnection();
        if(!catalogConnection_.isEmpty() && catalogConnection_!=current){
            clearCatalogs();source_->clear();package_->clear();related_->clear();
            related_->addItem("常规回传");receivers_->clear();note("连接身份已更改，请重新读取授权。");
        }
        catalogConnection_=current;
    }
    void datasets(bool upload){
        const auto p=package_->currentData().toString().toStdString(),r=related_->currentData().toString().toStdString();
        const auto s=connection_().settings;
        const auto context=catalogConnection();
        auto* picker=upload?outDataset_:inDataset_;
        clearPicker(picker);
        run([=,this](const auto& client){
            auto list=client.availableDatasets(s,upload,upload?std::string():p,upload?r:std::string());
            return [=,this]{
                if(catalogConnection()!=context){note("连接身份已更改，请重新读取授权。");return;}
                note(picker->replaceCatalog(list));
            };
        });
    }
    void readPackages(){
        auto s=connection_().settings;auto source=source_->currentData().toString().toStdString();int page=packagePage_->value();
        run([=,this](const auto& c){
            auto list=c.availablePackages(s,page,50,source);
            return [=,this]{
                QSignalBlocker blocked(package_);package_->clear();package_->addItem("按时间范围");
                for(const auto& p:list.records)package_->addItem(q(p.name),q(p.id));
                clearPicker(inDataset_);note(QString("上传记录共 %1 条，当前第 %2 页。").arg(list.total).arg(list.current));
            };
        });
    }
    ReceiveScope scope()const{
        ReceiveScope s;s.bindingId=value(binding_);s.packageId=package_->currentData().toString().toStdString();
        s.bot=value(bot_);s.bos=items(bo_->text());s.startTime=value(start_);s.endTime=value(end_);
        s.targetCrs=value(targetCrs_);return s;
    }
    std::vector<WellboreRef> ownerRefs()const{
        std::vector<WellboreRef> result;
        for(const auto& s:owners_->text().split(',',Qt::SkipEmptyParts)){
            const auto at=s.indexOf('/');bool ok=false;auto id=s.left(at).trimmed().toLongLong(&ok);
            if(at<=0||!ok||id<=0||s.mid(at+1).trimmed().isEmpty())throw std::runtime_error("请按 井ID/井筒键 填写已核验的归属");
            result.push_back({id,s.mid(at+1).trimmed().toStdString()});
        }
        return result;
    }
    void loadInbox(long long after){
        auto p=project_;
        run([=,this](const auto& c){
            auto rows=c.inbox(p,after,50);
            return [=,this]{
                showInbox(rows,after);
                note(QString("本页 %1 条接收任务。").arg(rows.size()));
            };
        });
    }
    void showInbox(const std::vector<ReceiveTask>& rows,long long after){
        inRows_=rows;inAfter_=after;inbox_->setRowCount(0);
        for(const auto& t:rows)addRow(inbox_,{QString::number(t.id),q(t.resourceName),q(t.bo),q(t.stage),
            QString::number(t.revision),q(t.diagnostic),q(t.storedPath),q(t.sha256)});
    }
    void showJobs(const std::vector<VdbJob>& rows,long long after){
        outRows_=rows;outAfter_=after;jobs_->setRowCount(0);
        for(const auto& j:rows)addRow(jobs_,{QString::number(j.id),q(j.target.name),QString::number(j.revision),stageName(j.stage),q(j.logId),q(j.error)});
    }
    void loadJobs(long long after){
        auto p=project_;
        run([=,this](const auto& c){
            auto rows=c.jobs(p,after,50);
            return [=,this]{
                showJobs(rows,after);
                note(QString("本页 %1 条回传任务。").arg(rows.size()));
            };
        });
    }
    const ReceiveTask& incoming()const{
        int row=inbox_->currentRow();if(row<0||row>=inRows_.size())throw std::runtime_error("请选择接收任务");return inRows_[row];
    }
    std::vector<long long> selectedJobs()const{
        std::vector<long long> ids;
        for(const auto& idx:jobs_->selectionModel()->selectedRows())ids.push_back(outRows_.at(idx.row()).id);
        if(ids.empty())throw std::runtime_error("请选择回传任务");return ids;
    }
    static long long id(const QLineEdit* e){
        bool ok=false;auto n=e->text().toLongLong(&ok);if(!ok||n<=0)throw std::runtime_error("请输入大于零的修订号");return n;
    }
    void buildBinding();
    void fillLocalBinding(const ProfileFields& down, const ProfileFields& up);
    void buildReceive();
    void buildResults();
    void buildSend();
    void buildReferences();
public:
    ProjectPanel(QString directory,Connection connection,const VdbWindowOptions& options,QWidget* parent):
        QWidget(parent),directory_(std::move(directory)),connection_(std::move(connection)),
        channel_(options.channel),agentPath_(options.agentPath),simulatorAgent_(options.simulatorAgent),preset_(options.projectPreset){
        if (options.fixedConnection) localModelCatalog_ = options.localModelCatalog;
        auto* layout=new QVBoxLayout(this);
        auto* bar=new QHBoxLayout;identity_=new QLabel(directory_);identity_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        auto* verify=new QPushButton("核验当前工区");bar->addWidget(identity_,1);bar->addWidget(verify);layout->addLayout(bar);
        tabs_=new QTabWidget;layout->addWidget(tabs_,1);
        log_=new QPlainTextEdit;log_->setObjectName("vdbExchangeLog");log_->setReadOnly(true);log_->setMaximumHeight(105);layout->addWidget(log_);
        buildBinding();buildReceive();buildResults();buildSend();buildReferences();
        if(preset_){
            const auto& s=preset_->scope;
            QStringList bos;for(const auto& bo:s.bos)bos<<q(bo);
            bot_->setText(q(s.bot));bo_->setText(bos.join(','));owners_->setText(preset_->owners);zone_->setText(preset_->timeZone);
            outBot_->setText(q(s.bot));outBo_->setText(bos.value(0));
            tabs_->setCurrentIndex(1);
        }
        connect(verify,&QPushButton::clicked,this,[this]{
            const auto dir=directory_.toStdString();
            run([this,dir,preview=preset_.has_value()](const auto& c){
                auto p=c.identifyProject(dir);
                auto rows=preview?c.inbox(p,0,50):std::vector<ReceiveTask>{};
                auto jobs=preview?c.jobs(p,0,50):std::vector<VdbJob>{};
                return [this,p,preview,rows=std::move(rows),jobs=std::move(jobs)]{
                if(!project_.storeId.empty()&&(project_.storeId!=p.storeId||project_.generation!=p.generation)){
                    note("工区已替换，请关闭此窗口后重新选择工区。");return;
                }
                project_=p;identity_->setText(q(p.directory));note("已核验工区及模型代次。");
                if(preview){
                    showInbox(rows,0);showJobs(jobs,0);
                    if(!rows.empty()){
                        inbox_->selectRow(0);
                        if(rows.front().revision>0)rev_->setText(QString::number(rows.front().revision));
                    }
                    note(QString("已核验工区。接收 %1 条，回传 %2 条。").arg(rows.size()).arg(jobs.size()));
                }
            };},false);
        });
        if(preset_)QTimer::singleShot(0,verify,&QPushButton::click);
    }
};
}
void ProjectPanel::fillLocalBinding(const ProfileFields& down, const ProfileFields& up) {
    if (!selectedPicker_ || selectedPicker_->selectedIdentity().size() != 2) {
        note("请先读取授权并从目录中选择数据集。");
        return;
    }
    const auto identity = selectedPicker_->selectedIdentity();
    const auto settings = connection_().settings;
    const auto model = readLocalVdbModel(localModelCatalog_, settings.software, settings.softwareVersion,
                                         identity[0], identity[1]);
    if (!projectId_->text().isEmpty() && projectId_->text() != model.projectId) {
        note("当前 VDB 项目与本地模型登记的项目不同，请核对所选项目。");
        return;
    }
    const auto package = package_->currentData().toString().toStdString();
    const auto recipient = related_->currentData().toString().toStdString();
    const bool selectedForUpload = selectedPicker_ == outDataset_;
    run([=,this](const WorkstationClient& client) {
        const auto matches = [&](const auto& choices) {
            return std::any_of(choices.begin(), choices.end(), [&](const auto& choice) {
                return q(choice.typeId) == identity[0] && q(choice.typeCode) == identity[1];
            });
        };
        const bool receive = model.download && matches(client.availableDatasets(settings, false, package, {}));
        const bool send = model.upload && matches(client.availableDatasets(settings, true, {}, recipient));
        return [=,this] {
            if (selectedForUpload ? !send : !receive) {
                note("当前会话已无法使用所选数据集的这一方向，请重新读取授权。");
                return;
            }
            // A saved binding is immutable. Different local endpoints or directional
            // registrations need separate identities when reusing a data-service project.
            const auto identityBytes = QJsonDocument(QJsonArray{q(settings.expectedBaseUrl), model.projectId,
                model.reference, workArea_->text(), receive, send}).toJson(QJsonDocument::Compact);
            const auto digest = QCryptographicHash::hash(identityBytes, QCryptographicHash::Sha256).toHex().left(16);
            binding_->setText("local-" + identity[1] + "-" + QString::fromLatin1(digest));
            projectId_->setText(model.projectId);
            registration_->setText(model.reference);
            manifest_->clear();
            down.fill(receive, model.profile);
            up.fill(send, model.profile);
            localBindingContext_ = localBindingContext();
            note("已按当前收发授权填入本地登记。核对后可保存到工区，收件时另选对象及井筒归属。");
        };
    });
}

void ProjectPanel::buildBinding(){
    auto* f=tab("登记与数据集");
    binding_=field(f,"本地绑定编号");projectId_=field(f,"VDB 项目编号");workArea_=field(f,"工区");
    projectId_->setObjectName("vdbReferenceProject");
    source_=combo(f,"来源软件");
    button(f,"读取来源软件",[this]{auto s=connection_().settings;run([=,this](const auto& c){
        auto list=c.availableSoftware(s);return [=,this]{
            QSignalBlocker blocked(source_);source_->clear();source_->addItem("全部来源");
            for(const auto& x:list)source_->addItem(q(x.name),q(x.code));package_->clear();clearCatalogs();note("请选择来源并读取上传记录。");
        };});});
    packagePage_=new QSpinBox;packagePage_->setRange(1,1000000);f->addRow("上传记录页",packagePage_);
    package_=combo(f,"历史上传记录");button(f,"读取上传记录",[this]{readPackages();});
    connect(source_,&QComboBox::activated,this,[this](int){package_->clear();clearCatalogs();packagePage_->setValue(1);readPackages();});
    connect(package_,&QComboBox::activated,this,[this](int){clearCatalogs();datasets(false);});
    inDataset_=new VdbDatasetPicker(VdbDirection::Download);f->addRow("下载数据集",inDataset_);button(f,"读取下载授权",[this]{datasets(false);});
    related_=combo(f,"直发目标软件");related_->addItem("常规回传");
    button(f,"读取可直发软件",[this]{auto s=connection_().settings;run([=,this](const auto& c){
        auto list=c.availableSoftware(s,true);return [=,this]{QSignalBlocker blocked(related_);related_->clear();related_->addItem("常规回传");
            for(const auto& x:list)related_->addItem(q(x.name),q(x.id));clearPicker(outDataset_);note("请选择目标软件后读取上传授权。");};});});
    connect(related_,&QComboBox::activated,this,[this](int){receivers_->clear();datasets(true);});
    outDataset_=new VdbDatasetPicker(VdbDirection::Upload);f->addRow("上传数据集",outDataset_);button(f,"读取上传授权",[this]{datasets(true);});
    typeId_=field(f,"已选数据集 ID");typeCode_=field(f,"已选数据集编码");
    catalogDetails_=new QPlainTextEdit;catalogDetails_->setReadOnly(true);catalogDetails_->setMaximumHeight(100);
    f->addRow("所选平台授权",catalogDetails_);
    for(auto* identity:{typeId_,typeCode_})connect(identity,&QLineEdit::textEdited,this,[this]{
        if(selectedPicker_)selectedPicker_->setCurrentIndex(0);
        selectedPicker_=nullptr;catalogDetails_->clear();
    });
    for(auto* c:{inDataset_,outDataset_})connect(c,&QComboBox::activated,this,[this,c](int){
        const auto identity=c->selectedIdentity();
        selectedPicker_=identity.isEmpty()?nullptr:c;
        typeId_->setText(identity.value(0));typeCode_->setText(identity.value(1));
        catalogDetails_->setPlainText(c->selectedDetails());
    });
    registration_=field(f,"登记依据");manifest_=field(f,"多成员清单依据");
    auto down=ProfileFields(f,"下载"),up=ProfileFields(f,"上传");
    if (!localModelCatalog_.isEmpty()) {
        auto* fill = new QPushButton("填入本地模型登记");
        fill->setObjectName("vdbLocalModelTemplate");
        f->addRow(fill);
        connect(fill, &QPushButton::clicked, this, [=,this] {
            try { fillLocalBinding(down, up); }
            catch (const std::exception& e) { note(QString::fromUtf8(e.what())); }
        });
    }
    if(preset_){
        const auto& b=preset_->binding;
        binding_->setText(q(b.id));projectId_->setText(q(b.projectId));workArea_->setText(q(b.workArea));
        typeId_->setText(q(b.typeId));typeCode_->setText(q(b.downloadModel.typeCode));
        registration_->setText(q(b.registrationReference));manifest_->setText(q(b.memberManifestReference));
        package_->addItem(q(preset_->scope.packageId),q(preset_->scope.packageId));
        down.fill(b.downloadEnabled,b.downloadModel);up.fill(b.uploadEnabled,b.uploadModel);
    }
    button(f,"保存工区登记",[=,this]{
        if (!localBindingContext_.isEmpty() && localBindingContext_ != localBindingContext()) {
            note("登记所用的数据集、项目、工区或收发范围已更改，请重新填入本地模型登记。");
            return;
        }
        auto p=project_;auto s=connection_().settings;VdbBinding b;
        b.id=value(binding_);b.environment=s.expectedBaseUrl;b.software=s.software;b.softwareVersion=s.softwareVersion;
        b.projectId=value(projectId_);b.workArea=value(workArea_);b.typeId=value(typeId_);b.registrationReference=value(registration_);
        b.memberManifestReference=value(manifest_);b.downloadEnabled=down.enabled->isChecked();b.uploadEnabled=up.enabled->isChecked();
        b.downloadModel=down.read(value(typeCode_));b.uploadModel=up.read(value(typeCode_));
        run([=,this](const auto& c){c.bindProject(p,b);return message(this,"已保存绑定。");});
    });
}
void ProjectPanel::buildReferences(){
    enum Lookup { Project, Area, ReceiveObject, ReturnObject, DownloadCrs, UploadCrs };
    auto* form=tab("平台查询");
    auto* kind=combo(form,"查询内容");
    kind->setObjectName("vdbReferenceKind");
    kind->addItems({"项目","工区","接收对象","回传对象","下载目标坐标系","成果文件坐标系"});
    auto* keyword=field(form,"关键词","输入名称或 EPSG 编码");
    auto* codeSearch=new QCheckBox("按 EPSG 编码查找");
    auto* jsonBody=new QCheckBox("按部署约定在 JSON 正文传坐标查询条件");
    form->addRow(codeSearch);form->addRow(jsonBody);
    auto* page=new QSpinBox;
    page->setRange(1,1000000);
    form->addRow("页码",page);
    auto* choices=table(form,{"名称","编码","标识或坐标描述"});
    choices->setObjectName("vdbReferenceResults");
    choices->setSelectionMode(QAbstractItemView::SingleSelection);
    auto context=[=,this]{
        return catalogConnection()+QStringList{QString::number(kind->currentIndex()),keyword->text(),
            QString::number(page->value()),projectId_->text(),bot_->text(),outBot_->text(),
            QString::number(codeSearch->isChecked()),QString::number(jsonBody->isChecked())};
    };
    auto refreshMode=[=]{
        bool crs=kind->currentIndex()==DownloadCrs || kind->currentIndex()==UploadCrs;
        codeSearch->setVisible(crs);jsonBody->setVisible(crs);choices->setRowCount(0);
    };
    refreshMode();
    connect(kind,&QComboBox::currentIndexChanged,this,[=]{page->setValue(1);refreshMode();});
    connect(keyword,&QLineEdit::textChanged,this,[=]{page->setValue(1);choices->setRowCount(0);});
    connect(page,&QSpinBox::valueChanged,this,[=]{choices->setRowCount(0);});
    connect(codeSearch,&QCheckBox::toggled,this,[=]{choices->setRowCount(0);});
    connect(jsonBody,&QCheckBox::toggled,this,[=]{choices->setRowCount(0);});

    button(form,"查询平台",[=,this]{
        const auto query=static_cast<Lookup>(kind->currentIndex());
        const auto settings=connection_().settings;
        const auto objectType=value(query==ReturnObject?outBot_:bot_);
        if((query==ReceiveObject || query==ReturnObject) && objectType.empty()){
            note("请先在接收或回传页填写 VDB 对象类型。");return;
        }
        const auto project=value(projectId_),search=value(keyword);
        const int current=page->value();
        const bool byCode=codeSearch->isChecked();
        const auto location=jsonBody->isChecked()?CrsParameterLocation::JsonBody:CrsParameterLocation::Query;
        const auto requested=context();
        choices->setRowCount(0);
        run([=,this](const WorkstationClient& client){
            QList<QStringList> rows;
            if(query==Project){
                for(const auto& p:client.availableProjects(settings,current,50,search).records)
                    rows.append(QStringList{q(p.name),QString(),q(p.id)});
            }else if(query==DownloadCrs || query==UploadCrs){
                for(const auto& crs:client.availableCrs(settings,byCode,current,50,search,location))
                    rows.append(QStringList{q(crs.description),q(crs.code),q(crs.wkt)});
            }else{
                auto objects=query==Area?client.availableWorkAreas(settings,current,50,search):
                    client.availableObjects(settings,objectType,current,50,project,search);
                for(const auto& obj:objects.records)rows.append(QStringList{q(obj.name),q(obj.code),q(obj.id)});
            }
            return [=,this]{
                if(requested!=context()){note("查询条件已更改，请重新查询。");return;}
                choices->setProperty("queryContext",requested);
                for(const auto& row:rows)addRow(choices,row);
                note(QString("第 %1 页返回 %2 项。").arg(current).arg(rows.size()));
            };
        },false);
    });
    button(form,"使用选中项",[=,this]{
        const int row=choices->currentRow();
        if(row<0 || choices->property("queryContext").toStringList()!=context()){
            note("请在当前查询结果中选择一项。");return;
        }
        const QString name=choices->item(row,0)->text(),identifier=choices->item(row,2)->text();
        switch(static_cast<Lookup>(kind->currentIndex())){
        case Project: projectId_->setText(identifier);break;
        case Area: workArea_->setText(name);break;
        case ReceiveObject: bo_->setText(name);break;
        case ReturnObject: outBo_->setText(name);break;
        case DownloadCrs: targetCrs_->setText(identifier);break;
        case UploadCrs: crs_->setText(identifier);break;
        }
        note("已填入对应表单。");
    });
    button(form,"核对当前工作站用户",[this]{
        auto settings=connection_().settings;
        auto expected=catalogConnection();
        run([=,this](const WorkstationClient& client){
            auto user=client.localUser(settings);
            return [=,this]{
                if(expected!=catalogConnection()){note("连接身份已更改，请重新核对。");return;}
                note(QString("当前用户 %1，软件 %2，版本 %3。").arg(q(user.loginName),q(user.software),q(user.softwareVersion)));
            };
        },false);
    });
}
void ProjectPanel::buildReceive(){
    auto* f=tab("发现与接收");
    bot_=field(f,"VDB 对象类型");bo_=field(f,"VDB 对象","多个对象用半角逗号分隔");
    targetCrs_=field(f,"下载目标坐标系","可在“平台查询”选择 WKT；留空沿用来源坐标系");
    targetCrs_->setObjectName("vdbReferenceDownloadCrs");
    start_=field(f,"起始时间","yyyy-MM-dd HH:mm:ss");end_=field(f,"截止时间","yyyy-MM-dd HH:mm:ss");
    scan_=field(f,"本次扫描编号");scan_->setText(q(uuid()));
    button(f,"开始新的扫描编号",[this]{scan_->setText(q(uuid()));});
    button(f,"发现下一页",[this]{auto p=project_;auto s=connection_();auto filter=scope();auto scan=value(scan_);
        run([=,this](const auto& c){const auto done=c.discover(p,s,scan,filter);return message(this,done?"本次范围已扫描完毕。":"本页已保存，可继续下一页。");});});
    inbox_=table(f,{"任务","资源","对象","状态","修订","诊断","工区内原件","SHA-256"});
    inbox_->setObjectName("vdbInbox");
    button(f,"刷新接收任务",[this]{loadInbox(0);});button(f,"下一页接收任务",[this]{if(!inRows_.empty())loadInbox(inRows_.back().id);});
    owners_=field(f,"已核验的井筒归属","按文件内井顺序填 井ID/井筒键，半角逗号分隔");
    button(f,"推进选中任务",[this]{auto p=project_;auto t=incoming();auto s=connection_();auto owners=ownerRefs();
        run([=,this](const auto& c){c.receiveStep(p,s,t.id,owners);return message(this,"接收步骤已执行，可刷新任务。");});});
    auto* receiveEvidence=field(f,"接收异常的核验依据");auto* receiveLog=field(f,"已核验的转换日志（如适用）");
    button(f,"按核验记录恢复选中任务",[=,this]{auto p=project_;auto t=incoming();auto s=connection_();
        auto e=value(receiveEvidence),log=value(receiveLog);
        run([=,this](const auto& c){c.resumeReceive(p,s,t.id,t.diagnostic,e,log);return message(this,"接收复核已登记。");});});
    button(f,"查看选中修订",[this]{auto t=incoming();if(t.revision<=0){note("这个任务尚未生成修订。");return;}rev_->setText(QString::number(t.revision));tabs_->setCurrentIndex(2);});
    autoReceive_=new QCheckBox("自动接收选定范围");autoReceive_->setChecked(true);f->addRow(autoReceive_);
    autoSend_=new QCheckBox("自动回传此绑定已确认的修订");f->addRow(autoSend_);
    zone_=field(f,"平台时间所在时区","例如 Asia/Shanghai，以现场配置为准");
    button(f,"启用后台处理",[this]{
        Subscription sub;sub.project=project_;sub.connection=connection_();sub.scope=scope();sub.timeZoneId=value(zone_);
        sub.receiveEnabled=autoReceive_->isChecked();sub.sendEnabled=autoSend_->isChecked();auto owners=ownerRefs();
        if(!owners.empty()){
            if(sub.scope.bos.size()!=1)throw std::runtime_error("自动归属必须明确对应一个 VDB 对象");
            sub.confirmedOwners.push_back({sub.scope.bos.front(),sub.scope.bot,owners});
        }
        auto command=uuid();
        run([=,this](const auto& c){c.startSync(command,sub);return message(this,"已启用后台处理，关闭窗口后继续。");});
    });
    button(f,"查询后台覆盖和诊断",[this]{auto p=project_;auto b=value(binding_);run([=,this](const auto& c){
        auto r=c.syncStatus(p,b);return message(this,QString("%1　阶段 %2　已覆盖至 %3\n%4").arg(r.active?"已启用":"已暂停",q(r.phase),q(r.coveredThrough),q(r.lastError)));});});
    button(f,"暂停此绑定后台处理",[this]{auto p=project_;auto b=value(binding_);run([=,this](const auto& c){c.pauseSync(p,b);return message(this,"已暂停。");});});
}
void ProjectPanel::buildResults(){
    auto* f=tab("工区成果与冲突");rev_=field(f,"待查看修订");head_=field(f,"对照的当前修订");
    rev_->setObjectName("vdbRevision");head_->setObjectName("vdbBaseline");
    member_=new QSpinBox;member_->setRange(0,100000);f->addRow("成员序号（从 0 开始）",member_);
    offset_=new QSpinBox;offset_->setRange(0,2147483647);f->addRow("首条记录（从 0 开始）",offset_);
    auto* values=new QPlainTextEdit;values->setReadOnly(true);f->addRow(values);
    values->setObjectName("vdbRevisionValues");
    button(f,"读取并对照修订",[=,this]{
        auto p=project_;auto wanted=id(rev_);auto member=member_->value();auto first=offset_->value();
        const auto other=head_->text().trimmed().isEmpty()?0:id(head_);
        run([=,this](const auto& c){
            auto r=c.revision(p,wanted);QStringList lines;
            auto display=[&](long long version){
                lines<<QString("修订 %1").arg(version);
                for(const auto& row:c.records(p,version,member,first,25)){
                    QStringList fields;for(const auto& prop:row.properties)fields<<q(prop.wireCode)+" = "+q(prop.valueJson);lines<<fields.join("　");
                }
            };
            display(wanted);if(other>0&&other!=wanted)display(other);
            return [=,this]{
                values->setPlainText(lines.join('\n'));head_->setText(QString::number(r.currentRevisionId));
                name_->setText(q(r.resourceName));outBo_->setText(q(r.bo));outBot_->setText(q(r.bot));
                note(QString("资源 %1，当前修订 %2，成员 %3 个。").arg(q(r.resourceName)).arg(r.currentRevisionId).arg(r.members.size()));
            };
        });
    });
    record_=field(f,"待编辑记录序号");wire_=field(f,"VDB 字段编码");editValue_=field(f,"新值（JSON 值）");
    button(f,"将更改存为新修订",[this]{
        auto p=project_;auto expected=id(rev_);bool ok=false;auto index=record_->text().toLongLong(&ok);
        if(!ok||index<0)throw std::runtime_error("请填写从 0 开始的记录序号");
        VdbFieldEdit edit{member_->value(),index,value(wire_),value(editValue_)};
        run([=,this](const auto& c){auto result=c.editResult(p,expected,{edit});return [=,this]{
            rev_->setText(QString::number(result.revisionId));note("修改已保存为独立修订。");
        };});
    });
    button(f,"复核后采用待查看修订",[this]{
        auto p=project_;auto current=id(head_),incoming=id(rev_);
        if(QMessageBox::question(this,"复核冲突",QString("将当前修订 %1 切换为 %2？").arg(current).arg(incoming))!=QMessageBox::Yes)return;
        run([=,this](const auto& c){c.adoptIncoming(p,current,incoming);return message(this,"已采用复核后的修订。");});
    });
    auto* keepRef=field(f,"保留本地版本的复核依据");
    button(f,"复核后保留当前修订",[=,this]{auto p=project_;auto head=id(head_),incoming=id(rev_);auto e=value(keepRef);
        run([=,this](const auto& c){c.keepLocal(p,head,incoming,e);return message(this,"当前本地修订已保留。");});});
}
void ProjectPanel::buildSend(){
    auto* f=tab("成果回传");
    resource_=field(f,"本地资源唯一编号");name_=field(f,"成果名称");outBot_=field(f,"对象类型");outBo_=field(f,"对象");
    crs_=field(f,"成果坐标系");receivers_=field(f,"直发接收人","可填写多个已授权用户名，半角逗号分隔");
    auto* memberNames=field(f,"已核验的出站文件名","缺少原名时按成员顺序填入，半角逗号分隔");
    button(f,"读取可选接收人",[this]{auto s=connection_().settings;run([=,this](const auto& c){
        QStringList names;for(const auto& v:c.availableReceivers(s))names<<q(v);return message(this,names.join("、"));});});
    metadata_=new QPlainTextEdit;metadata_->setPlaceholderText("填写当前上传授权模型要求的元数据，格式为 JSON 对象");metadata_->setMaximumHeight(70);f->addRow("元数据",metadata_);
    button(f,"查看所选上传数据集的元数据要求",[this]{note(outDataset_->currentData(Qt::UserRole+1).toStringList().join('\n'));});
    command_=field(f,"成果确认命令编号");command_->setText(q(uuid()));
    button(f,"为另一份成果新建确认编号",[this]{command_->setText(q(uuid()));});
    button(f,"确认并冻结选定修订",[=,this]{
        auto p=project_;auto version=id(rev_);VdbSendOptions t;
        t.bindingId=value(binding_);t.localResourceId=value(resource_);t.name=value(name_);t.bo=value(outBo_);t.bot=value(outBot_);
        t.crs=value(crs_);t.relatedSoftwareId=related_->currentData().toString().toStdString();t.receivers=items(receivers_->text());
        t.memberNames=items(memberNames->text());
        auto metadata=metadata_->toPlainText().trimmed();
        if(!metadata.isEmpty()){
            auto doc=QJsonDocument::fromJson(metadata.toUtf8());if(!doc.isObject())throw std::runtime_error("元数据需要有效的 JSON 对象");
            const auto obj=doc.object();for(auto it=obj.begin();it!=obj.end();++it){
                auto bytes=QJsonDocument(QJsonArray{it.value()}).toJson(QJsonDocument::Compact);
                t.metadata.push_back({it.key().toStdString(),{},{},bytes.mid(1,bytes.size()-2).toStdString(),false});
            }
        }
        auto cmd=value(command_);if(QMessageBox::question(this,"确认回传成果",QString("冻结修订 %1，绑定 %2，资源 %3？").arg(version).arg(q(t.bindingId),q(t.name)))!=QMessageBox::Yes)return;
        run([=,this](const auto& c){auto j=c.confirmResult(p,cmd,version,t);return message(this,QString("已冻结修订 %1，回传任务 %2。").arg(j.revision).arg(j.id));});
    });
    jobs_=table(f,{"任务","成果","修订","状态","转换日志","诊断"});
    jobs_->setObjectName("vdbJobs");
    button(f,"刷新回传任务",[this]{loadJobs(0);});button(f,"下一页回传任务",[this]{if(!outRows_.empty())loadJobs(outRows_.back().id);});
    button(f,"推进所选回传任务",[this]{auto p=project_;auto s=connection_();auto ids=selectedJobs();
        if(QMessageBox::question(this,"发送或查询转换",QString("推进选中的 %1 个回传任务？").arg(ids.size()))!=QMessageBox::Yes)return;
        run([=,this](const auto& c){c.sendStep(p,s,ids);return message(this,"回传步骤已执行，可刷新任务。");});});
    logId_=field(f,"已独立核验的转换日志 ID");evidence_=field(f,"核对或接收方回读记录编号");
    button(f,"登记待核对提交的日志",[this]{auto p=project_;auto ids=selectedJobs();if(ids.size()!=1)throw std::runtime_error("请选择一个待核对任务");
        auto log=value(logId_),e=value(evidence_);run([=,this](const auto& c){c.reconcileSubmission(p,ids.front(),log,e);return message(this,"核对记录已保存。");});});
    button(f,"登记接收方回读",[this]{auto p=project_;auto ids=selectedJobs();if(ids.size()!=1)throw std::runtime_error("请选择一个已转换的任务");
        auto e=value(evidence_);run([=,this](const auto& c){c.recordReadBack(p,ids.front(),e);return message(this,"接收方回读记录已保存。");});});
    button(f,"复核快照恢复后的目的地",[this]{auto p=project_;auto b=value(binding_),e=value(evidence_);
        run([=,this](const auto& c){c.reviewRestoredBinding(p,b,e);return message(this,"恢复后的绑定已复核。");});});
    button(f,"放行经核验从未提交的恢复任务",[this]{auto p=project_;auto ids=selectedJobs();
        if(ids.size()!=1)throw std::runtime_error("请选择一个恢复的任务");auto e=value(evidence_);
        if(QMessageBox::question(this,"恢复回传","远端历史已确认该任务从未提交，允许重新上传？")!=QMessageBox::Yes)return;
        run([=,this](const auto& c){c.releaseRestoredUnsubmitted(p,ids.front(),e);return message(this,"已记录复核并放行。");});});
}
QWidget* createVdbProjectPanel(const QString& path,std::function<AgentConnection()> connection,
                               const VdbWindowOptions& options,QWidget* parent){
    return new ProjectPanel(path,std::move(connection),options,parent);
}
