#include "paleo_data/vdb_codec.h"
#include "parsers/vdb_binary_readers.h"
#include "parsers/vdb_projection.h"

#include <QFile>
#include <QDate>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryFile>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <optional>
#include <ranges>
#include <set>
#include <stdexcept>

namespace paleo::data {
namespace {
using Format = VdbFileFormat;

[[noreturn]] void reject(const std::string& message) { throw std::runtime_error(message); }

void checkCancel(const CancelCheck& cancelled) {
    if (cancelled && cancelled()) reject("VdbCancelled");
}

const VdbDatasetDefinition& requireGroup(const VdbCodecProfile& profile, VdbDirection direction, Format format) {
    const auto* group = vdbDatasetByCode(profile.typeCode);
    if (!group) reject("VdbDatasetUnknown: " + profile.typeCode);
    const auto decision = vdbDatasetDirection(*group, direction);
    if (decision.status != VdbMappingStatus::ModelDefined || decision.declaredFormat != format)
        reject("VdbFileFormatMismatch: " + profile.typeCode);
    return *group;
}

std::string text(const QString& value) { return value.toUtf8().toStdString(); }

bool space(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t'; }

bool jsonNumber(std::string_view token) {
    std::size_t i=0;
    const auto take=[&](char c){if(i==token.size() || token[i]!=c)return false;++i;return true;};
    const auto digits=[&]{
        const auto first=i;
        while(i<token.size() && token[i]>='0' && token[i]<='9')++i;
        return first!=i;
    };
    take('-');
    if(!take('0') && !digits())return false;
    if(take('.') && !digits())return false;
    if(take('e') || take('E')) {
        if(!take('+'))take('-');
        if(!digits())return false;
    }
    return i==token.size();
}

QJsonValue scalar(std::string_view token) {
    // Wrapping one JSON value works across the Qt6 versions supported by the SDK.
    QByteArray array("[");
    array.append(token.data(), static_cast<qsizetype>(token.size())).append(']');
    QJsonParseError err;
    const auto document = QJsonDocument::fromJson(array, &err);
    if (err.error != QJsonParseError::NoError || !document.isArray() || document.array().size() != 1)
        reject("VdbInvalidJsonValue");
    const auto value = document.array().at(0);
    if (value.isArray() || value.isObject()) reject("VdbExpectedScalar");
    if (value.isDouble() && !jsonNumber(token)) reject("VdbInvalidJsonValue");
    if (value.isString() && !value.toString().isValidUtf16()) reject("VdbInvalidUnicode");
    return value;
}

// Only the admitted record envelope is parsed here; Qt validates individual
// scalar tokens. Retaining original number tokens avoids binary64 round-trips
// and lets duplicate keys be diagnosed before a map can overwrite them.
class Cursor {
public:
    explicit Cursor(std::string_view input) : input_(input) {}
    bool consume(char c) {
        skipSpace();
        if (pos_ == input_.size() || input_[pos_] != c) return false;
        ++pos_;
        return true;
    }
    void expect(char c) {
        if (!consume(c)) reject("VdbJsonStructure: byte " + std::to_string(pos_));
    }
    bool done() { skipSpace(); return pos_ == input_.size(); }
    std::string_view token() {
        skipSpace();
        const auto start = pos_;
        if (pos_ < input_.size() && input_[pos_] == '"') {
            ++pos_;
            while (pos_ < input_.size()) {
                char c = input_[pos_++];
                if (c == '"') return input_.substr(start, pos_ - start);
                if (c == '\\' && pos_ < input_.size()) ++pos_;
            }
            reject("VdbUnterminatedString");
        }
        while (pos_ < input_.size() && !space(input_[pos_]) &&
               input_[pos_] != ',' && input_[pos_] != '}' && input_[pos_] != ']') ++pos_;
        if (start == pos_) reject("VdbMissingValue");
        return input_.substr(start, pos_ - start);
    }
    std::string key() {
        const auto value = scalar(token());
        if (!value.isString()) reject("VdbFieldNameExpected");
        return text(value.toString());
    }
private:
    void skipSpace() { while (pos_ < input_.size() && space(input_[pos_])) ++pos_; }
    std::string_view input_;
    std::size_t pos_ = 0;
};

struct Decimal {
    std::string digits; // normalized signed significand; zero canonicalizes to "0".
    std::int64_t exponent = 0;
    bool operator==(const Decimal&) const = default;
};

Decimal decimal(std::string_view token) {
    Decimal value;
    const auto exponentAt = token.find_first_of("Ee");
    auto mantissa = token.substr(0, exponentAt);
    if (exponentAt != token.npos) {
        auto exponent = token.substr(exponentAt + 1);
        if (exponent.starts_with('+')) exponent.remove_prefix(1);
        const auto end = exponent.data() + exponent.size();
        const auto parsed = std::from_chars(exponent.data(), end, value.exponent);
        if (parsed.ec != std::errc{} || parsed.ptr != end || value.exponent < -100000 || value.exponent > 100000)
            reject("VdbNumberRange");
    }
    const bool negative = mantissa.starts_with('-');
    if (negative) mantissa.remove_prefix(1);
    const auto point = mantissa.find('.');
    if (point != mantissa.npos) value.exponent -= static_cast<std::int64_t>(mantissa.size() - point - 1);
    for (char c : mantissa) if (c != '.') value.digits.push_back(c);
    const auto first = value.digits.find_first_not_of('0');
    if (first == std::string::npos) return {"0", 0};
    value.digits.erase(0, first);
    while (value.digits.back() == '0') { value.digits.pop_back(); ++value.exponent; }
    if (negative) value.digits.insert(value.digits.begin(), '-');
    return value;
}

std::set<std::string_view> requiredCodes(const VdbCodecProfile& profile, const VdbDatasetDefinition& group) {
    if (profile.layoutEvidence.empty() || profile.layout == VdbJsonLayout::Unspecified)
        reject("VdbJsonLayoutUnconfirmed");
    if (profile.layout != VdbJsonLayout::SingleRecord && profile.layout != VdbJsonLayout::RecordArray &&
        profile.layout != VdbJsonLayout::NamedRecordArray) reject("VdbJsonLayoutInvalid");
    if ((profile.layout == VdbJsonLayout::NamedRecordArray) != !profile.arrayMember.empty())
        reject("VdbJsonMemberMismatch");
    if (!profile.maxRecords || !profile.maxJsonBytes || profile.maxJsonBytes >= std::numeric_limits<int>::max())
        reject("VdbInvalidCodecBudget");
    std::set<std::string_view> required;
    for (const auto& field : vdbStandardFields(group)) {
        if (vdbWireFieldRule(field).required())
            required.insert(field.code);
    }
    for (const auto& code : profile.requiredWireCodes) {
        const auto* field = vdbStandardFieldByCode(group, code);
        if (!field) reject("VdbUnrecognizedRequiredField: " + code);
        required.insert(field->code);
    }
    return required;
}

// 实测 VDB V2.8 服务端可能以十进制字符串回传数值字段（如 "303512.5"）：
// 仅接受严格符合 JSON 数字语法且为有限双精度的字符串。
std::optional<std::string> extractNumericToken(std::string_view token, const QJsonValue& value) {
    if (value.isDouble()) return std::string(token);
    if (!value.isString()) return std::nullopt;
    const auto trimmed = text(value.toString().trimmed());
    if (trimmed.empty() || !jsonNumber(trimmed)) return std::nullopt;
    bool ok = false;
    const double parsed = QString::fromStdString(trimmed).toDouble(&ok);
    if (!ok || !std::isfinite(parsed)) return std::nullopt;
    return trimmed;
}

void checkValue(const VdbDatasetDefinition& group, const VdbStandardField& field, std::string_view token, const QJsonValue& value,
                const VdbCodecProfile& profile) {
    if (value.isNull()) return; // Presence/non-null is checked separately for each required field.
    const auto rule = vdbWireFieldRule(field);
    const auto type = rule.valueType;
    if (type.empty()) reject("VdbFieldTypeUnconfirmed: " + std::string(field.code));
    const auto numToken = extractNumericToken(token, value);
    if (field.code == "STRATA_LEVEL" && group.typeCode == "VDB_3" && value.isString()) {
        const auto label = text(value.toString());
        if (label != "界" && label != "系" && label != "统" && label != "组" && label != "段" && label != "亚段")
            reject("VdbFieldEnum: STRATA_LEVEL");
    }
    if (field.code == "Index" && (group.typeCode == "VDB_301" || group.typeCode == "VDB_302" ||
                                 group.typeCode == "VDB_303" || group.typeCode == "VDB_304" ||
                                 group.typeCode == "VDB_308") && numToken) {
        const auto index = decimal(*numToken);
        if (index.digits.front() == '-' || index.digits == "0" || index.exponent < 0)
            reject("VdbFieldRange: Index");
    }
    if (group.typeCode == "VDB_2268") {
        if (const auto* pf = vdbFieldByProjectRow(field.projectRow); pf && pf->maxLength > 0 && value.isString()) {
            if (value.toString().size() > pf->maxLength)
                reject("VdbFieldLength: " + std::string(field.code));
        }
        if (field.code == "Sample_Rate" && value.isDouble() && token.find_first_of(".eE") == token.npos) {
            const double sr = value.toDouble();
            if (sr != 1.0 && sr != 2.0 && sr != 4.0) reject("VdbFieldEnum: Sample_Rate");
        }
        if (field.code == "Vec_Value" && value.isString()) {
            QJsonParseError err;
            const auto doc = QJsonDocument::fromJson(value.toString().toUtf8(), &err);
            if (err.error != QJsonParseError::NoError || !doc.isArray() || doc.array().isEmpty())
                reject("VdbFieldFormat: Vec_Value");
            for (const auto& elem : doc.array()) {
                if (!elem.isDouble()) reject("VdbFieldFormat: Vec_Value");
            }
        }
    }
    if (type == "date") {
        if (profile.datePattern.empty()) reject("VdbDateFormatUnconfirmed: " + std::string(field.code));
        const auto pattern = QString::fromUtf8(profile.datePattern);
        const auto dateText = value.toString();
        const auto date = QDate::fromString(dateText,pattern);
        if (value.isString() && date.isValid() && date.toString(pattern) == dateText) return;
    } else if (type == "string" || type == "String") {
        if (value.isString()) return;
    } else if (type == "int" && numToken) {
        if (numToken->find_first_of(".eE") == std::string::npos) return;
    } else if ((type == "double" || type == "decimal") && numToken) {
        const auto exact = decimal(*numToken);
        if (rule.decimals >= 0 && exact.exponent < -rule.decimals)
            reject("VdbFieldPrecision: " + std::string(field.code));
        return;
    }
    reject("VdbFieldType: " + std::string(field.code));
}

bool present(const QJsonValue& value) {
    return !value.isNull() && (!value.isString() || !value.toString().trimmed().isEmpty());
}

VdbProperty* propertyOf(VdbRecord& record, std::string_view code) {
    const auto it = std::ranges::find(record.properties, code, &VdbProperty::wireCode);
    return it == record.properties.end() ? nullptr : &*it;
}

void setConverted(VdbRecord& record, const VdbDatasetDefinition& group, std::string_view code, std::string token) {
    if (auto* p = propertyOf(record, code)) p->valueJson = std::move(token);
    else record.properties.push_back({vdbStandardFieldByCode(group, code)->projectRow, std::string(code), std::move(token)});
}

std::string numericToken(const VdbProperty* p) {
    if (!p) return {};
    Cursor cursor(p->valueJson);
    const auto raw = cursor.token();
    const auto value = scalar(raw);
    if (!cursor.done())
        reject("VdbFieldType: " + p->wireCode);
    if (value.isNull()) return {};
    const auto numToken = extractNumericToken(raw, value);
    if (!numToken) reject("VdbFieldType: " + p->wireCode);
    return *numToken;
}

// MD/TVD and their thicknesses are fixed-point A02 quantities. Sum decimal
// digits directly so even a small interval at a large absolute value remains exact.
std::string subtractDecimal(Decimal left, Decimal right) {
    const auto scale = std::min({left.exponent, right.exponent, std::int64_t(0)});
    auto unpack = [scale](Decimal v) {
        const bool negative = v.digits.front() == '-';
        if (negative) v.digits.erase(0, 1);
        if (v.digits != "0") v.digits.append(static_cast<std::size_t>(v.exponent-scale), '0');
        return std::pair{negative, std::move(v.digits)};
    };
    auto [negative, a] = unpack(std::move(left));
    auto [negativeRight, b] = unpack(std::move(right));
    const bool subtract = negative == negativeRight;
    if (subtract && (a.size() < b.size() || (a.size() == b.size() && a < b))) {
        a.swap(b);
        negative = !negative;
    }
    std::string result;
    int carry = 0;
    for (std::size_t i = 0; i < std::max(a.size(), b.size()); ++i) {
        const int da = i < a.size() ? a[a.size()-1-i] - '0' : 0;
        const int db = i < b.size() ? b[b.size()-1-i] - '0' : 0;
        const int sum = da + (subtract ? -db : db) + carry;
        result.push_back(static_cast<char>('0' + (sum+10)%10));
        carry = sum < 0 ? -1 : sum/10;
    }
    if (carry > 0) result.push_back('1');
    while (result.size() > 1 && result.back() == '0') result.pop_back();
    if (result == "0") return result;
    const auto places = static_cast<std::size_t>(-scale);
    if (places) {
        result.resize(std::max(result.size(), places+1), '0');
        result.insert(places, 1, '.');
    }
    if (negative) result.push_back('-');
    std::reverse(result.begin(), result.end());
    return result;
}

void completeFields(VdbRecord& record, const VdbDatasetDefinition& group) {
    if (group.typeCode == "VDB_1") {
        auto name = [&](std::string_view key) -> std::string {
            auto* field = propertyOf(record, key);
            if (!field) return {};
            Cursor cursor(field->valueJson);
            const auto token = cursor.token();
            const auto value = scalar(token);
            if (!cursor.done() || (!value.isNull() && !value.isString())) reject("VdbFieldType: " + std::string(key));
            return present(value) ? std::string(token) : std::string();
        };
        const auto well = name("Well_Name"), bore = name("Wellbore_Name");
        if (well.empty() && bore.empty()) reject("VdbMissingField: Well_Name / Wellbore_Name");
        if (well.empty()) setConverted(record, group, "Well_Name", bore);
        if (bore.empty()) setConverted(record, group, "Wellbore_Name", well);
    }
    if (group.typeCode == "VDB_3") {
        auto derive = [&](std::string_view topKey, std::string_view bottomKey, std::string_view outputKey) {
            const auto top = numericToken(propertyOf(record, topKey));
            const auto bottom = numericToken(propertyOf(record, bottomKey));
            if (top.empty() || bottom.empty()) return;
            const auto difference = subtractDecimal(decimal(bottom), decimal(top));
            const auto supplied = numericToken(propertyOf(record, outputKey));
            if (supplied.empty()) setConverted(record, group, outputKey, difference);
            else if (decimal(supplied) != decimal(difference))
                reject("VdbThicknessConflict: " + std::string(outputKey));
        };
        derive("MD", "Bottom_MD", "Measure_Thickness");
        derive("TOP_TVD", "Bottom_TVD", "Vertical_Thickness");
    }
}

VdbRecord readRecord(Cursor& cursor, const VdbDatasetDefinition& group, const VdbCodecProfile& profile,
                     const std::set<std::string_view>& required) {
    VdbRecord record;
    std::set<std::string> seen;
    auto missing = required;
    cursor.expect('{');
    if (!cursor.consume('}')) {
        do {
            const auto name = cursor.key();
            if (!seen.insert(name).second) reject("VdbDuplicateField: " + name);
            cursor.expect(':');
            auto token = cursor.token();
            const auto value = scalar(token);
            const bool topAlias = group.typeCode == "VDB_3" && name == "Top_MD";
            const auto* standard = vdbStandardFieldByCode(group, topAlias ? "MD" : name);
            if (!standard) reject("VdbUnknownField: " + name);
            checkValue(group, *standard, token, value, profile);
            if (present(value)) missing.erase(standard->code);
            if (standard->projectRow == 27) {
                auto prior = std::find_if(record.properties.begin(), record.properties.end(),
                                          [](const VdbProperty& p) { return p.projectRow == 27; });
                if (prior != record.properties.end()) {
                    if (!value.isDouble() || prior->valueJson == "null" ||
                        decimal(prior->valueJson) != decimal(token))
                        reject("VdbFieldAliasConflict: Top_MD / MD");
                    continue;
                }
            }
            record.properties.push_back({standard->projectRow,std::string(standard->code),std::string(token)});
        } while (cursor.consume(','));
        cursor.expect('}');
    }
    completeFields(record, group);
    if (group.typeCode == "VDB_2268") {
        const auto* lenProp = propertyOf(record, "Wavelet_Length");
        const auto* vecProp = propertyOf(record, "Vec_Value");
        if (lenProp && vecProp) {
            const auto lenVal = scalar(lenProp->valueJson);
            const auto vecVal = scalar(vecProp->valueJson);
            if (lenVal.isDouble() && vecVal.isString()) {
                const auto doc = QJsonDocument::fromJson(vecVal.toString().toUtf8());
                if (!doc.isArray() || doc.array().size() != static_cast<int>(lenVal.toDouble()))
                    reject("VdbWaveletLengthMismatch");
            }
        }
    }
    for (const auto code : missing) {
        auto* p = propertyOf(record, code);
        if (!p || !present(scalar(p->valueJson))) reject("VdbMissingField: " + std::string(code));
    }
    if (record.properties.empty()) reject("VdbNoMappedFields");
    return record;
}

QByteArray encodeJsonString(std::string_view value) {
    QJsonArray array;
    array.append(QString::fromUtf8(value.data(),static_cast<qsizetype>(value.size())));
    auto bytes = QJsonDocument(array).toJson(QJsonDocument::Compact);
    return bytes.mid(1, bytes.size() - 2);
}

void decodeJson(QFile& file, const VdbCodecProfile& profile, const VdbDatasetDefinition& group,
                VdbDecodedFile& result, const CancelCheck& cancelled) {
    const auto required = requiredCodes(profile,group);
    if (file.size() < 1 || static_cast<std::uint64_t>(file.size()) > profile.maxJsonBytes)
        reject("VdbJsonSize");
    auto bytes = file.read(static_cast<qint64>(profile.maxJsonBytes + 1));
    if (file.error() != QFileDevice::NoError || bytes.size() != file.size())
        reject("VdbFileChangedOrUnreadable");
    Cursor cursor({bytes.constData(),static_cast<std::size_t>(bytes.size())});
    const bool named = profile.layout == VdbJsonLayout::NamedRecordArray;
    if (named) {
        cursor.expect('{');
        if (cursor.key() != profile.arrayMember) reject("VdbJsonMemberMismatch");
        cursor.expect(':');
    }
    auto appendRecord = [&] {
        checkCancel(cancelled);
        if (result.records.size() >= profile.maxRecords) reject("VdbRecordBudget");
        try { result.records.push_back(readRecord(cursor, group, profile, required)); }
        catch (const std::runtime_error& e) {
            reject(std::string(e.what()) + " (record " + std::to_string(result.records.size() + 1) + ")");
        }
    };
    if (profile.layout == VdbJsonLayout::SingleRecord) appendRecord();
    else {
        cursor.expect('[');
        if (cursor.consume(']')) reject("VdbEmptyResource");
        do { appendRecord(); } while (cursor.consume(','));
        cursor.expect(']');
    }
    if (named) cursor.expect('}');
    if (!cursor.done()) reject("VdbJsonTrailingData");
}
} // namespace

detail::SurveyAxisResult detail::applyVdbSurveyAxis(VdbRecord& record, std::string_view offsetCode, std::string_view coordinateCode,
                                                    std::string_view origin) {
    const auto offset = numericToken(propertyOf(record, offsetCode));
    if (offset.empty()) return SurveyAxisResult::NoOffset;
    auto delta = decimal(offset);
    if (delta.digits.starts_with('-')) delta.digits.erase(0,1);
    else if (delta.digits!="0") delta.digits.insert(0,1,'-');
    const auto position = subtractDecimal(decimal(origin),std::move(delta));
    const auto supplied = numericToken(propertyOf(record, coordinateCode));
    if (!supplied.empty() && decimal(supplied) != decimal(position))
        reject("VdbTrajectoryCoordinateConflict: " + std::string(coordinateCode));
    if (decimal(position).exponent < -3)
        reject("VdbTrajectoryCoordinatePrecision: " + std::string(coordinateCode));
    if (!supplied.empty()) return SurveyAxisResult::Verified;
    setConverted(record, *vdbDatasetByCode("VDB_4"), coordinateCode, position);
    return SurveyAxisResult::Derived;
}

bool decodeVdbFile(const VdbCodecProfile& profile, Format declaredFormat, const std::string& path,
                   VdbDecodedFile& result, std::string& error, const CancelCheck& cancelled) {
    result = {};
    error.clear();
    try {
        checkCancel(cancelled);
        const auto& group = requireGroup(profile,VdbDirection::Download,declaredFormat);
        QFile file(QString::fromUtf8(path));
        if (!QFileInfo(file).isFile() || !file.open(QIODevice::ReadOnly)) reject("VdbFileUnreadable");
        VdbDecodedFile staged;
        if (declaredFormat == Format::Json) {
            staged.model.path = path;
            staged.model.kind = "vdb-json";
            staged.model.status = "parsed";
            decodeJson(file,profile,group,staged,cancelled);
            detail::projectVdbRecords(group,staged,cancelled);
        } else if (declaredFormat == Format::ZmapGrid) {
            file.close();
            VdbZmapGrid grid;
            std::string zerr;
            if (!parseVdbZmapGridFile(group.typeCode, path, grid, zerr, cancelled))
                reject(zerr);
            staged.model.path = path;
            staged.model.kind = "vdb-zmap-grid";
            staged.model.status = "parsed";
        } else {
            if (declaredFormat == Format::Las) {
                if (!profile.maxLasBytes || static_cast<std::uint64_t>(file.size()) > profile.maxLasBytes)
                    reject("VdbLasSize");
                staged.model = detail::parseVdbLas2(path,profile.boundLasWellName,cancelled);
            } else staged.model = detail::parseVdbSegy(path,cancelled);
            if (staged.model.status == "failed" ||
                std::any_of(staged.model.issues.begin(),staged.model.issues.end(),
                            [](const ParseIssue& issue) { return issue.blocking; }))
                reject("VdbInvalidBinary: " + staged.model.message);
        }
        checkCancel(cancelled);
        result = std::move(staged);
        return true;
    } catch (const std::exception& e) { error = e.what(); return false; }
}

namespace {
bool writeRevision(VdbDirection direction, const VdbCodecProfile& profile, std::span<const VdbRecord> records,
                   const std::string& path, std::string& error, const CancelCheck& cancelled) {
    error.clear();
    try {
        checkCancel(cancelled);
        const auto& group = requireGroup(profile,direction,Format::Json);
        const auto required = requiredCodes(profile,group);
        if (records.empty() || records.size() > profile.maxRecords) reject("VdbRecordBudget");
        if (profile.layout == VdbJsonLayout::SingleRecord && records.size() != 1) reject("VdbRecordCardinality");
        const QString destination = QString::fromUtf8(path);
        QTemporaryFile file(QFileInfo(destination).absolutePath() + "/.vdb-payload-XXXXXX");
        if (!file.open()) reject("VdbOutputUnavailable");
        std::uint64_t remaining = profile.maxJsonBytes;
        auto write = [&](std::string_view bytes) {
            if (bytes.size() > remaining) reject("VdbJsonSize");
            const auto count = static_cast<qint64>(bytes.size());
            if (file.write(bytes.data(),count) != count) reject("VdbOutputWriteFailed");
            remaining -= bytes.size();
        };
        if (profile.layout == VdbJsonLayout::NamedRecordArray) { write("{"); write(encodeJsonString(profile.arrayMember).toStdString()); write(":"); }
        if (profile.layout != VdbJsonLayout::SingleRecord) write("[");
        bool firstRecord = true;
        for (const auto& record : records) {
            checkCancel(cancelled);
            if (!firstRecord) write(",");
            firstRecord = false;
            write("{");
            std::set<std::string_view> seen;
            auto missing = required;
            std::optional<VdbRecord> completed;
            if (group.typeCode == "VDB_1" || group.typeCode == "VDB_3") {
                completed = record;
                completeFields(*completed, group);
            }
            for (const auto& property : (completed ? *completed : record).properties) {
                const auto* field = vdbStandardFieldByCode(group,property.wireCode);
                if (!field || field->projectRow != property.projectRow)
                    reject("VdbFieldBinding: " + property.wireCode);
                if (!seen.insert(field->code).second) reject("VdbDuplicateField: " + property.wireCode);
                if (property.valueJson.empty() || property.valueJson.size() > remaining) reject("VdbJsonSize");
                Cursor valueCursor(property.valueJson);
                const auto token = valueCursor.token();
                const auto value = scalar(token);
                if (!valueCursor.done()) reject("VdbInvalidJsonValue");
                checkValue(group,*field,token,value,profile);
                if (present(value)) missing.erase(field->code);
                if (seen.size() > 1) write(",");
                write(encodeJsonString(field->code).toStdString()); write(":"); write(token);
            }
            if (!missing.empty()) reject("VdbMissingField: " + std::string(*missing.begin()));
            if (seen.empty()) reject("VdbNoMappedFields");
            write("}");
        }
        if (profile.layout != VdbJsonLayout::SingleRecord) write("]");
        if (profile.layout == VdbJsonLayout::NamedRecordArray) write("}");
        checkCancel(cancelled);
        if (!file.flush()) reject("VdbOutputWriteFailed");
        file.close();
        if (!file.rename(destination)) reject("VdbOutputPublishFailed");
        file.setAutoRemove(false);
        return true;
    } catch (const std::exception& e) { error = e.what(); return false; }
}
} // namespace

bool writeVdbJsonFile(const VdbCodecProfile& profile, std::span<const VdbRecord> records,
                      const std::string& path, std::string& error, const CancelCheck& cancelled) {
    return writeRevision(VdbDirection::Upload,profile,records,path,error,cancelled);
}

bool writeVdbLocalRevisionFile(const VdbCodecProfile& profile, std::span<const VdbRecord> records,
                               const std::string& path, std::string& error, const CancelCheck& cancelled) {
    return writeRevision(VdbDirection::Download,profile,records,path,error,cancelled);
}

} // namespace paleo::data
