#include "transport_test_fixture.h"
#include "paleo_data/catalog.h"
#include "paleo_data/service.h"
#include "paleo_data/vdb_sync.h"
#include <QDirIterator>
#include <QElapsedTimer>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStorageInfo>
#include <QUuid>
#include <atomic>
#include <future>
#include <thread>
#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#include <sys/stat.h>
#endif

using namespace paleo::data;
namespace {
constexpr qint64 blockSize=1024*1024;
constexpr qint64 boundary=4LL*1024*1024*1024;
const QByteArray tail("VDB-END");

void checked(bool ok,const std::string& why){if(!ok)throw std::runtime_error(why);}
struct ProjectDisk {qint64 logical=0,allocated=0;int unavailable=0;};
ProjectDisk projectDisk(const QString& root){
    ProjectDisk result;
    QDirIterator files(root,QDir::Files|QDir::Hidden|QDir::NoSymLinks,QDirIterator::Subdirectories);
    while(files.hasNext()){
        const auto path=files.next();
        result.logical+=files.fileInfo().size();
#ifdef Q_OS_WIN
        const auto h=CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()),FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
        FILE_STANDARD_INFO file{};
        if(h!=INVALID_HANDLE_VALUE && GetFileInformationByHandleEx(h,FileStandardInfo,&file,sizeof(file)))
            result.allocated+=file.AllocationSize.QuadPart;
        else ++result.unavailable;
        if(h!=INVALID_HANDLE_VALUE)CloseHandle(h);
#else
        struct stat info{};
        if(stat(QFile::encodeName(path).constData(),&info)==0)result.allocated+=qint64(info.st_blocks)*512;
        else ++result.unavailable;
#endif
    }
    return result;
}
qint64 processPeakResidentBytes(){
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS memory{};memory.cb=sizeof(memory);
    return K32GetProcessMemoryInfo(GetCurrentProcess(),&memory,sizeof(memory))?qint64(memory.PeakWorkingSetSize):-1;
#else
    struct rusage usage{};if(getrusage(RUSAGE_SELF,&usage)!=0)return -1;
#ifdef Q_OS_MACOS
    return usage.ru_maxrss;
#else
    return qint64(usage.ru_maxrss)*1024;
#endif
#endif
}
// CatalogStorage is the public adapter for a workstation-owned Qt/SQLite
// transaction. Each call opens the same project file on the calling thread.
template<class Action> void catalogConnection(const QString& project,Action action){
    const auto name=QUuid::createUuid().toString();
    struct Cleanup {QString name;~Cleanup(){QSqlDatabase::removeDatabase(name);}} cleanup{name};
    auto db=QSqlDatabase::addDatabase("QSQLITE",name);
    db.setDatabaseName(QDir(project).filePath("data.sqlite"));
    checked(db.open(),db.lastError().text().toStdString());
    QSqlQuery sql(db);CatalogStorage catalog(name.toStdString());
    action(sql,catalog);
}
void execute(QSqlQuery& sql,const QString& statement){
    if(!sql.exec(statement))throw std::runtime_error(sql.lastError().text().toStdString());
}
struct EditTimings {qint64 begin=0,held=0,commit=0,total=0,streamAtCommit=0;};
EditTimings renameResult(const QString& project,const CatalogAsset& old,const std::atomic<qint64>& queued){
    EditTimings times;
    catalogConnection(project,[&](QSqlQuery& sql,CatalogStorage& catalog){
        auto replacement=old;replacement.displayName="Operator accepted scale run";
        std::string error;
        QElapsedTimer clock;clock.start();
        execute(sql,"BEGIN IMMEDIATE");
        times.begin=clock.nsecsElapsed();
        checked(catalog.upsert(replacement,error),error);
        const auto preCommit=clock.nsecsElapsed();
        execute(sql,"COMMIT");
        times.total=clock.nsecsElapsed();times.held=preCommit-times.begin;times.commit=times.total-preCommit;
        times.streamAtCommit=queued.load();
    });
    return times;
}

class LargeDownloadFixture {
public:
    QTcpServer server;
    QByteArray block=QByteArray(blockSize,'g');
    QCryptographicHash digest{QCryptographicHash::Sha256};
    qint64 written=0;
    std::atomic<qint64> queued{0};
    std::function<void()> halfway;
    QElapsedTimer stream;
    qint64 drainNs=0;
    QString error;
    LargeDownloadFixture(){
        demand(server.listen(QHostAddress::LocalHost),"listen");
        QObject::connect(&server,&QTcpServer::newConnection,&server,[this]{
            while(server.hasPendingConnections()){
                auto* socket=server.nextPendingConnection();
                QObject::connect(socket,&QTcpSocket::disconnected,socket,&QObject::deleteLater);
                QObject::connect(socket,&QTcpSocket::readyRead,socket,[this,socket]{
                    auto request=socket->property("request").toByteArray()+socket->readAll();
                    socket->setProperty("request",request);
                    const auto split=request.indexOf("\r\n\r\n");
                    if(split<0 || socket->property("handled").toBool())return;
                    for(const auto& line:request.first(split).toLower().split('\n'))
                        if(line.startsWith("content-length:") && request.size()<split+4+line.mid(15).trimmed().toLongLong())return;
                    socket->setProperty("handled",true);
                    if(!request.startsWith("POST /getTicket") && !request.toLower().contains("ticket: test-only")){
                        error="missing ticket";socket->abort();return;
                    }
                    const auto control=reply(request);
                    if(!control.isUndefined()){
                        socket->write(success(control));socket->disconnectFromHost();return;
                    }
                    if(!request.startsWith("GET /vdb/exchange/downloadFile/large ")){
                        error="wrong download request";socket->abort();return;
                    }
                    stream.start();
                    socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: application/octet-stream\r\n"
                        "Content-Disposition: attachment; filename=\"scale.sgy\"\r\nContent-Length: "+
                        QByteArray::number(boundary+tail.size())+"\r\n\r\n");
                    QObject::connect(socket,&QTcpSocket::bytesWritten,socket,[this,socket]{pump(socket);});
                    pump(socket);
                });
            }
        });
    }
    QString base() const{return QString("http://127.0.0.1:%1/vdb").arg(server.serverPort());}
private:
    QJsonValue reply(const QByteArray& request) const{
        if(request.startsWith("POST /getTicket "))return QJsonObject{{"ticket","test-only"},{"domain",base()},
            {"software","fixture"},{"softwareVersion","1"}};
        if(request.startsWith("GET /vdb/resource/modelResources?upload=false&packageId=pack "))
            return QJsonArray{QJsonObject{{"typeId","scale"},{"typeCode","VDB_2067"},{"isTable",0}}};
        if(request.startsWith("POST /vdb/exchange/getResourceList "))
            return QJsonObject{{"current",1},{"total",1},{"records",QJsonArray{QJsonObject{
                {"resourceId","r"},{"typeId","scale"},{"typeCode","VDB_2067"},{"dataType","sgy"},
                {"resourceName","test stream"},{"bo","block"},{"bot","survey"}}}}};
        if(request.startsWith("POST /vdb/exchange/downloadResources "))
            return QJsonArray{QJsonObject{{"resourceId","r"},{"logId","l"}}};
        if(request.startsWith("POST /vdb/exchange/getDownloadStatus "))
            return QJsonArray{QJsonObject{{"id","l"},{"resourceId","r"},{"typeId","scale"},{"statusCode","SUCCESS"},{"fileId","large"}}};
        return QJsonValue(QJsonValue::Undefined);
    }
    void pump(QTcpSocket* socket){
        while(socket->bytesToWrite()<2*blockSize && written<boundary+tail.size()){
            const auto& part=written<boundary?block:tail;
            if(socket->write(part)!=part.size()){error="socket write failed";socket->abort();return;}
            digest.addData(part);written+=part.size();
            queued.store(written);
            if(written==boundary/2 && halfway)halfway();
        }
        if(written==boundary+tail.size() && socket->bytesToWrite()==0){
            if(!drainNs)drainNs=stream.nsecsElapsed();
            socket->disconnectFromHost();
        }
    }
};
int run(){
    QTemporaryDir directory;
    demand(directory.isValid(),"temporary directory unavailable");
    if(QStorageInfo(directory.path()).bytesAvailable()<2*boundary+256LL*1024*1024){
        std::cerr<<"Insufficient space for full-size exchange test\n";return 77;
    }
    LargeDownloadFixture origin;
    TransportSettings settings;
    settings.software="fixture";settings.softwareVersion="1";settings.expectedBaseUrl=origin.base().toStdString();
    settings.trust=TrustMode::DevelopmentHttp;settings.maxDownloadBytes=boundary+tail.size();
    auto client=TransportFixture::create(settings,origin.server.serverPort());
    client->authenticate();
    const auto project=directory.filePath("project");
    DataService service;std::string error;
    checked(service.createProject(project.toStdString(),"scale",error),error);
    const CatalogAsset label{"test-title","survey","sgy","Pending review"};
    catalogConnection(project,[&](QSqlQuery& sql,CatalogStorage& catalog){
        for(const auto& statement:QString::fromUtf8(CatalogStorage::schemaSql()).split(';',Qt::SkipEmptyParts))
            execute(sql,statement);
        checked(catalog.upsert(label,error),error);
    });
    VdbBinding binding;binding.id="scale";binding.projectId="p";binding.typeId="scale";
    binding.environment=settings.expectedBaseUrl;binding.software=settings.software;binding.softwareVersion=settings.softwareVersion;
    binding.registrationReference="local scale fixture";binding.downloadEnabled=true;binding.downloadModel.typeCode="VDB_2067";
    checked(VdbProject(service).bind(binding,error),error);
    WorkstationSync sync(service,*client,settings);ReceiveScope scope;scope.bindingId="scale";scope.bot="survey";scope.packageId="pack";
    bool done=false;checked(sync.discover("scale",scope,done,error),error);demand(done,"Scale discovery incomplete");
    std::vector<ReceiveTask> tasks;checked(sync.inbox(0,2,tasks,error),error);demand(tasks.size()==1,"Scale task missing");
    const auto id=tasks.front().id;
    checked(sync.receiveStep(id,{},error),error);checked(sync.receiveStep(id,{},error),error);
    checked(sync.inbox(0,2,tasks,error),error);demand(tasks.at(0).stage=="ready","Scale transfer not ready");
    std::future<EditTimings> editor;
    origin.halfway=[&]{editor=std::async(std::launch::async,[&]{return renameResult(project,label,origin.queued);});};
    const auto before=projectDisk(project);
    ProjectDisk sampledPeak=before;int samples=0;
    std::jthread monitor([&](std::stop_token stop){
        while(!stop.stop_requested()){
            const auto current=projectDisk(project);
            sampledPeak.logical=std::max(sampledPeak.logical,current.logical);
            sampledPeak.allocated=std::max(sampledPeak.allocated,current.allocated);
            sampledPeak.unavailable+=current.unavailable;++samples;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    });
    QElapsedTimer timer;timer.start();
    checked(sync.receiveStep(id,{},error),error);
    const auto downloadSealNs=timer.nsecsElapsed();
    monitor.request_stop();monitor.join();
    demand(editor.valid(),"Missing concurrent edit");
    const auto edit=editor.get();
    demand(edit.streamAtCommit>=boundary/2 && edit.streamAtCommit<boundary,"Edit did not commit during the transfer");
    service.closeProject();
    checked(service.openProject(project.toStdString(),error),error);
    checked(sync.inbox(0,2,tasks,error),error);
    demand(tasks.size()==1 && tasks.at(0).stage=="downloaded","Sealed transfer not durable on reopen");
    QString path,downloadSha;
    catalogConnection(project,[&](QSqlQuery& sql,CatalogStorage& catalog){
        CatalogSnapshot persisted;checked(catalog.load(persisted,error),error);
        demand(persisted.assets.size()==1 && persisted.assets[0].id==label.id &&
               persisted.assets[0].displayName=="Operator accepted scale run","Concurrent edit was not durable");
        execute(sql,"SELECT local_path,sha FROM vdb_exchange_inbox WHERE stage='downloaded'");
        demand(sql.next(),"Missing sealed file receipt");path=QDir(project).filePath(sql.value(0).toString());downloadSha=sql.value(1).toString();
    });
    QFile source(path);
    demand(source.open(QIODevice::ReadOnly),"sealed download missing");
    const auto bytes=source.size();
    demand(origin.error.isEmpty() && origin.written==bytes && bytes==boundary+tail.size() && origin.drainNs>0,
           "incorrect 64-bit transfer");
    QCryptographicHash verified(QCryptographicHash::Sha256);
    demand(verified.addData(&source) && verified.result()==origin.digest.result() &&
           downloadSha==QString::fromLatin1(verified.result().toHex()),"full-stream file digest mismatch");
    source.close();
    Fixture receiver;
    auto upload=TransportFixture::create(receiver.settings(),receiver.port(),MultipartProfile{"synthetic-scale-profile",boundary,false});
    receiver.login();upload->authenticate();
    receiver.expect("POST","/exchange/multipartUploadlargefile",success("ok"),[](const Request& r){
        demand(r.body.contains("name=\"partNumber\"\r\n\r\n33\r\n") &&
               r.body.contains("\r\n\r\nVDB-END\r\n"),"incorrect bytes at offset 4 GiB");
    });
    upload->uploadPart("scale-task",33,path.toStdString(),bytes,128LL*1024*1024);
    receiver.verify();
    const auto sealed=projectDisk(project);
    const auto peak=processPeakResidentBytes();
    demand(peak>0 && samples>0,"Missing resource measurements");
    std::cout<<"bytes="<<bytes<<" sha256="<<downloadSha.toStdString()<<" offset_part=33 tail_bytes="<<tail.size()
             <<" sender_stream_drain_ns="<<origin.drainNs<<" sender_stream_mib_per_s="<<(bytes/1048576.0)/(origin.drainNs/1e9)
             <<" download_and_seal_wall_ns="<<downloadSealNs<<" process_peak_resident_bytes="<<peak
             <<" project_baseline_allocated_bytes="<<before.allocated<<" sampled_peak_project_logical_bytes="<<sampledPeak.logical
             <<" sampled_peak_project_allocated_bytes="<<sampledPeak.allocated<<" sealed_project_allocated_bytes="<<sealed.allocated
             <<" disk_samples="<<samples<<" disk_unavailable_file_observations="<<sampledPeak.unavailable
             <<" catalog_edit_transaction_wall_ns="<<edit.total<<" begin_immediate_call_ns="<<edit.begin
             <<" known_write_lock_held_ns="<<edit.held<<" commit_call_ns="<<edit.commit
             <<" sender_bytes_queued_at_edit_commit="<<edit.streamAtCommit<<"\n";
    return 0;
}
}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    try{return run();}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
