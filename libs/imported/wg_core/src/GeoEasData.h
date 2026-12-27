#pragma once
#include <QString>
#include <QStringList>
#include <QVector>
#include <optional>

// The classic GSLIB "Geo-EAS" data file format: line 1 = free-text title,
// line 2 = variable count, next `count` lines = one variable name each,
// remaining lines = whitespace-separated numeric rows with `count` columns.
struct GeoEasData {
    QString title;
    QStringList variableNames;
    QVector<QVector<double>> rows;
};

std::optional<GeoEasData> parseGeoEasFile(const QString &path, QString *errorOut = nullptr);
