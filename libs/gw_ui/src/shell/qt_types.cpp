#include "gw/ui/shell/qt_types.hpp"

#include <QLocale>

#include <cmath>

namespace gw::ui {

std::optional<ObjectId> parseId(const QString& s) {
    return ObjectId::parse(stdstr(s.trimmed()));
}

std::optional<double> parseUserNumber(const QString& text) {
    QString t = text.trimmed();
    if (t.isEmpty()) return std::nullopt;
    if (!t.contains(QLatin1Char('.')) && t.count(QLatin1Char(',')) == 1) t.replace(QLatin1Char(','), QLatin1Char('.'));
    bool ok = false;
    QLocale c = QLocale::c();
    c.setNumberOptions(QLocale::RejectGroupSeparator);   // "1,000.5" is not a number
    const double v = c.toDouble(t, &ok);
    if (!ok || !std::isfinite(v)) return std::nullopt;
    return v;
}

QString kindGroupLabel(ObjectKind k) {
    switch (k) {
        case ObjectKind::Dataset: return QStringLiteral("Datasets");
        case ObjectKind::VariogramModel: return QStringLiteral("Variogram models");
        case ObjectKind::IndicatorModelSet: return QStringLiteral("Indicator model sets");
        case ObjectKind::CoregionalizationModel: return QStringLiteral("Coregionalization models");
        case ObjectKind::ExperimentalVariogram: return QStringLiteral("Experimental variograms");
        case ObjectKind::VariogramMap: return QStringLiteral("Variogram maps");
        case ObjectKind::GridDef: return QStringLiteral("Grid definitions");
        case ObjectKind::Grid: return QStringLiteral("Grids");
        case ObjectKind::GridStack: return QStringLiteral("Realizations");
        case ObjectKind::TransformTable: return QStringLiteral("Transform tables");
        case ObjectKind::DeclusterResult: return QStringLiteral("Declustering results");
        case ObjectKind::CrossValidation: return QStringLiteral("Cross-validations");
        case ObjectKind::ReproductionCheck: return QStringLiteral("Reproduction checks");
        case ObjectKind::ParameterSet: return QStringLiteral("Parameter sets");
        case ObjectKind::RunRecord: return QStringLiteral("Runs");
    }
    return QStringLiteral("Objects");
}

QString kindLabel(ObjectKind k) {
    switch (k) {
        case ObjectKind::Dataset: return QStringLiteral("Dataset");
        case ObjectKind::VariogramModel: return QStringLiteral("Variogram model");
        case ObjectKind::IndicatorModelSet: return QStringLiteral("Indicator model set");
        case ObjectKind::CoregionalizationModel: return QStringLiteral("Coregionalization model");
        case ObjectKind::ExperimentalVariogram: return QStringLiteral("Experimental variogram");
        case ObjectKind::VariogramMap: return QStringLiteral("Variogram map");
        case ObjectKind::GridDef: return QStringLiteral("Grid definition");
        case ObjectKind::Grid: return QStringLiteral("Grid");
        case ObjectKind::GridStack: return QStringLiteral("Realizations");
        case ObjectKind::TransformTable: return QStringLiteral("Transform table");
        case ObjectKind::DeclusterResult: return QStringLiteral("Declustering result");
        case ObjectKind::CrossValidation: return QStringLiteral("Cross-validation");
        case ObjectKind::ReproductionCheck: return QStringLiteral("Reproduction check");
        case ObjectKind::ParameterSet: return QStringLiteral("Parameter set");
        case ObjectKind::RunRecord: return QStringLiteral("Run");
    }
    return QStringLiteral("Object");
}

void registerMetaTypes() {
    static const bool once = [] {
        qRegisterMetaType<gw::ObjectId>("gw::ObjectId");
        qRegisterMetaType<gw::ObjectKind>("gw::ObjectKind");
        qRegisterMetaType<gw::ChangeEvent>("gw::ChangeEvent");
        qRegisterMetaType<QList<gw::ChangeEvent>>("QList<gw::ChangeEvent>");
        return true;
    }();
    (void)once;
}

}  // namespace gw::ui
