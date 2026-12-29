#include "paleo_data/vdb_codec.h"

#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace paleo::data {
namespace {

[[noreturn]] void reject(const std::string& message) { throw std::runtime_error(message); }

void checkCancel(const CancelCheck& cancelled) {
    if (cancelled && cancelled()) reject("VdbCancelled");
}

bool isValidZmapCode(std::string_view typeCode) {
    return typeCode == "VDB_305" || typeCode == "VDB_306";
}

bool isNullTextToken(const QString& token, const QString& nullText) {
    if (token.isEmpty()) return false;
    if (!nullText.isEmpty() && token.compare(nullText, Qt::CaseInsensitive) == 0) return true;
    return token.compare(QStringLiteral("ZONZ"), Qt::CaseInsensitive) == 0 ||
           token.compare(QStringLiteral("MISSING"), Qt::CaseInsensitive) == 0;
}

double parseDoubleStrict(const QString& raw, const char* label) {
    bool ok = false;
    const double v = raw.trimmed().toDouble(&ok);
    if (!ok || !std::isfinite(v)) reject(std::string("VdbZmapInvalidNumber: ") + label);
    return v;
}

int parseIntStrict(const QString& raw, const char* label) {
    bool ok = false;
    const int v = raw.trimmed().toInt(&ok);
    if (!ok) reject(std::string("VdbZmapInvalidInt: ") + label);
    return v;
}

} // namespace

bool parseVdbZmapGridFile(std::string_view typeCode, const std::string& path,
                          VdbZmapGrid& grid, std::string& error,
                          const CancelCheck& cancelled) {
    grid = {};
    error.clear();
    try {
        checkCancel(cancelled);
        if (!isValidZmapCode(typeCode)) reject("VdbZmapBadDatasetCode");
        QFile file(QString::fromUtf8(path));
        if (!QFileInfo(file).isFile() || !file.open(QIODevice::ReadOnly | QIODevice::Text))
            reject("VdbFileUnreadable");

        VdbZmapGrid out;
        out.typeCode = std::string(typeCode);

        QStringList headerLines;
        bool inData = false;
        while (!file.atEnd()) {
            checkCancel(cancelled);
            const QString line = QString::fromUtf8(file.readLine()).trimmed();
            if (line.isEmpty()) continue;
            if (headerLines.isEmpty() && line.startsWith(QLatin1Char('!'))) {
                out.comments.push_back(line.toUtf8().toStdString());
                continue;
            }
            if (headerLines.size() < 4) {
                headerLines.append(line);
                continue;
            }
            if (line.startsWith(QLatin1Char('@'))) {
                inData = true;
                break;
            }
            reject("VdbZmapMissingDataMarker");
        }

        if (headerLines.size() != 4 || !inData) reject("VdbZmapIncompleteHeader");

        // Line 1: @Grid HEADER, GRID, nodesPerLine
        const QString h1 = headerLines.at(0);
        if (!h1.startsWith(QLatin1Char('@')) || !h1.toUpper().contains(QStringLiteral("GRID")))
            reject("VdbZmapBadHeaderLine1");
        const QStringList p1 = h1.split(QLatin1Char(','));
        if (p1.size() < 3) reject("VdbZmapBadHeaderLine1");
        out.fileType = p1.at(1).trimmed().toUtf8().toStdString();
        out.nodesPerLine = parseIntStrict(p1.at(2), "nodesPerLine");
        if (out.nodesPerLine <= 0 || out.nodesPerLine > 1000) reject("VdbZmapBadNodesPerLine");

        // Line 2: fieldWidth, nullValue, nullText, decimalPlaces, startColumn
        const QStringList p2 = headerLines.at(1).split(QLatin1Char(','));
        if (p2.size() < 5) reject("VdbZmapBadHeaderLine2");
        out.fieldWidth = parseIntStrict(p2.at(0), "fieldWidth");
        out.nullValue = parseDoubleStrict(p2.at(1), "nullValue");
        out.nullText = p2.at(2).trimmed().toUtf8().toStdString();
        out.decimalPlaces = parseIntStrict(p2.at(3), "decimalPlaces");
        out.startColumn = parseIntStrict(p2.at(4), "startColumn");
        if (out.fieldWidth <= 0 || out.decimalPlaces < 0 || out.decimalPlaces > 15 || out.startColumn < 1)
            reject("VdbZmapBadHeaderLine2");

        // Line 3: rowCount, colCount, xMin, xMax, yMin, yMax
        const QStringList p3 = headerLines.at(2).split(QLatin1Char(','));
        if (p3.size() < 6) reject("VdbZmapBadHeaderLine3");
        out.rowCount = parseIntStrict(p3.at(0), "rowCount");
        out.colCount = parseIntStrict(p3.at(1), "colCount");
        if (out.rowCount <= 0 || out.colCount <= 0) reject("VdbZmapBadDimensions");
        constexpr std::uint64_t kMaxCells = 16ULL * 1024 * 1024;
        const std::uint64_t expected = static_cast<std::uint64_t>(out.rowCount) * static_cast<std::uint64_t>(out.colCount);
        if (expected > kMaxCells) reject("VdbZmapGridBudget");
        out.xMin = parseDoubleStrict(p3.at(2), "xMin");
        out.xMax = parseDoubleStrict(p3.at(3), "xMax");
        out.yMin = parseDoubleStrict(p3.at(4), "yMin");
        out.yMax = parseDoubleStrict(p3.at(5), "yMax");
        if (out.xMax < out.xMin || out.yMax < out.yMin) reject("VdbZmapBadExtent");

        // Line 4: rotationAngle, dx, dy
        const QStringList p4 = headerLines.at(3).split(QLatin1Char(','));
        if (p4.size() < 3) reject("VdbZmapBadHeaderLine4");
        out.rotationAngle = parseDoubleStrict(p4.at(0), "rotationAngle");
        out.dx = parseDoubleStrict(p4.at(1), "dx");
        out.dy = parseDoubleStrict(p4.at(2), "dy");

        const QString nullText = QString::fromUtf8(out.nullText);
        out.values.reserve(static_cast<std::size_t>(expected));
        while (!file.atEnd()) {
            checkCancel(cancelled);
            const QString line = QString::fromUtf8(file.readLine()).trimmed();
            if (line.isEmpty() || line.startsWith(QLatin1Char('!'))) continue;
            const QStringList tokens = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
            for (const QString& tok : tokens) {
                if (isNullTextToken(tok, nullText)) {
                    out.values.push_back(std::numeric_limits<double>::quiet_NaN());
                    continue;
                }
                bool ok = false;
                const double v = tok.toDouble(&ok);
                if (!ok || !std::isfinite(v)) reject("VdbZmapInvalidValue");
                if (std::abs(v - out.nullValue) <= 1e-6 ||
                    (nullText == QLatin1String("99999") && std::abs(v - 99999.0) <= 1e-6)) {
                    out.values.push_back(std::numeric_limits<double>::quiet_NaN());
                } else {
                    out.values.push_back(v);
                }
            }
        }
        if (out.values.size() != static_cast<std::size_t>(expected))
            reject("VdbZmapValueCountMismatch");
        checkCancel(cancelled);
        grid = std::move(out);
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

bool writeVdbZmapGridFile(const VdbZmapGrid& grid, const std::string& path,
                          std::string& error, const CancelCheck& cancelled) {
    error.clear();
    try {
        checkCancel(cancelled);
        if (!isValidZmapCode(grid.typeCode)) reject("VdbZmapBadDatasetCode");
        if (grid.rowCount <= 0 || grid.colCount <= 0) reject("VdbZmapBadDimensions");
        const std::size_t expected = static_cast<std::size_t>(grid.rowCount) * static_cast<std::size_t>(grid.colCount);
        if (grid.values.size() != expected) reject("VdbZmapValueCountMismatch");
        if (grid.nodesPerLine <= 0 || grid.fieldWidth <= 0 || grid.startColumn < 1)
            reject("VdbZmapBadHeaderLine2");
        const int decimals = grid.decimalPlaces > 0 ? grid.decimalPlaces : 7;
        const QString fileType = grid.fileType.empty() ? QStringLiteral("GRID") : QString::fromUtf8(grid.fileType);
        const QString nullText = QString::fromUtf8(grid.nullText);

        QByteArray buf;
        for (const auto& c : grid.comments) {
            const QString line = QString::fromUtf8(c).trimmed();
            if (!line.isEmpty()) {
                buf.append(line.startsWith(QLatin1Char('!')) ? line.toUtf8() : QByteArray("! ") + line.toUtf8());
                buf.append('\n');
            }
        }
        buf.append(QStringLiteral("@Grid HEADER, %1, %2\n").arg(fileType).arg(grid.nodesPerLine).toUtf8());
        buf.append(QStringLiteral("%1, %2, %3, %4, %5\n")
                       .arg(grid.fieldWidth)
                       .arg(QString::number(grid.nullValue, 'f', 1))
                       .arg(nullText)
                       .arg(decimals)
                       .arg(grid.startColumn)
                       .toUtf8());
        buf.append(QStringLiteral("%1, %2, %3, %4, %5, %6\n")
                       .arg(grid.rowCount)
                       .arg(grid.colCount)
                       .arg(QString::number(grid.xMin, 'f', 4))
                       .arg(QString::number(grid.xMax, 'f', 4))
                       .arg(QString::number(grid.yMin, 'f', 4))
                       .arg(QString::number(grid.yMax, 'f', 4))
                       .toUtf8());
        buf.append(QStringLiteral("%1, %2, %3\n")
                       .arg(QString::number(grid.rotationAngle, 'f', 4))
                       .arg(QString::number(grid.dx, 'f', 4))
                       .arg(QString::number(grid.dy, 'f', 4))
                       .toUtf8());
        buf.append("@\n");

        const int width = std::max(grid.fieldWidth, decimals + 4);
        int col = 0;
        for (std::size_t i = 0; i < grid.values.size(); ++i) {
            checkCancel(cancelled);
            const double v = grid.values[i];
            const QString tok = std::isfinite(v)
                ? QString::number(v, 'f', std::min(decimals, 7))
                : QString::number(grid.nullValue, 'f', 1);
            if (col > 0) buf.append(' ');
            buf.append(tok.rightJustified(width, QLatin1Char(' ')).toUtf8());
            ++col;
            if (col == grid.nodesPerLine || i + 1 == grid.values.size()) {
                buf.append('\n');
                col = 0;
            }
        }

        const QString dest = QString::fromUtf8(path);
        QSaveFile out(dest);
        out.setDirectWriteFallback(false);
        if (!out.open(QIODevice::WriteOnly) || out.write(buf) != buf.size() || !out.commit())
            reject("VdbOutputWriteFailed");
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

} // namespace paleo::data
