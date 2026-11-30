#include "paleo_data/vdb_codec.h"
#include "paleo_data/vdb_jobs.h"
#include "paleo_data/service.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtEndian>
#include <algorithm>
#include <iostream>
#include <stdexcept>

using namespace paleo::data;

namespace {
void require(bool ok,const std::string& why) { if (!ok) throw std::runtime_error(why); }

struct Fixture {
    QTemporaryDir dir;
    std::string error;
    VdbDecodedFile result;
    VdbCodecProfile profile;
    Fixture() {
        require(dir.isValid(),"fixture directory");
        profile.typeCode = "VDB_3";
        profile.layout = VdbJsonLayout::SingleRecord;
        profile.layoutEvidence = "synthetic approved layout for contract test";
    }
    std::string path(const QString& name) { return dir.filePath(name).toUtf8().toStdString(); }
    void set(const QByteArray& bytes) {
        QFile file(dir.filePath("asset")); require(file.open(QIODevice::WriteOnly),"fixture open");
        require(file.write(bytes) == bytes.size(),"fixture bytes");
    }
    QByteArray read(const QString& name) {
        QFile file(dir.filePath(name)); require(file.open(QIODevice::ReadOnly),"read output");
        return file.readAll();
    }
    bool decode(VdbFileFormat format = VdbFileFormat::Json) {
        return decodeVdbFile(profile,format,path("asset"),result,error);
    }
    void failDecode(const QByteArray& bytes,const std::string& why) {
        set(bytes);
        require(!decode() && error.find(why) != std::string::npos,error + " (expected " + why + ")");
        require(result.records.empty() && result.model.wells.empty(),"failure clears previous values");
    }
};

const QByteArray layer = R"({"Well_Name":"SYN-W","Wellbore_Name":"侧钻-2","Strata_Name":"T","STRATA_LEVEL":"组","Top_MD":-17.25,"Bottom_MD":0,"Longitude":121.25,"Latitude":34.0,"Remark":null})";

void layers() {
    Fixture f;
    auto bytes = layer;
    bytes.replace(",\"Remark\":null",""); // not an A02 field in VDB_3.
    f.set(bytes);
    require(f.decode(),f.error);
    auto& well = f.result.model.wells.at(0);
    require(well.wellbore.wellboreName == "侧钻-2","source wellbore");
    const auto& track = well.wellbore.intervalTracks.at(0);
    const auto& interval = track.intervals.at(0);
    require(track.trackName == "组" && track.depthInfo.depthUnit == "m" && interval.intervalName == "T" &&
            interval.topDepth == -17.25 && interval.bottomDepth == 0 && interval.sourceRow == 1,"native object");
    auto records = f.result.records;
    auto& fields = records.at(0).properties;
    auto top = std::find_if(fields.begin(),fields.end(),[](const VdbProperty& item){return item.projectRow == 27;});
    require(top != fields.end() && top->wireCode == "MD","project row alias");
    top->valueJson = "-16.50";
    const auto thickness=std::ranges::find(fields,std::string_view("Measure_Thickness"),&VdbProperty::wireCode);
    require(thickness!=fields.end() && thickness->valueJson=="17.25","computed input thickness");
    thickness->valueJson="16.5";
    require(writeVdbJsonFile(f.profile,records,f.path("result"),f.error),f.error);
    const auto output = f.read("result");
    require(output.contains("\"MD\":-16.50") && !output.contains("Top_MD") && !output.contains("-17.25"),
            "export is produced from the selected revision");
    require(!writeVdbJsonFile(f.profile,records,f.path("result"),f.error) && f.read("result") == output,
            "existing output preserved");
    top->valueJson = R"(0,"rogue":42)";
    require(!writeVdbJsonFile(f.profile,records,f.path("invalid"),f.error) &&
            !QFile::exists(f.dir.filePath("invalid")),"injected fields cannot reach disk");

    f.failDecode(layer,"VdbUnknownField");
    f.failDecode(QByteArray(bytes).replace("\"Bottom_MD\":0","\"Bottom_MD\":null"),"VdbMissingField");
    f.failDecode(QByteArray(bytes).replace("\"Bottom_MD\":0","\"Bottom_MD\":0,\"Bottom_MD\":1"),"VdbDuplicateField");
    f.failDecode(QByteArray(bytes).replace("\"Top_MD\":-17.25","\"Top_MD\":9007199254740993,\"MD\":9007199254740992"),
                 "VdbFieldAliasConflict");
    f.failDecode(QByteArray(bytes).replace("-17.25","-17.251"),"VdbFieldPrecision");
    f.failDecode(QByteArray(bytes).replace("-17.25","\"-17.25\""),"VdbFieldType");
    f.failDecode(bytes+"[]","VdbJsonTrailingData");
    f.set(QByteArray(bytes).replace("-17.25","-17.250,\"MD\":-1.725e1"));
    require(f.decode(),f.error);
    f.profile.layout = VdbJsonLayout::NamedRecordArray;
    f.profile.arrayMember = "结果";
    f.set("{\"结果\":["+bytes+","+QByteArray(bytes).replace("侧钻-2","侧钻-3")+"]}");
    require(f.decode(),f.error);
    require(f.result.model.wells.size() == 2 && f.result.records.size() == 2,"separate bores");
    f.profile.maxRecords = 1;
    require(!f.decode() && f.result.records.empty(),"budget prevents partial results");
    f.profile.layoutEvidence.clear();
    require(!f.decode() && f.error == "VdbJsonLayoutUnconfirmed","undocumented layout");
}

void dataSets() {
    Fixture f;
    f.profile.typeCode = "VDB_11";
    f.set(R"({"Well_Name":"W","MD":23,"Rock_Density":2.61,"Grain_Density":2.72})");
    require(f.decode(),f.error);
    const auto& sample = f.result.model.wells.at(0).wellbore.sampleTables.at(0).samples.at(0);
    require(sample.measurements.size() == 2 &&
            sample.measurements.at(0).numericValue == 2.61 && sample.measurements.at(1).numericValue == 2.72,
            "density measurements stay distinct");
    f.profile.typeCode = "VDB_303";
    f.set(R"({"Longitude":121,"Latitude":20,"Z":-17,"Index":9007199254740993,"Fault_Name":"F","Trace":"001"})");
    require(f.decode(),f.error);
    const auto& segment = f.result.model.seismicInterpretations.at(0);
    require(segment.dimension == SeismicDimension::Line2D && segment.domain == SeismicVerticalDomain::Time &&
            segment.points[0].cdp == "001" && segment.points[0].stickLabel == "9007199254740993" &&
            segment.points[0].zTime == -17 && !std::isfinite(segment.points[0].zDepth),"fault geometry identity");
    require(writeVdbJsonFile(f.profile,f.result.records,f.path("fault"),f.error),f.error);
    require(f.read("fault").contains("9007199254740993") && f.read("fault").contains("\"Longitude\""),
            "A02 supporting columns and long integer are preserved");
    f.profile.typeCode = "VDB_314";
    f.set(R"({"Longitude":121,"Latitude":20,"Z":17.50})");
    require(f.decode(),f.error);
    require(!f.result.model.issues.empty() && f.result.model.issues.back().code == "VDB_Z_UNIT_CONFLICT",
            "conflicting units do not become native depth");
    const auto& depth = f.result.model.seismicInterpretations.at(0);
    require(depth.domain == SeismicVerticalDomain::Depth && depth.verticalUnit.empty() &&
            !std::isfinite(depth.points[0].zTime) && !std::isfinite(depth.points[0].zDepth),
            "an unresolved depth never becomes time or metre depth");
    require(writeVdbLocalRevisionFile(f.profile,f.result.records,f.path("local-edit"),f.error),f.error);
    require(!writeVdbJsonFile(f.profile,f.result.records,f.path("forbidden"),f.error),"upload direction pending");
    f.profile.typeCode = "VDB_504";
    require(!f.decode() && f.error.starts_with("VdbFileFormatMismatch"),"unconfirmed sedimentary map");
}

void scientificSemantics() {
    Fixture f;
    f.profile.typeCode="VDB_1";
    f.set(R"({"Well_Name":"SYN","Wellbore_Name":"MAIN","Longitude":120.3,"Latitude":32.1,"X":12345,"Y":4444,"Horizontal_coordinate_system":"survey WKT","Coord_Units":"ft","KB":3.4,"Elevation_datum":"local datum","Surface_Elevation":-12.5})");
    require(f.decode(),f.error);
    const auto& info=f.result.model.wells.at(0).wellInfo;
    const auto& head=info.headerDetails.value();
    require(head.longitude==120.3 && head.latitude==32.1 && head.projectedX==12345 && head.projectedY==4444 &&
        head.declaredCrs=="survey WKT" && head.declaredCoordinateUnit=="ft" && head.projectedCrs.empty() &&
        head.geographicCrs.empty() && !std::isfinite(info.wellheadX) && head.verticalReference=="local datum" &&
        head.surfaceElevation==-12.5 && head.kellyBushingElevation==3.4,"distinct coordinate roles and datum");
    f.profile.requiredWireCodes={"UWI"};
    require(!f.decode() && f.error.find("UWI")!=std::string::npos,"conditional field did not apply");
    f.profile.requiredWireCodes.clear();
    f.profile.typeCode="VDB_16";
    f.set(R"({"Well_Name":"SYN","MD":100,"TVD":82,"TVDSS":-41,"TWT":-9.25})");
    require(f.decode(),f.error);
    const auto& table=f.result.model.wells.at(0).timeDepthRelations.at(0);
    const auto& p=table.depthTimePairs.at(0);
    require(table.timeType=="TWT" && table.timeUnit=="ms" && table.timeReference.empty() && table.timeSign.empty() &&
        table.depthInfo.mdReference.empty() && table.positionDepthInfo.tvdssReference.empty() &&
        p.depthValue==100 && p.verticalDepth==82 && p.z==-41 && p.timeValue==-9.25,
        "no implicit datum, sign change or one-way conversion");
    f.profile.typeCode="VDB_11";
    f.failDecode(R"({"Well_Name":"SYN","MD":1,"Porosity":"<0.01"})","VdbFieldType");
    f.profile.typeCode="VDB_7";
    f.set(R"({"Well_Name":"SYN","Coring_Times":1,"Top_MD":-5,"Bottom_MD":0,"Description":"孔隙度<0.01；原文"})");
    require(f.decode(),f.error);
    const auto& text=f.result.model.wells.at(0).wellbore.sampleTables.at(0).samples.at(0).measurements.back();
    require(!std::isfinite(text.numericValue) && text.originalText=="孔隙度<0.01；原文","qualified text stays textual");
}

void binaries() {
    Fixture f;
    f.profile.typeCode = "VDB_5";
    const QByteArray las =
        "~Version\nVERS. 2.0 : LAS\nWRAP. NO\n~Well\nWELL. SYN-LAS\nNULL. -999.25\n"
        "~Curve\nDEPT.M : MD\nGR.API : Gamma\n~Ascii\n1.0 -999.25\n2.0 -3\n";
    f.set(las);
    require(f.decode(VdbFileFormat::Las),f.error);
    auto& set = f.result.model.wells.at(0).wellbore.logSets.at(0);
    require(set.depthInfo.depthType == "MD" && set.logCurves.at(0).sampleValues.at(1) == -3 &&
            f.result.model.declaredNullValues.at(0) == -999.25,"extensionless original LAS");
    f.set(QByteArray(las).replace("2.0 : LAS","1.2 : LAS"));
    require(!f.decode(VdbFileFormat::Las),"do not accept a different LAS version");
    f.set(las);
    f.profile.boundLasWellName = "SYN-OTHER";
    require(!f.decode(VdbFileFormat::Las),"mismatched bound well");
    f.profile.typeCode = "VDB_2067";
    require(!f.decode(VdbFileFormat::SegY),"LAS bytes cannot be published as SEG-Y");
    constexpr int samples = 3, stride = 240 + samples*4;
    QByteArray segy(3600+2*stride,0);
    qToBigEndian<quint16>(2000,segy.data()+3216);
    qToBigEndian<quint16>(samples,segy.data()+3220);
    qToBigEndian<quint16>(5,segy.data()+3224);
    qToBigEndian<quint16>(0x0100,segy.data()+3500);
    qToBigEndian<quint16>(1,segy.data()+3502);
    for (int i=0;i<2;++i) {
        auto* h = segy.data()+3600+i*stride;
        qToBigEndian<quint16>(samples,h+114); qToBigEndian<quint16>(2000,h+116);
        qToBigEndian<qint32>(10+i,h+188); qToBigEndian<qint32>(20,h+192);
    }
    f.set(segy);
    require(f.decode(VdbFileFormat::SegY),f.error);
    const auto& volume = f.result.model.volumes.at(0);
    require(volume.geometry.traceCount == 2 && volume.sampling.sampleCount == 3 && volume.traces.empty(),
            "SEG-Y metadata and external samples");
}

void allDeclaredModels() {
    Fixture f;
    int downloads = 0, uploads = 0;
    f.profile.datePattern = "yyyy-MM-dd";
    for (const auto& group : vdbDatasets()) {
        if (group.typeCode.empty() || group.formats[0] != VdbFileFormat::Json) continue;
        f.profile.typeCode = group.typeCode;
        VdbRecord expected;
        QByteArray document("{");
        for (const auto& standard : vdbStandardFields(group)) {
            if (!standard.projectRow && standard.constraint != "必填") continue;
            std::string token = "7";
            if (standard.valueType == "string" || standard.valueType == "String" || standard.valueType.empty())
                token = "\"合成-001\"";
            if (standard.valueType == "date") token = "\"2024-02-29\"";
            if (standard.code == "STRATA_LEVEL") token = "\"段\"";
            if (standard.code == "Measure_Thickness" || standard.code == "Vertical_Thickness") token = "0";
            if (!expected.properties.empty()) document += ',';
            document.append('"').append(standard.code.data(),static_cast<qsizetype>(standard.code.size()));
            document.append("\":").append(QByteArray::fromStdString(token));
            expected.properties.push_back({standard.projectRow,std::string(standard.code),token});
        }
        document += '}';
        f.set(document);
        require(f.decode(),std::string(group.key) + " " + f.error);
        ++downloads;
        const auto& properties = f.result.records.at(0).properties;
        require(properties.size() == expected.properties.size(),"projected field counts");
        for (std::size_t i=0;i<properties.size();++i) {
            require(properties[i].projectRow == expected.properties[i].projectRow &&
                    properties[i].wireCode == expected.properties[i].wireCode &&
                    properties[i].valueJson == expected.properties[i].valueJson,
                    std::string(group.key)+"."+properties[i].wireCode);
        }
        if (group.formats[2] == VdbFileFormat::Json) {
            const auto name = QString::fromUtf8(group.key.data(),static_cast<qsizetype>(group.key.size()));
            require(writeVdbJsonFile(f.profile,f.result.records,f.path(name),f.error),f.error);
            require(f.read(name) == document,"canonical output matches independently constructed source");
            ++uploads;
        }
    }
    require(downloads == 19 && uploads == 17,"active A01 groups including download-only JSON");
}

void checkBatch() {
    std::string line;
    while (std::getline(std::cin,line)) {
        const auto request=QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
        VdbCodecProfile profile;
        profile.typeCode=request.value("code").toString().toStdString();
        profile.layout=VdbJsonLayout::RecordArray;
        profile.layoutEvidence="A02 model acceptance";
        profile.datePattern="yyyy-MM-dd";
        const auto* group=vdbDatasetByCode(profile.typeCode);
        VdbDecodedFile result;
        std::string error;
        bool ok=false;
        if (group)
            ok=decodeVdbFile(profile,group->formats[0],request.value("file").toString().toStdString(),result,error);
        else error="VdbDatasetUnknown";
        const QJsonObject reply{{"ok",ok},{"error",QString::fromStdString(error)}};
        std::cout<<QJsonDocument(reply).toJson(QJsonDocument::Compact).toStdString()<<std::endl;
    }
}

// Read the actual Python simulator originals through the published SDK. Each
// resource has an independent project because the files declare different
// depth units and the one-bore scene is distinct from the two-bore example.
void simulatorOriginal(const QDir& directory,const QString& filename,const std::string& code,
                       VdbFileFormat format,bool singleBore=false){
    QTemporaryDir temporary;
    require(temporary.isValid(),"temporary project unavailable");
    const auto root=temporary.filePath("model").toStdString();
    const auto path=directory.filePath(filename);
    QFile file(path);require(file.open(QIODevice::ReadOnly),"simulator fixture missing");
    const auto input=file.readAll();file.close();
    const auto digest=QCryptographicHash::hash(input,QCryptographicHash::Sha256).toHex().toStdString();
    DataService db;std::string error;
    require(db.createProject(root,"Synthetic originals",error),error);
    long long wellId=0;
    std::vector<WellboreRef> owners;
    if(format!=VdbFileFormat::SegY){
        WellInfo well;well.wellName="SYN-01";
        require(db.declareIdentifiedWell(well,"SYN-UWI-01",wellId,error),error);
        if(format==VdbFileFormat::Las || !singleBore)owners.push_back({wellId,"main"});
        if(format==VdbFileFormat::Json){
            WellboreDeclaration side;side.wellbore={WellboreRef{wellId,"side"},"SIDE-1",true};
            require(db.registerWellbore(side,error),error);
            owners.push_back({wellId,"side"});
        }
    }
    VdbBinding binding;
    binding.id=code;binding.environment="simulator";binding.projectId="sim-project";
    binding.typeId=format==VdbFileFormat::Json?"sim-strata":format==VdbFileFormat::Las?"sim-logs":"sim-seismic";
    binding.downloadEnabled=binding.uploadEnabled=true;
    binding.downloadModel.typeCode=code;
    if(format==VdbFileFormat::Json){
        binding.downloadModel.layout=VdbJsonLayout::RecordArray;
        binding.downloadModel.layoutEvidence="simulator fixture version 1";
    }
    binding.uploadModel=binding.downloadModel;binding.software="paleo-vdb-fixture";binding.softwareVersion="1.0.0";
    binding.registrationReference="synthetic data catalogue";
    VdbProject project(db);require(project.bind(binding,error),error);
    VdbResourceInput resource;
    resource.bindingId=code;resource.resourceId="synthetic";resource.resourceName=filename.toStdString();
    resource.bo=format==VdbFileFormat::SegY?"SYN-3D":singleBore?"SYN-01-SIDE":"SYN-01";
    resource.bot=format==VdbFileFormat::SegY?"survey":singleBore?"wellbore":"well";
    resource.files.push_back({filename.toStdString(),"synthetic-file","synthetic-log",path.toStdString(),digest,format,owners});
    VdbPublication pub;require(project.receive(resource,pub,error),error);
    db.closeProject();require(db.openProject(root,error),error);
    if(format==VdbFileFormat::Json){
        for(const bool side:{false,true}){
            std::vector<WellboreObjectRef> tracks;
            require(db.listWellboreObjects({wellId,side?"side":"main"},WellboreObjectKind::IntervalTrack,0,10,tracks,error),error);
            if(singleBore && !side){require(tracks.empty(),"single-bore push contaminated main bore");continue;}
            require(tracks.size()==1,"expected one layer track per input bore");
            IntervalTrack info;require(db.readIntervalTrackInfo(tracks[0].id,info,error),error);
            std::vector<IntervalRecord> intervals;require(db.readIntervals(tracks[0].id,0,200,intervals,error),error);
            require(info.depthInfo.depthUnit=="m" && info.trackName==(side?"段":"组") && intervals.size()==1
                    && intervals[0].value.intervalName==(side?"SYN-B":"SYN-A")
                    && intervals[0].value.topDepth==(side?140.50:100.25) && intervals[0].value.bottomDepth==(side?155.00:108.75),
                    "persisted fixture track, unit or boundary changed");
        }
    }else if(format==VdbFileFormat::Las){
        std::vector<WellboreObjectRef> sets;
        require(db.listWellboreObjects(owners[0],WellboreObjectKind::LogSet,0,10,sets,error),error);
        require(sets.size()==1,"persisted LAS log set missing");
        LogSet raw,processed;
        require(db.readLogSet(sets.front().id,false,raw,error),error);
        require(db.readLogSet(sets.front().id,true,processed,error),error);
        require(raw.depthInfo.depthUnit=="FT" && raw.samplingAxis.depthValues==std::vector<double>{-1,0,1}
            && raw.logCurves.at(0).curveUnit=="API" && raw.logCurves.at(0).sampleValues==std::vector<double>{-999.25,-999,45.5}
            && std::isnan(processed.logCurves.at(0).sampleValues[0])
            && processed.logCurves.at(0).sampleValues[1]==-999 && processed.logCurves.at(0).sampleValues[2]==45.5,
            "LAS lost declared null, real negative value, depth or unit");
    }else{
        std::vector<DataEntry> entries;require(db.listData("volumes",0,entries,error),error);
        require(entries.size()==1,"persisted SEG-Y missing");
        SeismicVolume volume;require(db.readVolume(entries.front().id,volume,error),error);
        require(volume.traces.empty() && volume.geometry.traceCount==4 && volume.sampling.sampleCount==4,
                "SEG-Y metadata/geometry changed or samples materialized");
        for(int i=0;i<4;++i){
            SeismicTraceResult trace;
            require(db.readSeismicTrace(entries.front().id,i,{},trace,error),error);
            const float seq=float(i+1);
            require(trace.traceIndex==i && trace.traceNumber==i+1 && trace.inlineNumber==10+i/2 &&
                trace.crosslineNumber==20+i%2 && trace.x==500000+25*(i%2) && trace.y==3319000+25*(i/2) &&
                trace.sampleInterval==2 && trace.timeUnit=="ms" &&
                trace.amplitudes==std::vector<float>{-seq,0,seq+0.25f,seq+0.5f},
                "SEG-Y disk-backed trace number, position, time axis, or waveform changed");
        }
    }
    if(format==VdbFileFormat::Json)return;
    VdbSendOptions target;target.bindingId=binding.id;target.localResourceId="synthetic-result";target.name=resource.resourceName;
    target.bo=resource.bo;target.bot=resource.bot;
    VdbJob frozen;require(VdbJobs(db).confirm("confirm-original",pub.revisionId,target,frozen,error),error);
    require(frozen.files.size()==1 && frozen.files[0].sha256==digest && frozen.files[0].name==filename.toStdString(),
            "original file identity changed on confirmation");
    QFile staged(QDir(QString::fromStdString(root)).filePath(QString::fromStdString(frozen.files[0].storedPath)));
    require(staged.open(QIODevice::ReadOnly) && staged.readAll()==input,"original file bytes changed on confirmation");
}
}

int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    try {
        const auto args=app.arguments();
        if (args.size()==2 && args[1]=="--check-batch") {checkBatch();return 0;}
        if(args.size()==3 && args[1]=="--simulator-fixtures"){
            const QDir directory(args[2]);
            simulatorOriginal(directory,"SYN-01-strata.json","VDB_3",VdbFileFormat::Json);
            simulatorOriginal(directory,"SYN-01-SIDE-strata.json","VDB_3",VdbFileFormat::Json,true);
            simulatorOriginal(directory,"SYN-01-standard.las","VDB_5",VdbFileFormat::Las);
            simulatorOriginal(directory,"SYN-3D.sgy","VDB_2067",VdbFileFormat::SegY);
            std::cout<<"4 simulator resources reopened, LAS and SEG-Y originals and all 16 amplitudes verified\n";
            return 0;
        }
        layers(); dataSets(); binaries(); scientificSemantics(); allDeclaredModels(); return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n'; return 1;
    }
}
