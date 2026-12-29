#pragma once

#include "paleo_data/parser.h"
#include "paleo_data/vdb_field_catalog.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace paleo::data {

// UTF-8 JSON token (including quotes for strings), separate from the key.
// Two properties can legitimately have the same project row, e.g. densities.
struct VdbProperty {
    int projectRow = 0; // Zero only for an A02 supporting field not listed in A01.
    std::string wireCode;
    std::string valueJson;
};

struct VdbRecord {
    std::vector<VdbProperty> properties;
};

enum class VdbJsonLayout { Unspecified, SingleRecord, RecordArray, NamedRecordArray };

struct VdbCodecProfile {
    std::string typeCode;               // A01/A02 dataset code, distinct from runtime typeId.
    VdbJsonLayout layout = VdbJsonLayout::Unspecified;
    std::string arrayMember;            // Only for NamedRecordArray.
    std::string layoutEvidence;         // Reference to controlled layout definition.
    std::size_t maxRecords = 100000;
    std::uint64_t maxJsonBytes = 32ULL * 1024 * 1024;
    std::uint64_t maxLasBytes = 32ULL * 1024 * 1024; // The LAS parser materializes samples.
    // Explicit fields required by the confirmed model in this context, including
    // applicable conditional fields. These names may not define new wire fields.
    std::vector<std::string> requiredWireCodes;
    // LAS can omit WELL. Only an identity explicitly resolved by the caller
    // can replace the absent declaration; a conflicting declaration is rejected.
    std::string boundLasWellName;
    // Optional documented string representation for A02 date fields, using
    // Qt calendar date tokens (e.g. yyyy-MM-dd). No workbook serial is guessed.
    std::string datePattern;
    // Optional site registration for VDB_4, with measured E/N metre offsets
    // relative to the bound wellhead. Leave both empty if the origin is unknown.
    std::string offsetReference;
    std::string offsetReferenceEvidence;
};

struct VdbDecodedFile {
    ParsedFile model;
    std::vector<VdbRecord> records;
};

// Software-side download as specified by A01 H; scene-side I is a distinct contract.
// The caller has verified an immutable asset and the runtime registration. Disk
// filenames need not contain an extension. Outputs are cleared on error.
bool decodeVdbFile(const VdbCodecProfile& profile, VdbFileFormat declaredFormat,
                   const std::string& path, VdbDecodedFile& result, std::string& error,
                   const CancelCheck& cancelled = {});
// Only A01 J JSON data; binary uploads use the immutable original. Serialize the
// supplied revision, validate values again, and never overwrite an existing file.
bool writeVdbJsonFile(const VdbCodecProfile& profile, std::span<const VdbRecord> records,
                      const std::string& path, std::string& error,
                      const CancelCheck& cancelled = {});
// Stage a local edit with the download-side definition, even if upload is not
// enabled for this dataset. The result is not authorized for upload.
bool writeVdbLocalRevisionFile(const VdbCodecProfile& profile, std::span<const VdbRecord> records,
                               const std::string& path, std::string& error,
                               const CancelCheck& cancelled = {});

struct VdbZmapGrid {
    std::string typeCode;                 // VDB_305 (time, ms) or VDB_306 (depth, m)
    std::vector<std::string> comments;    // Leading "!" comment lines without newline
    std::string fileType = "GRID";        // Token 2 of @Grid HEADER line
    int nodesPerLine = 5;
    int fieldWidth = 15;
    double nullValue = -99999.0;
    std::string nullText;                 // Optional 2nd null token (e.g. ZONZ/MISSING/99999)
    int decimalPlaces = 7;                // 0 allowed on input; 7 recommended on output
    int startColumn = 1;
    int rowCount = 0;
    int colCount = 0;
    double xMin = 0.0, xMax = 0.0, yMin = 0.0, yMax = 0.0;
    double rotationAngle = 0.0, dx = 0.0, dy = 0.0;
    std::vector<double> values;           // rowCount * colCount; NaN represents nullValue/nullText
};

// Parse / validate / write a ZMAP+ grid file (VDB_305 time / VDB_306 depth).
// Outputs are cleared on error.
bool parseVdbZmapGridFile(std::string_view typeCode, const std::string& path,
                          VdbZmapGrid& grid, std::string& error,
                          const CancelCheck& cancelled = {});
bool writeVdbZmapGridFile(const VdbZmapGrid& grid, const std::string& path,
                          std::string& error, const CancelCheck& cancelled = {});

// Standard software-side JSON profile of one catalogue dataset: a bare array of records, ISO
// calendar dates and exactly the catalogue's required fields, with the default budgets. False
// when the catalogue has no such dataset or its download side is not a model-defined JSON file
// (for example the LAS dataset VDB_5); profile is then left unchanged. A true result only
// satisfies the download-side check: writeVdbJsonFile also needs the upload side to be JSON.
bool vdbStandardCodecProfile(std::string_view typeCode, VdbCodecProfile& profile);

} // namespace paleo::data
