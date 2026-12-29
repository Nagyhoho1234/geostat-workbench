#!/usr/bin/env python3
"""Regenerate LICENSES/Qt/THIRD-PARTY-ATTRIBUTIONS.txt from the Qt SPDX SBOMs.

The Qt installation used for the build has no Licenses/ folder; its
sbom/<module>-<version>.spdx.json files list every third-party component
(qt_attribution.json entries and bundled libraries) with its SPDX licence
expression and copyright, plus the texts of the LicenseRef-* licences.
This script writes the attributions of the Qt modules and plugins that the
Workbench package ships (SHIPPED_SCOPES) to one committed text file, and
checks that every SPDX licence id they use has a text in LICENSES/.

  python tools/qt_attributions.py --qt-dir C:/Qt/6.8.3/msvc2022_64
  python tools/qt_attributions.py --qt-dir ... --check       # exit 1 if stale
  python tools/qt_attributions.py --qt-dir ... --fetch       # download missing
                                                             # SPDX texts
  python3 tools/qt_attributions.py --qt-dir ~/gw/qt/6.8.3/gcc_64   # Linux package
  python3 tools/qt_attributions.py --qt-dir ~/gw/qt/6.8.3/macos    # macOS package

--platform (default: the platform the script runs on) selects the shipped
modules and plugins and the output file: windows -> THIRD-PARTY-ATTRIBUTIONS.txt
(windeployqt), linux -> THIRD-PARTY-ATTRIBUTIONS-linux.txt (Qt's deployment
script, cmake/gw_install.cmake), macos -> THIRD-PARTY-ATTRIBUTIONS-macos.txt
(packaging/macos_deploy_qt.cmake).

The generated file starts with "Qt version: <x.y.z>"; the install step
(packaging/collect_licenses.cmake) compares that line with the Qt version of
the build. After a Qt upgrade run the script again and commit the result.
"""
from __future__ import annotations

import argparse
import json
import re
import sys
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_OUT = {
    "windows": ROOT / "LICENSES" / "Qt" / "THIRD-PARTY-ATTRIBUTIONS.txt",
    "linux": ROOT / "LICENSES" / "Qt" / "THIRD-PARTY-ATTRIBUTIONS-linux.txt",
    "macos": ROOT / "LICENSES" / "Qt" / "THIRD-PARTY-ATTRIBUTIONS-macos.txt",
}
LICENSES_DIR = ROOT / "LICENSES"
SPDX_URL = "https://raw.githubusercontent.com/spdx/license-list-data/main/text/{}.txt"

SBOM_MODULES = ("qtbase", "qtsvg", "qtcharts")

# Qt modules / plugins / bundled libraries whose code is in the DLLs that the
# Windows package ships (windeployqt output for GeostatWorkbench.exe and gwb.exe:
# Qt6Core, Gui, Widgets, Network, OpenGL, OpenGLWidgets, Svg, Charts and the
# platforms/styles/imageformats/iconengines/generic/networkinformation/tls
# plugins). Build tools (moc, rcc, ...), Test, DBus, Sql and the CMake-only
# "Platform" attributions are not shipped.
SHIPPED_SCOPES_WINDOWS = {
    # qtbase modules
    "Core", "Gui", "Widgets", "Network", "OpenGL", "OpenGLWidgets",
    # qtbase bundled third-party libraries linked into the modules above
    "BundledPcre2", "BundledZLIB", "ZlibPrivate", "BundledLibpng", "PngPrivate",
    "BundledLibjpeg", "BundledLibjpeg12bits", "BundledLibjpeg16bits", "JpegPrivate",
    "BundledFreetype", "FreetypePrivate", "BundledHarfbuzz", "HarfbuzzPrivate",
    # qtbase plugins in the package
    "QWindowsIntegrationPlugin", "QOffscreenIntegrationPlugin", "QModernWindowsStylePlugin",
    "QICOPlugin", "QJpegPlugin", "QGifPlugin", "QTuioTouchPlugin", "QNLMNIPlugin",
    "QTlsBackendOpenSSLPlugin", "QSchannelBackendPlugin", "QTlsBackendCertOnlyPlugin",
    # qtsvg
    "Svg", "QSvgPlugin", "QSvgIconPlugin",
    # qtcharts
    "Charts",
}

# Linux package (qt_deploy_runtime_dependencies in cmake/gw_install.cmake):
# lib/libQt6{Core,Gui,Widgets,OpenGL,OpenGLWidgets,DBus,XcbQpa,Svg,Charts,
# EglFSDeviceIntegration,EglFsKms*}.so.6 and the platforms (xcb, offscreen),
# xcbglintegrations, egldeviceintegrations, platforminputcontexts,
# imageformats and iconengines plugins. FreeType and zlib are the system's.
SHIPPED_SCOPES_LINUX = {
    # qtbase modules (and the static helper modules linked into them)
    "Core", "Gui", "Widgets", "OpenGL", "OpenGLWidgets", "DBus", "XcbQpaPrivate",
    "EglFSDeviceIntegrationPrivate", "EglFsKmsSupportPrivate", "EglFsKmsGbmSupportPrivate",
    "KmsSupportPrivate", "InputSupportPrivate", "DeviceDiscoverySupportPrivate", "FbSupportPrivate",
    # qtbase bundled third-party libraries linked into the modules above
    "BundledPcre2", "BundledLibpng", "PngPrivate", "BundledLibjpeg", "BundledLibjpeg12bits",
    "BundledLibjpeg16bits", "JpegPrivate", "BundledHarfbuzz", "HarfbuzzPrivate",
    # qtbase plugins in the package
    "QXcbIntegrationPlugin", "QOffscreenIntegrationPlugin", "QXcbEglIntegrationPlugin",
    "QXcbGlxIntegrationPlugin", "QEglFSEmulatorIntegrationPlugin", "QEglFSKmsEglDeviceIntegrationPlugin",
    "QEglFSKmsGbmIntegrationPlugin", "QEglFSX11IntegrationPlugin", "QComposePlatformInputContextPlugin",
    "QIbusPlatformInputContextPlugin", "QGifPlugin", "QICOPlugin", "QJpegPlugin",
    # qtsvg
    "Svg", "QSvgPlugin", "QSvgIconPlugin",
    # qtcharts
    "Charts",
}

# macOS package (packaging/macos_deploy_qt.cmake): GeostatWorkbench.app/Contents/
# Frameworks/Qt{Core,Gui,Widgets,OpenGL,OpenGLWidgets,DBus,Svg,Charts}.framework
# and the platforms (cocoa, offscreen), styles (macstyle), imageformats and
# iconengines plugins. zlib is the system's.
SHIPPED_SCOPES_MACOS = {
    # qtbase modules
    "Core", "Gui", "Widgets", "OpenGL", "OpenGLWidgets", "DBus",
    # qtbase bundled third-party libraries linked into the modules above
    "BundledPcre2", "BundledLibpng", "PngPrivate", "BundledLibjpeg", "BundledLibjpeg12bits",
    "BundledLibjpeg16bits", "JpegPrivate", "BundledFreetype", "FreetypePrivate",
    "BundledHarfbuzz", "HarfbuzzPrivate",
    # qtbase plugins in the package
    "QCocoaIntegrationPlugin", "QOffscreenIntegrationPlugin", "QMacStylePlugin",
    "QGifPlugin", "QICOPlugin", "QJpegPlugin",
    # qtsvg
    "Svg", "QSvgPlugin", "QSvgIconPlugin",
    # qtcharts
    "Charts",
}

SHIPPED_SCOPES_BY_PLATFORM = {"windows": SHIPPED_SCOPES_WINDOWS, "linux": SHIPPED_SCOPES_LINUX,
                              "macos": SHIPPED_SCOPES_MACOS}
SHIPPED_SCOPES = SHIPPED_SCOPES_WINDOWS   # set by main() from --platform

ID_RE = re.compile(r"^SPDXRef-Package-(?P<mod>qt[a-z0-9]+)-(?P<kind>qt-module|qt-plugin|qt-bundled-3rdparty-module|qt-3rdparty-sources)-(?P<rest>.+)$")
TOKEN_RE = re.compile(r"[A-Za-z0-9.+\-]+")


def spdx_ids(expr: str) -> list[str]:
    """Licence ids of an SPDX expression (operators, WITH exceptions dropped)."""
    out: list[str] = []
    toks = TOKEN_RE.findall(expr or "")
    skip_next = False
    for t in toks:
        if skip_next:
            skip_next = False
            continue
        if t in ("AND", "OR"):
            continue
        if t == "WITH":
            skip_next = True
            continue
        if t in ("NOASSERTION", "NONE"):
            continue
        out.append(t)
    return out


def classify(pkg: dict) -> tuple[str, str, str] | None:
    """(sbom module, kind, scope) of a package, or None for non-Qt entries."""
    m = ID_RE.match(pkg.get("SPDXID", ""))
    if not m:
        return None
    rest = m.group("rest")
    kind = m.group("kind")
    if kind == "qt-3rdparty-sources":
        scope = rest.split("-Attribution-", 1)[0]
    else:
        scope = rest
    return m.group("mod"), kind, scope


def clean(text: str) -> str:
    return (text or "").replace("\r\n", "\n").strip()


def generate(sbom_dir: Path, version: str) -> tuple[str, set[str], dict[str, str]]:
    modules: list[tuple[str, str, str]] = []     # (module, scope, licence)
    bundled: list[dict] = []
    attributions: list[dict] = []
    extracted: dict[str, str] = {}
    ids: set[str] = set()
    for mod in SBOM_MODULES:
        path = sbom_dir / f"{mod}-{version}.spdx.json"
        if not path.is_file():
            raise SystemExit(f"qt_attributions: missing {path}")
        doc = json.loads(path.read_text(encoding="utf-8"))
        for x in doc.get("hasExtractedLicensingInfos", []):
            extracted.setdefault(x["licenseId"], clean(x.get("extractedText", "")))
        for p in doc.get("packages", []):
            c = classify(p)
            if not c:
                continue
            _, kind, scope = c
            if scope not in SHIPPED_SCOPES:
                continue
            lic = p.get("licenseConcluded") or "NOASSERTION"
            ids.update(spdx_ids(lic))
            if kind in ("qt-module", "qt-plugin"):
                modules.append((mod, scope, lic))
            elif kind == "qt-bundled-3rdparty-module":
                if scope.endswith("Private"):
                    continue   # same library as the Bundled* entry
                bundled.append({"mod": mod, "scope": scope, "lic": lic, "p": p})
            else:
                attributions.append({"mod": mod, "scope": scope, "lic": lic, "p": p})

    lines: list[str] = []
    w = lines.append
    w(f"Qt version: {version}")
    w("")
    w(f"Qt {version}: third-party attributions of the shipped Qt modules")
    w("=" * 64)
    w("")
    w("Generated by tools/qt_attributions.py from the SPDX bills of materials")
    w(f"of the Qt installation ({', '.join(f'{m}-{version}.spdx.json' for m in SBOM_MODULES)},")
    w("copied next to this file). Names, versions, licence expressions and")
    w("copyright lines are copied from the SBOMs as they are; characters that")
    w("the SBOM itself stores as U+FFFD are left unchanged. The licence texts")
    w("of the SPDX ids below are in this folder as <SPDX-ID>.txt; the texts of")
    w("the LicenseRef-* ids are at the end of this file. Corresponding Qt source:")
    w(f"https://download.qt.io/archive/qt/{version.rsplit('.', 1)[0]}/{version}/submodules/")
    w("(qtbase, qtsvg, qtcharts everywhere-src archives) and https://code.qt.io/.")
    w("")
    w("Qt modules and plugins in the package")
    w("-------------------------------------")
    for mod, scope, lic in sorted(set(modules)):
        w(f"  {mod:9s} {scope:28s} {lic}")
    w("")
    w("The Workbench uses the LGPL-3.0-only option for the qtbase and qtsvg")
    w("modules and GPL-3.0-only for Qt Charts (see THIRD-PARTY-NOTICES.txt).")
    w("")

    def entry(e: dict, title: str) -> None:
        p = e["p"]
        w(f"{title}")
        w(f"  Qt module scope : {e['mod']} / {e['scope']}")
        w(f"  Version         : {p.get('versionInfo', 'unknown')}")
        w(f"  Licence         : {e['lic']}")
        dl = p.get("downloadLocation")
        if dl and dl != "NOASSERTION":
            w(f"  Source          : {dl}")
        cr = clean(p.get("copyrightText", ""))
        if cr and cr != "NOASSERTION":
            w("  Copyright       :")
            for cl in cr.split("\n"):
                w(f"    {cl}".rstrip())
        w("")

    w("Bundled third-party libraries")
    w("-----------------------------")
    w("")
    for e in sorted(bundled, key=lambda e: (e["mod"], e["scope"])):
        entry(e, e["scope"].replace("Bundled", ""))
    w("Third-party code inside the shipped modules (qt_attribution.json)")
    w("-----------------------------------------------------------------")
    w("")
    seen: set[tuple] = set()
    for e in sorted(attributions, key=lambda e: (e["mod"], e["scope"], e["p"].get("name", ""))):
        p = e["p"]
        name = p.get("name", "").split("_Attribution_", 1)[-1]
        key = (name, p.get("versionInfo"), e["lic"], clean(p.get("copyrightText", "")))
        if key in seen:
            continue   # same component listed under two scopes (e.g. freetype)
        seen.add(key)
        entry(e, name)

    refs = sorted(i for i in ids if i.startswith("LicenseRef-") and i != "LicenseRef-Qt-Commercial")
    w("LicenseRef texts (from the SBOMs' hasExtractedLicensingInfos)")
    w("--------------------------------------------------------------")
    w("LicenseRef-Qt-Commercial is the commercial Qt licence option; it is not")
    w("used by this package and its text is not reproduced.")
    w("")
    for r in refs:
        w(f"== {r} ==")
        w(extracted.get(r, "(no text in the SBOM)"))
        w("")
    w("SPDX licence ids used above (texts: <SPDX-ID>.txt in this folder)")
    w("------------------------------------------------------------------")
    for i in sorted(i for i in ids if not i.startswith("LicenseRef-")):
        w(f"  {i}")
    w("")
    return "\n".join(lines), {i for i in ids if not i.startswith("LicenseRef-")}, extracted


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    ap.add_argument("--qt-dir", required=True, help="Qt prefix, e.g. C:/Qt/6.8.3/msvc2022_64")
    ap.add_argument("--qt-version", help="default: the version in the SBOM file names")
    ap.add_argument("--platform", choices=sorted(DEFAULT_OUT),
                    default={"win32": "windows", "darwin": "macos"}.get(sys.platform, "linux"),
                    help="package whose shipped Qt modules are listed (default: this platform)")
    ap.add_argument("--out", type=Path, help="default: LICENSES/Qt/THIRD-PARTY-ATTRIBUTIONS[-linux|-macos].txt")
    ap.add_argument("--check", action="store_true", help="compare with --out, do not write")
    ap.add_argument("--fetch", action="store_true", help="download missing SPDX texts into LICENSES/")
    a = ap.parse_args()
    global SHIPPED_SCOPES
    SHIPPED_SCOPES = SHIPPED_SCOPES_BY_PLATFORM[a.platform]
    if a.out is None:
        a.out = DEFAULT_OUT[a.platform]

    sbom_dir = Path(a.qt_dir) / "sbom"
    version = a.qt_version
    if not version:
        cands = sorted(sbom_dir.glob("qtbase-*.spdx.json"))
        if not cands:
            print(f"qt_attributions: no qtbase-*.spdx.json in {sbom_dir}", file=sys.stderr)
            return 2
        version = cands[0].name[len("qtbase-"):-len(".spdx.json")]

    text, ids, _ = generate(sbom_dir, version)
    rc = 0
    if a.check:
        old = a.out.read_text(encoding="utf-8") if a.out.is_file() else ""
        if old.replace("\r\n", "\n") != text:
            print(f"qt_attributions: {a.out} is stale for Qt {version}; run tools/qt_attributions.py", file=sys.stderr)
            rc = 1
    else:
        a.out.parent.mkdir(parents=True, exist_ok=True)
        a.out.write_text(text, encoding="utf-8", newline="\n")
        print(f"qt_attributions: wrote {a.out} (Qt {version}, {len(ids)} SPDX ids)")

    missing = sorted(i for i in ids if not (LICENSES_DIR / f"{i}.txt").is_file())
    for i in list(missing):
        if a.fetch:
            url = SPDX_URL.format(i)
            with urllib.request.urlopen(url, timeout=60) as r:   # noqa: S310 (fixed https host)
                body = r.read().decode("utf-8")
            (LICENSES_DIR / f"{i}.txt").write_text(body, encoding="utf-8", newline="\n")
            print(f"qt_attributions: fetched {i}")
            missing.remove(i)
    if missing:
        print("qt_attributions: no text in LICENSES/ for: " + ", ".join(missing), file=sys.stderr)
        rc = 1
    return rc


if __name__ == "__main__":
    sys.exit(main())
