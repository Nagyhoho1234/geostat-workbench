#pragma once
// How every window prints a horizontal angle (review UI L4). The model and
// every object store GSLIB azimuths (degrees clockwise from north); the
// Project setting ModellingSettings::azimuth_angles chooses what is SHOWN:
//   true  -> the azimuth itself,                    "az 30"
//   false -> VarioWin's angle, 90 - azimuth,        "angle 60 CCW from E"
// The convention is always named next to the number. GSLIB parameter files
// (.par text, GSLIB forms) keep GSLIB azimuths whatever the setting.

#include "gw/model/project.hpp"

#include <QString>

#include <cmath>

namespace gw::ui {

[[nodiscard]] inline bool showsAzimuths(const Project& p) { return p.settings().azimuth_angles; }

// Azimuth (degrees CW from north) -> the number shown under the given convention, in [0, 360).
[[nodiscard]] inline double displayAngle(bool azimuthAngles, double azimuth) {
    double a = std::fmod(azimuthAngles ? azimuth : 90.0 - azimuth, 360.0);
    if (a < 0.0) a += 360.0;
    a = std::round(a * 100.0) / 100.0 + 0.0;   // 2 decimals; no "-0"
    return a >= 360.0 ? 0.0 : a;
}

// "az 30" or "angle 60 CCW from E".
[[nodiscard]] inline QString angleText(bool azimuthAngles, double azimuth) {
    const QString n = QString::number(displayAngle(azimuthAngles, azimuth), 'g', 6);
    return azimuthAngles ? QStringLiteral("az %1").arg(n) : QStringLiteral("angle %1 CCW from E").arg(n);
}
[[nodiscard]] inline QString angleText(const Project& p, double azimuth) {
    return angleText(showsAzimuths(p), azimuth);
}

}  // namespace gw::ui
