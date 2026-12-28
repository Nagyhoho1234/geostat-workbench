#pragma once
// Qt meta-type declarations and small conversions for gw_model types used in
// signals and item models.

#include "gw/model/ids.hpp"
#include "gw/model/project.hpp"

#include <QList>
#include <QMetaType>
#include <QString>

#include <optional>
#include <string_view>

Q_DECLARE_METATYPE(gw::ObjectId)
Q_DECLARE_METATYPE(gw::ObjectKind)
Q_DECLARE_METATYPE(gw::ChangeEvent)

namespace gw::ui {

[[nodiscard]] inline QString qstr(std::string_view s) {
    return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size()));
}
[[nodiscard]] inline std::string stdstr(const QString& s) { return s.toUtf8().toStdString(); }

[[nodiscard]] inline QString idString(ObjectId id) { return qstr(id.to_string()); }
// Parses the 8-4-4-4-12 form written by idString(); nullopt when malformed.
[[nodiscard]] std::optional<ObjectId> parseId(const QString&);

// User-facing plural label of an object kind ("Datasets", "Variogram models", …).
[[nodiscard]] QString kindGroupLabel(ObjectKind);
// User-facing singular label ("Dataset", "Variogram model", …).
[[nodiscard]] QString kindLabel(ObjectKind);

// A number typed by the user: "0.5", "1e-3" and, with no '.' and a single
// ',', the decimal comma "0,5" (review N-77). Independent of the Qt and C
// locales; nullopt for empty, malformed or non-finite text.
[[nodiscard]] std::optional<double> parseUserNumber(const QString&);

// Registers the meta types above (idempotent). Called by Session.
void registerMetaTypes();

}  // namespace gw::ui
