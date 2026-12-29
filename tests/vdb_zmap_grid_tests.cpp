#include "paleo_data/vdb_codec.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace paleo::data;

namespace {

void require(bool cond, const char* msg) {
    if (!cond) throw std::runtime_error(msg);
}

std::string writeTemp(const QTemporaryDir& dir, const char* name, const char* content) {
    const QString path = dir.filePath(QString::fromLatin1(name));
    QFile f(path);
    require(f.open(QIODevice::WriteOnly), "open temp write");
    f.write(content);
    f.close();
    return path.toUtf8().toStdString();
}

void testZmapGridRoundTrip() {
    QTemporaryDir dir;
    require(dir.isValid(), "temp dir");
    const char* sample =
        "! Horizon T72 Depth Grid\n"
        "@Grid HEADER, GRID, 3\n"
        "15, -99999.0, , 7, 1\n"
        "2, 3, 570000.0, 585000.0, 2335000.0, 2350000.0\n"
        "0.0, 25.0, 25.0\n"
        "@\n"
        "2076.40 2078.15 -99999.0\n"
        "2080.00 2081.25 2082.50\n";
    const auto inPath = writeTemp(dir, "t72_depth.grid", sample);
    VdbZmapGrid grid;
    std::string err;
    require(parseVdbZmapGridFile("VDB_306", inPath, grid, err), err.c_str());
    require(grid.rowCount == 2 && grid.colCount == 3 && grid.values.size() == 6, "grid dims");
    require(std::abs(grid.values[0] - 2076.40) < 1e-6, "v0");
    require(std::isnan(grid.values[2]), "null mapped to NaN");
    require(grid.comments.size() == 1, "comment preserved");

    const auto outPath = dir.filePath(QStringLiteral("out_depth.grid")).toUtf8().toStdString();
    require(writeVdbZmapGridFile(grid, outPath, err), err.c_str());

    VdbZmapGrid roundTrip;
    require(parseVdbZmapGridFile("VDB_306", outPath, roundTrip, err), err.c_str());
    require(roundTrip.values.size() == 6 && std::isnan(roundTrip.values[2]), "roundtrip null");
    require(std::abs(roundTrip.values[5] - 2082.50) < 1e-6, "roundtrip v5");

    // decodeVdbFile accepts Format::ZmapGrid directly
    VdbCodecProfile prof;
    prof.typeCode = "VDB_306";
    VdbDecodedFile decoded;
    require(decodeVdbFile(prof, VdbFileFormat::ZmapGrid, outPath, decoded, err), err.c_str());
    require(decoded.model.kind == "vdb-zmap-grid", "zmap decoded kind");

    // Reject wrong value count
    const auto badPath = writeTemp(dir, "bad.grid",
        "@Grid HEADER, GRID, 2\n15, -99999.0, , 7, 1\n2, 2, 0, 10, 0, 10\n0, 10, 10\n@\n1.0 2.0\n");
    require(!parseVdbZmapGridFile("VDB_305", badPath, grid, err), "reject bad count");
}

void testV2JsonDatasets() {
    QTemporaryDir dir;
    require(dir.isValid(), "temp dir");
    std::string err;

    // VDB_316 depth 2D horizon (uses Xline, 6dp lon/lat, 2dp Z m)
    VdbCodecProfile p316;
    require(vdbStandardCodecProfile("VDB_316", p316), "VDB_316 profile");
    const auto f316 = writeTemp(dir, "h316.json",
        "[{\"Strata_Name\":\"T72\",\"Longitude\":118.654321,\"Latitude\":38.456789,\"Z\":2076.40,\"Line\":\"L001\",\"Trace\":\"1024\",\"Line_Name\":\"LINE_2D_01\",\"Xline\":1530,\"Inline\":2800,\"X\":575000.25,\"Y\":2340000.75}]");
    VdbDecodedFile d316;
    require(decodeVdbFile(p316, VdbFileFormat::Json, f316, d316, err), err.c_str());
    require(d316.model.seismicInterpretations.size() == 1, "316 interp");
    const auto& h = d316.model.seismicInterpretations.front();
    require(h.domain == SeismicVerticalDomain::Depth && h.verticalUnit == "m", "316 depth m");
    require(h.points.front().crosslineLabel == "1530" && std::abs(h.points.front().zDepth - 2076.40) < 1e-6, "316 xline & zDepth");

    // VDB_302 depth 3D fault (Index int >= 1)
    VdbCodecProfile p302;
    require(vdbStandardCodecProfile("VDB_302", p302), "VDB_302 profile");
    const auto f302 = writeTemp(dir, "f302.json",
        "[{\"Fault_Name\":\"F01\",\"Index\":1,\"Longitude\":118.654321,\"Latitude\":38.456789,\"Z\":2150.50,\"Inline\":\"2800\",\"Crossline\":\"1530\",\"Survey_Name\":\"Bohai_3D\"}]");
    VdbDecodedFile d302;
    require(decodeVdbFile(p302, VdbFileFormat::Json, f302, d302, err), err.c_str());
    const auto bad302 = writeTemp(dir, "f302_bad.json",
        "[{\"Fault_Name\":\"F01\",\"Index\":0,\"Longitude\":118.654321,\"Latitude\":38.456789,\"Z\":2150.50}]");
    require(!decodeVdbFile(p302, VdbFileFormat::Json, bad302, d302, err), "reject Index=0");

    // VDB_304 depth 2D fault
    VdbCodecProfile p304;
    require(vdbStandardCodecProfile("VDB_304", p304), "VDB_304 profile");
    const auto f304 = writeTemp(dir, "f304.json",
        "[{\"Longitude\":118.654321,\"Latitude\":38.456789,\"Z\":2150.50,\"Line\":\"L001\",\"Trace\":\"1024\",\"Fault_Name\":\"F01\",\"Index\":2,\"Line_Name\":\"LINE_2D_01\",\"Inline\":2800,\"Crossline\":1530}]");
    VdbDecodedFile d304;
    require(decodeVdbFile(p304, VdbFileFormat::Json, f304, d304, err), err.c_str());

    // VDB_2268 wavelet (Sample_Rate in {1,2,4}, Vec_Value JSON string len == Wavelet_Length, Welborel_No)
    VdbCodecProfile p2268;
    require(vdbStandardCodecProfile("VDB_2268", p2268), "VDB_2268 profile");
    const auto f2268 = writeTemp(dir, "wv2268.json",
        "[{\"Wavelet_Name\":\"Ricker30\",\"Wavelet_Type\":\"Ricker\",\"Phase_Type\":\"Zero\",\"Polarity\":\"SEG_Normal\",\"Sample_Rate\":2,\"Wavelet_Length\":3,\"Vec_Value\":\"[0.0,1.0,0.0]\",\"Welborel_No\":\"BZ10-1-1\"}]");
    VdbDecodedFile d2268;
    require(decodeVdbFile(p2268, VdbFileFormat::Json, f2268, d2268, err), err.c_str());

    const auto badSr = writeTemp(dir, "wv_badsr.json",
        "[{\"Wavelet_Name\":\"Bad\",\"Sample_Rate\":3,\"Wavelet_Length\":2,\"Vec_Value\":\"[0.0,1.0]\"}]");
    require(!decodeVdbFile(p2268, VdbFileFormat::Json, badSr, d2268, err), "reject Sample_Rate=3");

    const auto badLen = writeTemp(dir, "wv_badlen.json",
        "[{\"Wavelet_Name\":\"Bad\",\"Sample_Rate\":2,\"Wavelet_Length\":3,\"Vec_Value\":\"[0.0,1.0]\"}]");
    require(!decodeVdbFile(p2268, VdbFileFormat::Json, badLen, d2268, err), "reject length mismatch");

    // VDB_314 Z unit m without conflict warning
    VdbCodecProfile p314;
    require(vdbStandardCodecProfile("VDB_314", p314), "VDB_314 profile");
    const auto f314 = writeTemp(dir, "h314.json",
        "[{\"Strata_Name\":\"Red\",\"Longitude\":118.654321,\"Latitude\":38.456789,\"Z\":2076.40}]");
    VdbDecodedFile d314;
    require(decodeVdbFile(p314, VdbFileFormat::Json, f314, d314, err), err.c_str());
    require(d314.model.seismicInterpretations.front().verticalUnit == "m", "314 unit m");
    require(d314.model.issues.empty(), "314 no conflict issue");

    // VDB_305/306 return false for JSON profile
    VdbCodecProfile pz;
    require(!vdbStandardCodecProfile("VDB_305", pz), "305 not JSON");
    require(!vdbStandardCodecProfile("VDB_306", pz), "306 not JSON");
}

} // namespace

int main() {
    try {
        testZmapGridRoundTrip();
        testV2JsonDatasets();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
