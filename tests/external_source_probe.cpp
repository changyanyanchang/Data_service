// Exercise external files in fresh scratch projects using only the public SDK.
#include "paleo_data/service.h"
#include "paleo_data/vdb_project.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>
#include <cmath>
#include <cstring>
#include <iostream>
#include <set>
#include <stdexcept>

namespace {
using namespace paleo::data;
void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

float referenceAmplitude(quint32 word, int format) {
    if (format == 5) {
        float result;
        std::memcpy(&result, &word, sizeof(result));
        return result;
    }
    const int fraction = int(word & 0x00ffffff);
    const int exponent = 4 * (int((word >> 24) & 127) - 64) - 24;
    return float(std::ldexp(double(word & 0x80000000u ? -fraction : fraction), exponent));
}

QJsonObject seismic(DataService& service, const QString& root, const QString& path) {
    std::string error;
    ImportOptions options;
    options.copySources = false;
    ImportReport report;
    check(service.importFile(path.toStdString(), options, report, error), error);
    service.closeProject();
    check(service.openProjectReadOnly(root.toStdString(), error), error);
    std::vector<DataEntry> volumes;
    check(service.listData("volumes", 0, volumes, error), error);
    check(volumes.size() == 1, "Expected exactly one imported volume");
    SeismicVolume volume;
    check(service.readVolume(volumes[0].id, volume, error), error);
    check(QFileInfo(QString::fromStdString(volume.dataFile)).canonicalFilePath() == QFileInfo(path).canonicalFilePath(),
          "Volume is not linked to the supplied SEG-Y");
    SeismicFileInfo info;
    check(service.inspectSeismic(volumes[0].id, info, error), error);
    check((info.sampleFormat == 1 || info.sampleFormat == 5) && info.traceCount > 0 && info.sampleCount > 0,
          "Comparator expects fixed-length IBM32 or IEEE32 traces");
    QFile raw(path);
    check(raw.open(QIODevice::ReadOnly), "Cannot read the reference volume");
    const qint64 stride = 240LL + info.sampleCount * 4LL;
    check(raw.size() >= info.firstTraceOffset && (raw.size() - info.firstTraceOffset) % stride == 0 &&
          (raw.size() - info.firstTraceOffset) / stride == info.traceCount, "Volume length differs from the trace layout");
    long long compared = 0;
    long long nonzero = 0;
    const std::set<long long> selected{0LL, info.traceCount / 3, info.traceCount / 2, info.traceCount - 1};
    for (long long ordinal : selected) {
        SeismicTraceResult trace;
        check(service.readSeismicTrace(volumes[0].id, ordinal, {}, trace, error), error);
        check(trace.amplitudes.size() == size_t(info.sampleCount), "Unexpected sample count");
        check(raw.seek(info.firstTraceOffset + ordinal * stride + 240), "Cannot seek to trace samples");
        const auto bytes = raw.read(info.sampleCount * 4LL);
        check(bytes.size() == info.sampleCount * 4LL, "Truncated reference trace");
        for (int i = 0; i < info.sampleCount; ++i) {
            const auto* word = bytes.constData() + i * 4;
            const auto bits = info.byteOrder == "little-endian" ? qFromLittleEndian<quint32>(word) : qFromBigEndian<quint32>(word);
            const auto expected = referenceAmplitude(bits, info.sampleFormat);
            const auto actual = trace.amplitudes.at(size_t(i));
            if (!(expected == actual || (std::isnan(expected) && std::isnan(actual))))
                throw std::runtime_error(QString("Trace %1, sample %2, encoded 0x%3: expected %4, decoded %5")
                    .arg(ordinal).arg(i).arg(bits,8,16,QLatin1Char('0')).arg(expected,0,'g',10).arg(actual,0,'g',10).toStdString());
            ++compared;
            if (std::isfinite(expected) && expected != 0) ++nonzero;
        }
    }
    return {{"sampleFormat", info.sampleFormat}, {"traces", qint64(info.traceCount)}, {"samplesPerTrace", info.sampleCount},
            {"comparedAmplitudes", qint64(compared)}, {"nonzeroAmplitudes", qint64(nonzero)}, {"bytes", raw.size()}};
}

QJsonObject rejectedVdb(DataService& service, const QString& root, const QString& path, const QString& expected) {
    std::string error;
    VdbBinding b;
    b.id = "external-review"; b.projectId = "isolated-review"; b.environment = "offline";
    b.software = "external-source-review"; b.softwareVersion = "1"; b.typeId = "review-strata";
    b.registrationReference = "Offline stratigraphic receiving model"; b.downloadEnabled = true;
    b.downloadModel.typeCode = "VDB_3"; b.downloadModel.layout = VdbJsonLayout::RecordArray;
    b.downloadModel.layoutEvidence = "One JSON record array per member";
    VdbProject project(service);
    check(project.bind(b, error), error);
    QFile source(path);
    check(source.open(QIODevice::ReadOnly), "Cannot read source strata file");
    QCryptographicHash hash(QCryptographicHash::Sha256);
    check(hash.addData(&source), "Cannot hash source strata file");
    const auto digest = hash.result().toHex();
    VdbResourceInput res;
    res.bindingId=b.id; res.resourceId="external-review"; res.resourceName="External strata test"; res.bot="井筒";
    res.files.push_back({"strata.json", "offline-file", "offline-log", path.toStdString(), digest.toStdString(), VdbFileFormat::Json, {}});
    VdbPublication result;
    const bool accepted = project.receive(res,result,error);
    check(!accepted && error == expected.toStdString(), "Expected rejection: " + expected.toStdString() + "; got: " + error);
    const auto reason = QString::fromStdString(error);
    service.closeProject();
    check(service.openProjectReadOnly(root.toStdString(),error),error);
    std::vector<SourceEntry> sources;
    std::vector<WellSummary> wells;
    check(service.listSources(sources,error) && sources.empty(), "Rejected source published in the database");
    check(service.listWells(wells,error) && wells.empty(), "Rejected input created a well");
    check(result.objectId == 0 && result.revisionId == 0, "Rejected file produced a publication ID");
    return {{"diagnostic",reason},{"sha256",QString::fromLatin1(digest)},{"publishedWells",0},{"publishedSources",0}};
}
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    try {
        const auto args=app.arguments();
        const auto mode=args.value(1);
        check((mode=="segy" && args.size()==4) || (mode=="reject-strata" && args.size()==5),
              "usage: external_source_probe segy FILE NEW_PROJECT | reject-strata FILE NEW_PROJECT EXPECTED_DIAGNOSTIC");
        const auto path=QFileInfo(args.at(2)).canonicalFilePath();
        const auto root=QFileInfo(args.at(3)).absoluteFilePath();
        check(!path.isEmpty() && QFileInfo(path).isFile() && !QFileInfo::exists(root),"Expected a readable file and a new project directory");
        paleo::data::DataService service;
        std::string error;
        check(service.createProject(root.toStdString(),"External source acceptance",error),error);
        const auto result=mode=="segy" ? seismic(service,root,path) : rejectedVdb(service,root,path,args.at(4));
        std::cout<<QJsonDocument(result).toJson(QJsonDocument::Compact).constData()<<std::endl;
        return 0;
    } catch(const std::exception& ex) {
        std::cerr<<ex.what()<<std::endl;
        return 1;
    }
}
