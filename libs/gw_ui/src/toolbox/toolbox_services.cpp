#include "toolbox/toolbox_services.hpp"

#include "gw/model/project.hpp"

#include <QVariantList>

#include <algorithm>
#include <cmath>
#include <limits>

namespace gw::ui {

const FieldBinding* BoundParameters::binding(std::string_view field) const noexcept {
    for (const auto& b : bindings)
        if (b.field == field) return &b;
    return nullptr;
}

nlohmann::json to_json(const QVariant& v) {
    switch (v.typeId()) {
        case QMetaType::UnknownType: return nullptr;
        case QMetaType::Bool: return v.toBool();
        case QMetaType::Int:
        case QMetaType::LongLong:
        case QMetaType::Short:
        case QMetaType::Long: return v.toLongLong();
        case QMetaType::UInt:
        case QMetaType::ULongLong:
        case QMetaType::UShort:
        case QMetaType::ULong: return v.toULongLong();
        case QMetaType::Double:
        case QMetaType::Float: return v.toDouble();
        case QMetaType::QVariantList:
        case QMetaType::QStringList: {
            nlohmann::json a = nlohmann::json::array();
            for (const QVariant& e : v.toList()) a.push_back(to_json(e));
            return a;
        }
        case QMetaType::QVariantMap: {
            nlohmann::json o = nlohmann::json::object();
            const QVariantMap m = v.toMap();
            for (auto it = m.cbegin(); it != m.cend(); ++it) o[it.key().toStdString()] = to_json(it.value());
            return o;
        }
        default: return v.toString().toStdString();
    }
}

QVariant to_qvariant(const nlohmann::json& j) {
    switch (j.type()) {
        case nlohmann::json::value_t::null: return {};
        case nlohmann::json::value_t::boolean: return j.get<bool>();
        case nlohmann::json::value_t::number_integer: {
            const auto i = j.get<std::int64_t>();
            if (i >= std::numeric_limits<int>::min() && i <= std::numeric_limits<int>::max())
                return static_cast<int>(i);
            return static_cast<qlonglong>(i);
        }
        case nlohmann::json::value_t::number_unsigned: {
            const auto u = j.get<std::uint64_t>();
            if (u <= static_cast<std::uint64_t>(std::numeric_limits<int>::max())) return static_cast<int>(u);
            return static_cast<qulonglong>(u);
        }
        case nlohmann::json::value_t::number_float: return j.get<double>();
        case nlohmann::json::value_t::string: return QString::fromStdString(j.get<std::string>());
        case nlohmann::json::value_t::array: {
            QVariantList l;
            for (const auto& e : j) l.push_back(to_qvariant(e));
            return l;
        }
        case nlohmann::json::value_t::object: return to_qvariant_map(j);
        default: return {};
    }
}

QVariantMap to_qvariant_map(const nlohmann::json& object) {
    QVariantMap m;
    if (!object.is_object()) return m;
    for (auto it = object.begin(); it != object.end(); ++it)
        m.insert(QString::fromStdString(it.key()), to_qvariant(it.value()));
    return m;
}

namespace {
bool is_number(const QVariant& v) {
    switch (v.typeId()) {
        case QMetaType::Int: case QMetaType::UInt: case QMetaType::LongLong: case QMetaType::ULongLong:
        case QMetaType::Double: case QMetaType::Float: case QMetaType::Short: case QMetaType::UShort:
        case QMetaType::Long: case QMetaType::ULong:
            return true;
        default:
            return false;
    }
}
bool is_list(const QVariant& v) {
    return v.typeId() == QMetaType::QVariantList || v.typeId() == QMetaType::QStringList;
}
}  // namespace

bool same_value(const QVariant& a, const QVariant& b) {
    if (is_number(a) && is_number(b)) {
        const double x = a.toDouble(), y = b.toDouble();
        if (std::isnan(x) || std::isnan(y)) return std::isnan(x) && std::isnan(y);
        return std::abs(x - y) <= 1e-6 * std::max({1.0, std::abs(x), std::abs(y)});
    }
    if (is_list(a) && is_list(b)) {
        const QVariantList la = a.toList(), lb = b.toList();
        if (la.size() != lb.size()) return false;
        for (qsizetype i = 0; i < la.size(); ++i)
            if (!same_value(la[i], lb[i])) return false;
        return true;
    }
    if (a.typeId() == QMetaType::QVariantMap && b.typeId() == QMetaType::QVariantMap) {
        const QVariantMap ma = a.toMap(), mb = b.toMap();
        if (ma.size() != mb.size()) return false;
        for (auto it = ma.cbegin(); it != ma.cend(); ++it) {
            auto jt = mb.constFind(it.key());
            if (jt == mb.cend() || !same_value(it.value(), jt.value())) return false;
        }
        return true;
    }
    if (!a.isValid() || !b.isValid()) return a.isValid() == b.isValid();
    return a.toString() == b.toString();
}

QString describe_source(const Project& project, ObjectId id, Revision rev) {
    if (id.is_null()) return {};
    QString what;
    if (auto info = project.info(id)) {
        switch (info->kind) {
            case ObjectKind::Dataset: what = QStringLiteral("Dataset"); break;
            case ObjectKind::VariogramModel: what = QStringLiteral("Model"); break;
            case ObjectKind::IndicatorModelSet: what = QStringLiteral("Indicator models"); break;
            case ObjectKind::CoregionalizationModel: what = QStringLiteral("Coregionalization"); break;
            case ObjectKind::GridDef: what = QStringLiteral("Grid definition"); break;
            case ObjectKind::Grid: what = QStringLiteral("Grid"); break;
            case ObjectKind::GridStack: what = QStringLiteral("Realizations"); break;
            case ObjectKind::TransformTable: what = QStringLiteral("Transform"); break;
            default: what = QString::fromUtf8(object_kind_name(info->kind).data(),
                                              static_cast<qsizetype>(object_kind_name(info->kind).size()));
        }
    } else {
        return QStringLiteral("(removed object) rev %1").arg(rev);
    }
    return QStringLiteral("%1 '%2' rev %3")
        .arg(what, QString::fromStdString(project.name_of(id)))
        .arg(rev);
}

}  // namespace gw::ui
