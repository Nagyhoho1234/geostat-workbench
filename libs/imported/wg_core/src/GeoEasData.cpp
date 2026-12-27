#include "GeoEasData.h"
#include <QFile>
#include <QRegularExpression>

std::optional<GeoEasData> parseGeoEasFile(const QString &path, QString *errorOut) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (errorOut) *errorOut = "Cannot open: " + path;
        return std::nullopt;
    }
    QStringList lines = QString::fromUtf8(file.readAll()).split('\n');
    if (lines.size() < 2) {
        if (errorOut) *errorOut = "File too short to be Geo-EAS format: " + path;
        return std::nullopt;
    }

    GeoEasData data;
    int idx = 0;
    data.title = lines[idx++].trimmed();

    bool ok = false;
    int nvar = lines[idx++].trimmed().toInt(&ok);
    if (!ok || nvar <= 0) {
        if (errorOut) *errorOut = "Invalid variable count on line 2 of: " + path;
        return std::nullopt;
    }

    for (int i = 0; i < nvar; ++i) {
        if (idx >= lines.size()) {
            if (errorOut) *errorOut = "File ended before all variable names were read: " + path;
            return std::nullopt;
        }
        data.variableNames << lines[idx++].trimmed();
    }

    for (; idx < lines.size(); ++idx) {
        QString line = lines[idx].trimmed();
        if (line.isEmpty())
            continue;
        QStringList tokens = line.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
        if (tokens.size() < nvar)
            continue; // tolerate trailing blank/short lines
        QVector<double> row;
        for (int i = 0; i < nvar; ++i)
            row << tokens[i].toDouble();
        data.rows << row;
    }

    return data;
}
