#pragma once
#include <QString>

namespace paleo::data::detail {
// Queries using this expression alias the track table as t. Old workspaces
// recorded the generator in the sheet and its scheme/child IDs on interval rows.
inline const QString& generatedSeismicSubdivisionSql() {
    static const QString predicate=QStringLiteral(
        "(t.source_id IS NULL AND coalesce(t.type,'')='地震小层' AND ("
        "coalesce(json_extract(CASE WHEN json_valid(t.sheet) THEN t.sheet ELSE '{}' END,'$.generator'),'')="
        "'paleo.seismic_stratigraphy' OR (coalesce(t.sheet,'')='seismic_framework' AND EXISTS ("
        "SELECT 1 FROM intervals old WHERE old.track_id=t.id AND "
        "EXISTS (SELECT 1 FROM json_each(CASE WHEN json_valid(old.properties) THEN old.properties ELSE '[]' END) p "
        "WHERE json_extract(p.value,'$.name')='schemeId' AND length(json_extract(p.value,'$.text'))>0) AND "
        "EXISTS (SELECT 1 FROM json_each(CASE WHEN json_valid(old.properties) THEN old.properties ELSE '[]' END) p "
        "WHERE json_extract(p.value,'$.name')='subIntervalId' AND json_extract(p.value,'$.text')=old.name)"
        "))))");
    return predicate;
}
}
