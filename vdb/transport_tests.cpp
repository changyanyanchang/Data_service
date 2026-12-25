#include "transport_test_fixture.h"
#include <QElapsedTimer>
template<class F> static void fails(TransportFailure category,F f) {
    try {f();} catch(const TransportError& e){if(e.kind()==category)return;throw;}
    throw std::runtime_error("Expected transport failure");
}
static QJsonArray datasets() {
    return {QJsonObject{{"typeId","type"},{"typeCode","VDB_3"},{"isTable",1},{"botPts","{\"well\":[\"a\"]}"},
        {"metaFeilds",QJsonArray{QJsonObject{{"bot","well"},{"metaDataDtos",QJsonArray{QJsonObject{
            {"metaCode","unit"},{"metaName","Unit"},{"metaDataType","string"},{"required",true}}}}}}}}};
}
static QByteArray fileContents(const QString& path) {
    QFile f(path);demand(f.open(QIODevice::ReadOnly),"Open test file failed");return f.readAll();
}
static void ordinary() {
    Fixture f;
    auto t=TransportFixture::create(f.settings(),f.port());
    f.login();t->authenticate();
    f.expect("GET","/resource/modelResources?upload=false&packageId=p%26q",success(datasets()));
    const auto model=t->datasets(false,"p&q");
    demand(model.size()==1 && model.front().metadata.front().fields.front().required,"Lost model metadata");
    demand(model.front().botPtsJson=="{\"well\":[\"a\"]}","Lost botPts shape");
    const std::string rid="9007199254740993123";
    QJsonObject row{{"resourceId",QString::fromStdString(rid)},{"typeId","type"},{"typeCode","VDB_3"},{"dataType","json"}};
    f.expect("POST","/exchange/getResourceList",success(QJsonObject{{"current",1},{"total",1},{"records",QJsonArray{row}}}),
        [](const Request& r){demand(r.object()==QJsonObject{{"current",1},{"size",100},{"types",QJsonArray{"type"}},{"bot","well"}},
            "Wrong query shape");});
    ResourceQuery query;query.bot="well";query.typeIds={"type"};
    demand(t->resources(query).records.front().resourceId==rid,"Resource ID lost precision");
    f.expect("POST","/exchange/downloadResources",success(QJsonArray{QJsonObject{{"resourceId",QString::fromStdString(rid)},{"logId","log"}}}),
        [&](const Request& r){auto o=r.object();demand(o.value("bot")=="well" && o.value("typeId")=="type" &&
            o.value("resources").toArray().first().toObject()==QJsonObject{{"resourceId",QString::fromStdString(rid)}},"Wrong download shape");});
    demand(t->requestDownload("well","type",{{rid}}).at(0).logId=="log","Missing log");
    f.expect("POST","/exchange/getDownloadStatus",success(QJsonArray{QJsonObject{{"id","log"},{"resourceId",QString::fromStdString(rid)},
        {"typeId","type"},{"statusCode","SUCCESS"},{"fileId","file"}}}),[](const Request& r){demand(r.array()==QJsonArray{"log"},"Expected bare array");});
    demand(t->statuses({"log"}).at(0).state==ExchangeState::Success,"Wrong log state");
    QTemporaryDir tmp;demand(tmp.isValid(),"Test directory failed");
    const auto path=tmp.filePath("original");
    const QByteArray bytes("{\"MD\":123.75}");
    f.expect("GET","/exchange/downloadFile/file",response(bytes,"Content-Disposition: attachment; filename=\"../../wrong\"\r\n"));
    const auto receipt=t->download("file",path.toStdString());
    demand(fileContents(path)==bytes && receipt.bytes==bytes.size() &&
        receipt.sha256==QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex().toStdString(),"Download changed bytes");
    fails(TransportFailure::LocalFile,[&]{t->download("file",path.toStdString());});
    f.expect("GET","/exchange/downloadFile/file",response("login page","Content-Type: text/html\r\n"));
    auto missing=tmp.filePath("partial");
    fails(TransportFailure::Contract,[&]{t->download("file",missing.toStdString());});
    demand(!QFileInfo::exists(missing),"Partial file published");
    f.expect("POST","/exchange/uploadFile",success("in-file"),[&](const Request& r){
        demand(r.headers.value("content-type").startsWith("multipart/form-data;") &&
          r.body.contains("name=\"fileContent\"; filename=\"f.json\"") && r.body.contains(bytes),"Invalid ordinary upload");});
    demand(t->upload(path.toStdString(),"f.json")=="in-file","Wrong file ID");
    UploadResource item;
    item.bo="a";item.bot="well";item.resourceId="local";item.resourceName="freeze";item.typeId="type";item.fileIds={"in-file","aux"};
    f.expect("GET","/resource/modelResources?upload=true",success(datasets()));
    fails(TransportFailure::InvalidArgument,[&]{t->submit({item});});
    item.metadata={{"unit","","","\"m\""}};
    f.expect("GET","/resource/modelResources?upload=true",success(datasets()));
    f.expect("POST","/exchange/saveResourceList",success(QJsonArray{"out-log"}),[](const Request& r){
        auto item=r.object().value("resourceList").toArray().first().toObject();
        demand(item.value("fileIds")=="in-file,aux" && item.value("resourceId")=="local" &&
          item.value("metadatas").toArray().first().toObject().value("metaDataValue")=="m","Wrong submission resource");
    });
    demand(t->submit({item})==std::vector<std::string>{"out-log"},"Wrong submission logs");
    f.expect("GET","/resource/modelResources?upload=true",success(datasets()));
    f.expect("POST","/exchange/saveResourceList",response("invalid json"));
    fails(TransportFailure::SubmissionUnknown,[&]{t->submit({item});});
    f.expect("POST","/exchange/getDownloadStatus",response("{\"code\":1,\"msg\":\"test\"}","Content-Type: application/json\r\n"));
    fails(TransportFailure::RemoteFailure,[&]{t->statuses({"log"});});
    f.expect("GET","/basic/sourceList",response("","Location: /unexpected\r\n","302 Found"));
    fails(TransportFailure::Configuration,[&]{t->sources();});f.verify();
}
static void multipart() {
    Fixture f;
    auto without=TransportFixture::create(f.settings(),f.port());
    fails(TransportFailure::Configuration,[&]{without->multipartState("f.sgy",7,4);});
    auto t=TransportFixture::create(f.settings(),f.port(),MultipartProfile{"synthetic-test-only",4000000001LL,true});
    f.login();t->authenticate();
    QJsonObject plan{{"id","big"},{"isMerge",false},{"parts",QJsonArray{QJsonObject{{"partNumber",2},{"uploaded",false}},
        QJsonObject{{"partNumber",1},{"uploaded",true}}}}};
    f.expect("POST","/exchange/getMultipartlargefile",success(plan),[](const Request& r){
        auto o=r.object();demand(o.value("fileId")=="big" && o.value("totalSize")=="7" && o.value("partSize")=="4","Wrong resume request");});
    const auto status=t->multipartState("f.sgy",7,4,"big");
    demand(!status.merged && status.parts.at(0).number==2 && status.parts.at(1).uploaded,"Wrong part flags");
    QTemporaryDir temp; const auto path=temp.filePath("f.sgy");
    QFile file(path);demand(file.open(QIODevice::WriteOnly)&&file.write("ABCDXYZ")==7,"Prepare slice");file.close();
    f.expect("POST","/exchange/multipartUploadlargefile",success("ok"),[](const Request& r){
        demand(r.body.contains("name=\"partData\"") && r.body.contains("name=\"partNumber\"\r\n\r\n2\r\n") &&
               r.body.contains("name=\"fileId\"\r\n\r\nbig\r\n") && r.body.contains("\r\n\r\nXYZ\r\n") && !r.body.contains("ABCD"),"Wrong part bytes");});
    t->uploadPart("big",2,path.toStdString(),7,4);
    f.expect("POST","/exchange/mergeChunkedfiles",success("merged"),[](const Request& r){
        demand(r.object()==QJsonObject{{"fileId","big"}},"Wrong merge request");});
    t->merge("big");
    f.expect("POST","/exchange/getMultipartlargefile",success(QJsonObject{{"id","big"},{"isMerge",true}}));
    demand(t->multipartState("f.sgy",7,4,"big").merged,"Lost merged state");f.verify();
}
static void sessions() {
    Fixture f;
    auto t=TransportFixture::create(f.settings(),f.port());
    f.expect("POST","/getTicket",response(R"({"code":1,"msg":"Credential not found; test-private-detail","data":null})"));
    try{
        t->authenticate();
        demand(false,"Expected a rejected helper session");
    }catch(const TransportError& e){
        demand(e.kind()==TransportFailure::Authentication &&
               QByteArray(e.what()).contains("helper rejected") && !QByteArray(e.what()).contains("private-detail"),
               "Unrecognized helper failure exposed its details");
    }
    f.login("http://127.0.0.1:1/unrelated");
    fails(TransportFailure::Configuration,[&]{t->authenticate();});
    fails(TransportFailure::Authentication,[&]{t->sources();});
    f.login();t->authenticate();
    f.expect("GET","/basic/sourceList",response("{}","","401 Unauthorized"));
    fails(TransportFailure::Authentication,[&]{t->sources();});
    fails(TransportFailure::Authentication,[&]{t->sources();});
    f.verify();
}
static void lookupContracts() {
    Fixture f;
    auto transport=TransportFixture::create(f.settings(),f.port());
    fails(TransportFailure::Authentication,[&]{transport->localUser();});
    f.login();transport->authenticate();
    const QJsonObject obj{{"id","90071992547409933"},{"code","wire-code"},{"name","display name"}};
    const auto page=[](const QJsonObject& row){return QJsonObject{{"current",1},{"total",1},{"records",QJsonArray{row}}};};
    f.expect("GET","/resource/pageBosByArea?current=1&size=3&bo=A%26B",success(page(obj)));
    const auto areas=transport->workAreas(1,3,"A&B");
    demand(areas.records.at(0).id=="90071992547409933" && areas.records.at(0).code=="wire-code","Lost area identity");
    f.expect("GET","/resource/pageBosByBot?current=1&size=2&bot=bore&projectId=p%26q&bo=want",success(page(obj)));
    demand(transport->objects("bore",1,2,"p&q","want").records.at(0).name=="display name","Missing object name");
    fails(TransportFailure::InvalidArgument,[&]{transport->objects("",1,2);});
    fails(TransportFailure::InvalidArgument,[&]{transport->workAreas(1,0);});
    f.expect("GET","/projectBoRelInfo/getProjectList?current=1&size=7&projectName=name&userName=user",
             success(page(QJsonObject{{"projectId","p"},{"projectName","display"},{"createBy","creator"}})));
    demand(transport->projects(1,7,"name","user").records.at(0).creator=="creator","Missing project creator");
    const QJsonArray crs{QJsonObject{{"code","4326"},{"description","WGS 84"},{"wkt","WKT from server"}}};
    f.expect("POST","/crs/getCrsListByPage?current=2&size=1&isCodeSearch=true&keyword=4326",success(crs),
             [](const Request& r){demand(r.body.isEmpty(),"Unexpected query-mode CRS body");});
    demand(transport->crs(true,2,1,"4326").at(0).wkt=="WKT from server","Changed WKT");
    f.expect("POST","/crs/getCrsListByPage",success(crs),[](const Request& r){
        demand(r.object()==QJsonObject{{"current",1},{"size",1},{"isCodeSearch",false},{"keyword","WGS 84"}},"Invalid CRS JSON form");
    });
    demand(transport->crs(false,1,1,"WGS 84",CrsParameterLocation::JsonBody).at(0).code=="4326","Missing CRS code");
    QJsonObject user{{"software","fixture"},{"softwareVersion","2.0"},{"loginName","user"}};
    f.expect("POST","/decryptTicket",success(user),[](const Request& r){
        demand(r.object()==QJsonObject{{"ticket","fixture-ticket"}},"Wrong decryptTicket body");
    });
    demand(transport->localUser().loginName=="user","Missing authenticated user");
    user["software"]="other";f.expect("POST","/decryptTicket",success(user));
    fails(TransportFailure::Authentication,[&]{transport->localUser();});
    fails(TransportFailure::Authentication,[&]{transport->workAreas(1,1);});
    f.verify();
}
static void helperPortSetting() {
    Fixture f,helper;
    auto settings=f.settings();
    settings.helperPort=helper.port();       // the public constructor must honour the setting, not the base URL port
    Transport transport(settings);
    helper.login(QString::fromStdString(f.base()));
    transport.authenticate();      // must reach the helper fixture's ephemeral port
    f.expect("GET","/basic/sourceList",success(QJsonArray{}));
    demand(transport.sources().empty(),"Request did not reach the fixture platform");
    demand(transport.settings().helperPort==int(helper.port()),"Effective helper port not reported");
    auto invalid=settings;
    for (int port : {0,-1,65536,70000}) {
        invalid.helperPort=port;
        fails(TransportFailure::InvalidArgument,[&]{(void)Transport(invalid);});
    }
    invalid.helperPort=65535;(void)Transport(invalid);   // the upper bound is inclusive; construction does no I/O
    helper.verify();
    f.verify();
}
static void cancellation() {
    Fixture f;
    auto settings=f.settings();settings.helperPort=f.port();
    Transport transport(settings);
    f.login();transport.authenticate();
    QTemporaryDir tmp;demand(tmp.isValid(),"Test directory failed");
    const auto path=tmp.filePath("cancelled");
    const auto reply=response("{\"MD\":1}","Content-Disposition: attachment; filename=\"a.json\"\r\n");
    transport.setCancelCheck([]{return true;});
    f.expect("GET","/exchange/downloadFile/file",reply);
    fails(TransportFailure::Cancelled,[&]{transport.download("file",path.toStdString());});
    demand(!QFileInfo::exists(path),"Cancelled download published a file");
    transport.setCancelCheck({});
    f.expect("GET","/exchange/downloadFile/file",reply);
    demand(transport.download("file",path.toStdString()).bytes==QByteArray("{\"MD\":1}").size(),
           "Download after clearing the check failed");
    // While no block arrives only the poll timer can stop the request: long before the inactivity timeout.
    transport.setCancelCheck([]{return true;});
    f.stall("GET","/basic/sourceList");
    QElapsedTimer clock;clock.start();
    fails(TransportFailure::Cancelled,[&]{transport.sources();});
    demand(clock.elapsed()<settings.inactivityTimeoutMs,"Cancellation waited for the inactivity timeout");
    transport.setCancelCheck({});
    // A cancel that lands while the submission POST is in flight leaves the outcome unknown.
    UploadResource item;item.bo="a";item.bot="well";item.resourceId="local";item.resourceName="freeze";
    item.typeId="type";item.fileIds={"in-file","aux"};item.metadata={{"unit","","","\"m\""}};
    f.expect("GET","/resource/modelResources?upload=true",success(datasets()));
    f.expect("POST","/exchange/saveResourceList",success(QJsonArray{"out-log"}),[&](const Request&){
        transport.setCancelCheck([]{return true;});});
    fails(TransportFailure::SubmissionUnknown,[&]{transport.submit({item});});
    transport.setCancelCheck({});
    f.verify();
}
static void directDeliveryV28() {
    Fixture f;
    auto t=TransportFixture::create(f.settings(),f.port());
    f.login();t->authenticate();
    const QJsonArray related{QJsonObject{{"softwareId","sw-1"},{"softwareName","GeoScope"},{"software","GeoScope"},{"versionEx","5.1.0"}}};
    const QJsonObject dept{{"id","1"},{"parentId","0"},{"name","Root"},{"userList",QJsonArray{QJsonObject{{"id","u1"},{"username","alice"}}}}};
    f.expect("GET","/basic/relatedSoftwareList",success(related));
    f.expect("GET","/user/getDeptTree",success(dept));
    f.expect("GET","/resource/modelResources?upload=true&relatedSoftwareId=sw-1",success(datasets()));
    f.expect("POST","/exchange/saveResourceList",success(QJsonArray{"dir-log"}),[](const Request& r){
        const auto o=r.object();
        demand(o.value("receivers")==QJsonArray{"alice"},"Missing direct receivers");
        demand(o.value("softwareReceiver")=="GeoScope","Missing V2.8 softwareReceiver");
    });
    UploadResource item;
    item.bo="a";item.bot="well";item.resourceId="local";item.resourceName="freeze";item.typeId="type";item.fileIds={"in-file"};
    item.metadata={{"unit","","","\"m\""}};
    demand(t->submit({item},{"alice"},"sw-1")==std::vector<std::string>{"dir-log"},"Wrong direct submission log");
    f.verify();
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    try {ordinary();multipart();sessions();lookupContracts();helperPortSetting();cancellation();directDeliveryV28();return 0;}
    catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
}
