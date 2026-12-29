#include "paleo_data/vdb_codec.h"

#include <QFile>
#include <QLocale>
#include <QString>
#include <QTemporaryDir>
#include <algorithm>
#include <cstddef>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace paleo::data;
namespace {
void demand(bool value,const std::string& message) { if (!value) throw std::runtime_error(message); }

std::string number(double value) {
    return QString::number(value,'g',QLocale::FloatingPointShortest).toStdString();
}

// QFile, not std::ifstream: the narrow-path open fails below a non-ASCII user profile on Windows.
std::string fileText(const QString& path) {
    QFile file(path);
    demand(file.open(QIODevice::ReadOnly),"Standard JSON file unreadable");
    return file.readAll().toStdString();
}

const VdbStandardField& standard(const char* dataset,const char* code) {
    const auto* field = vdbStandardFieldByCode(*vdbDatasetByCode(dataset),code);
    demand(field != nullptr,std::string("Catalogue lacks ") + code);
    return *field;
}

VdbProperty property(const char* dataset,const char* code,const std::string& token) {
    return VdbProperty{standard(dataset,code).projectRow,code,token};
}

// Wellbore_Name is required by the catalogue (A01 row 37), so no trajectory row omits it.
VdbRecord survey(const char* well,double md,double incl,double azim) {
    return VdbRecord{{property("VDB_4","Well_Name","\"" + std::string(well) + "\""),
                      property("VDB_4","Wellbore_Name","\"MAIN\""),property("VDB_4","MD",number(md)),
                      property("VDB_4","INCL",number(incl)),property("VDB_4","AZIM",number(azim))}};
}

VdbRecord timeDepth(double md,double twt,double tvdss) {
    return VdbRecord{{property("VDB_16","Well_Name","\"A-1\""),property("VDB_16","MD",number(md)),
                      property("VDB_16","TWT",number(twt)),property("VDB_16","TVDSS",number(tvdss))}};
}

// A well header with one date: Well_Name is completed to Wellbore_Name, Longitude and Latitude are required.
std::vector<VdbRecord> header(const char* spudDate) {
    return {VdbRecord{{property("VDB_1","Well_Name","\"A-1\""),property("VDB_1","Longitude","121.25"),
                       property("VDB_1","Latitude","34"),
                       property("VDB_1","Spud_Date",std::string("\"") + spudDate + "\"")}}};
}

// Describes the first difference between two record lists, or returns an empty string.
std::string recordDifference(const std::vector<VdbRecord>& left,const std::vector<VdbRecord>& right) {
    if (left.size() != right.size())
        return "record count " + std::to_string(left.size()) + " vs " + std::to_string(right.size());
    for (std::size_t i = 0; i < left.size(); ++i) {
        if (left[i].properties.size() != right[i].properties.size())
            return "property count in record " + std::to_string(i) + ": " + std::to_string(left[i].properties.size()) +
                   " vs " + std::to_string(right[i].properties.size());
        for (std::size_t p = 0; p < left[i].properties.size(); ++p) {
            const auto& a = left[i].properties[p];
            const auto& b = right[i].properties[p];
            if (a.projectRow != b.projectRow || a.wireCode != b.wireCode || a.valueJson != b.valueJson)
                return "record " + std::to_string(i) + " property " + std::to_string(p) + ": row " +
                       std::to_string(a.projectRow) + " " + a.wireCode + "=" + a.valueJson + " vs row " +
                       std::to_string(b.projectRow) + " " + b.wireCode + "=" + b.valueJson;
        }
    }
    return {};
}

// Every member a standard profile sets or must clear, as one comparable string.
std::string profileKey(const VdbCodecProfile& p) {
    return p.typeCode + "|" + std::to_string(int(p.layout)) + "|" + p.arrayMember + "|" + p.layoutEvidence + "|" +
           p.datePattern + "|" + std::to_string(p.maxRecords) + "|" + std::to_string(p.maxJsonBytes) + "|" +
           std::to_string(p.maxLasBytes) + "|" + std::to_string(p.requiredWireCodes.size()) + "|" +
           p.boundLasWellName + "|" + p.offsetReference + "|" + p.offsetReferenceEvidence;
}

// Writes the records with the dataset's standard profile and reads them back unchanged.
void roundTrips(const char* typeCode,const std::vector<VdbRecord>& records,const char* expectedBytes) {
    VdbCodecProfile profile;
    demand(vdbStandardCodecProfile(typeCode,profile),std::string("No standard profile for ") + typeCode);
    QTemporaryDir dir;
    demand(dir.isValid(),"Temporary directory unavailable");
    const std::string path = dir.filePath(QStringLiteral("records.json")).toStdString();
    std::string error;
    // Each call gets its own statement: MSVC builds the message argument before it runs the call
    // to its left, so one expression would print the error text from before the call.
    const bool saved = writeVdbJsonFile(profile,records,path,error);
    demand(saved,std::string(typeCode) + ": standard profile write failed: " + error);
    const QString file = QString::fromStdString(path);
    if (expectedBytes) demand(fileText(file) == expectedBytes,std::string(typeCode) + ": unexpected JSON: " + fileText(file));
    VdbDecodedFile decoded;
    const bool loaded = decodeVdbFile(profile,VdbFileFormat::Json,path,decoded,error);
    demand(loaded,std::string(typeCode) + ": standard profile read failed: " + error);
    const auto difference = recordDifference(records,decoded.records);
    demand(difference.empty(),std::string(typeCode) + ": round trip changed the records: " + difference);
}

void standardProfiles() {
    VdbCodecProfile profile;
    // Nothing of the old profile may survive into the standard one.
    profile.typeCode = "stale";
    profile.layout = VdbJsonLayout::NamedRecordArray;
    profile.arrayMember = "stale";
    profile.layoutEvidence = "stale";
    profile.datePattern = "yyyy/MM/dd";
    profile.maxRecords = 7;
    profile.maxJsonBytes = 7;
    profile.maxLasBytes = 7;
    profile.requiredWireCodes = {"stale"};
    profile.boundLasWellName = "stale";
    profile.offsetReference = "stale";
    profile.offsetReferenceEvidence = "stale";
    for (const char* code : {"VDB_1","VDB_3","VDB_4","VDB_16"}) {
        demand(vdbStandardCodecProfile(code,profile),std::string("No standard JSON profile for ") + code);
        demand(profile.typeCode == code,std::string("Wrong dataset code for ") + code);
        demand(profile.layout == VdbJsonLayout::RecordArray,std::string("Not a bare record array: ") + code);
        demand(!profile.layoutEvidence.empty() && profile.datePattern == "yyyy-MM-dd",
               std::string("No layout evidence or no ISO calendar dates: ") + code);
        demand(profile.requiredWireCodes.empty() && profile.arrayMember.empty(),
               std::string("A standard profile adds no required field and names no member: ") + code);
        demand(profile.boundLasWellName.empty() && profile.offsetReference.empty() && profile.offsetReferenceEvidence.empty(),
               std::string("A standard profile binds no well name and no site origin: ") + code);
        const VdbCodecProfile defaults;
        demand(profile.maxRecords == defaults.maxRecords && profile.maxJsonBytes == defaults.maxJsonBytes &&
               profile.maxLasBytes == defaults.maxLasBytes,std::string("Budgets are not the defaults: ") + code);
    }
    const auto before = profileKey(profile);
    demand(!vdbStandardCodecProfile("VDB_5",profile),"A LAS dataset must not get a JSON profile");
    demand(!vdbStandardCodecProfile("VDB_9999",profile),"An unknown dataset code must not get a profile");
    demand(profileKey(profile) == before,"A false result changed the profile");
}

void trajectoriesAndTimeDepth() {
    const auto expected = R"([{"Well_Name":"A-1","Wellbore_Name":"MAIN","MD":100.5,"INCL":1.25,"AZIM":90},)"
                          R"({"Well_Name":"A-1","Wellbore_Name":"MAIN","MD":200,"INCL":2.5,"AZIM":91.5}])";
    roundTrips("VDB_4",{survey("A-1",100.5,1.25,90),survey("A-1",200,2.5,91.5)},expected);
    roundTrips("VDB_16",{timeDepth(1000.5,650.25,985.5),timeDepth(1500,980.5,1480)},nullptr);
}

void requiredFields() {
    VdbCodecProfile profile;
    demand(vdbStandardCodecProfile("VDB_4",profile),"No standard trajectory profile");
    QTemporaryDir dir;
    demand(dir.isValid(),"Temporary directory unavailable");
    const std::string path = dir.filePath(QStringLiteral("incomplete.json")).toStdString();
    std::string error;
    std::vector<VdbRecord> incomplete{survey("A-1",100.5,1.25,90)};
    std::erase_if(incomplete.front().properties,[](const VdbProperty& p) { return p.wireCode == "AZIM"; });
    const bool incompleteSaved = writeVdbJsonFile(profile,incomplete,path,error);
    demand(!incompleteSaved,"A trajectory row without AZIM was written");
    demand(error.find("VdbMissingField: AZIM") != std::string::npos,"AZIM was not reported missing: " + error);
    const std::vector<VdbRecord> precise{survey("A-1",100.123,1.25,90)}; // MD allows two decimals
    const bool preciseSaved = writeVdbJsonFile(profile,precise,path,error);
    demand(!preciseSaved,"MD with three decimals was written");
    demand(error.find("VdbFieldPrecision: MD") != std::string::npos,"MD precision was not reported: " + error);
}

void datesFollowTheStandardPattern() {
    VdbCodecProfile profile;
    demand(vdbStandardCodecProfile("VDB_1",profile),"No standard well header profile");
    QTemporaryDir dir;
    demand(dir.isValid(),"Temporary directory unavailable");
    std::string error;
    const std::string iso = dir.filePath(QStringLiteral("iso.json")).toStdString();
    const bool isoSaved = writeVdbJsonFile(profile,header("2026-01-05"),iso,error);
    demand(isoSaved,"An ISO calendar date was rejected: " + error);
    const QString file = QString::fromStdString(iso);
    demand(fileText(file).find("\"Spud_Date\":\"2026-01-05\"") != std::string::npos,
           "The date was not written as supplied: " + fileText(file));
    VdbDecodedFile decoded; // download is the direction the application reads most
    const bool loaded = decodeVdbFile(profile,VdbFileFormat::Json,iso,decoded,error);
    demand(loaded,"A file with an ISO calendar date was not read back: " + error);
    const auto dates = std::count_if(decoded.records.begin(),decoded.records.end(),[](const VdbRecord& record) {
        return std::any_of(record.properties.begin(),record.properties.end(),[](const VdbProperty& p) {
            return p.wireCode == "Spud_Date" && p.valueJson == "\"2026-01-05\"";
        });
    });
    demand(decoded.records.size() == 1 && dates == 1,"The date did not survive the read back");
    const std::string slashed = dir.filePath(QStringLiteral("slashed.json")).toStdString();
    const bool slashedSaved = writeVdbJsonFile(profile,header("2026/01/05"),slashed,error);
    demand(!slashedSaved,"A date outside yyyy-MM-dd was written");
    demand(error.find("VdbFieldType: Spud_Date") != std::string::npos,
           "A slashed date was rejected for another reason: " + error);
}

void numericStringsAndNullSentinelsFollowV28Contract() {
    VdbCodecProfile profile;
    demand(vdbStandardCodecProfile("VDB_1",profile),"No standard well header profile");
    QTemporaryDir dir;
    demand(dir.isValid(),"Temporary directory unavailable");
    const QString validPath = dir.filePath(QStringLiteral("v28_numeric_strings.json"));
    {
        QFile f(validPath);
        demand(f.open(QIODevice::WriteOnly | QIODevice::Truncate),"Cannot write V2.8 fixture");
        f.write(R"([{"Well_Name":"W-V28","Longitude":"117.015","Latitude":"30.014","X":"303512.5","Y":"4123456.25","KB":"-999.25","Drilled_MD":-9999}])");
    }
    VdbDecodedFile decoded;
    std::string error;
    const bool v28Loaded = decodeVdbFile(profile,VdbFileFormat::Json,validPath.toStdString(),decoded,error);
    demand(v28Loaded,"V2.8 numeric strings were rejected: " + error);
    demand(decoded.model.wells.size() == 1,"Expected one projected well");
    const auto& info = decoded.model.wells.front().wellInfo;
    demand(info.headerDetails.has_value(),"Expected projected header details");
    demand(info.headerDetails->projectedX == 303512.5 && info.headerDetails->projectedY == 4123456.25,
           "Numeric strings were not projected to coordinates");
    demand(std::isnan(info.headerDetails->kellyBushingElevation),"KB -999.25 sentinel was not filtered");
    demand(std::isnan(info.totalDrilledDepth),"Drilled_MD -9999 sentinel was not filtered");

    const QString badPath = dir.filePath(QStringLiteral("v28_bad_numeric_string.json"));
    {
        QFile f(badPath);
        demand(f.open(QIODevice::WriteOnly | QIODevice::Truncate),"Cannot write invalid numeric fixture");
        f.write(R"([{"Well_Name":"W-BAD","Longitude":117.015,"Latitude":30.014,"X":"not-a-number"}])");
    }
    VdbDecodedFile badDecoded;
    const bool badLoaded = decodeVdbFile(profile,VdbFileFormat::Json,badPath.toStdString(),badDecoded,error);
    demand(!badLoaded,"Non-numeric string was unexpectedly accepted");
    demand(error.find("VdbFieldType: X") != std::string::npos,"Unexpected error: " + error);
}
}
int main() {
    try {
        standardProfiles(); trajectoriesAndTimeDepth(); requiredFields(); datesFollowTheStandardPattern();
        numericStringsAndNullSentinelsFollowV28Contract(); return 0;
    }
    catch (const std::exception& e) { std::cerr << e.what() << "\n"; return 1; }
}
