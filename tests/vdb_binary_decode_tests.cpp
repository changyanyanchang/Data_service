// vdb_binary_decode_tests - strict LAS 2.0 and SEG-Y decoding through decodeVdbFile.
// These are the cases of the `binaries` section of feature/vdb-data-exchange's
// tests/vdb_codec_tests.cpp; that file also needs the branch's job store, so they stand alone here.
#include "paleo_data/vdb_codec.h"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QtEndian>

#include <iostream>
#include <stdexcept>
#include <string>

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
    bool decode(VdbFileFormat format = VdbFileFormat::Json) {
        return decodeVdbFile(profile,format,path("asset"),result,error);
    }
};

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
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    try { binaries(); return 0; }
    catch (const std::exception& e) { std::cerr << e.what() << "\n"; return 1; }
}
