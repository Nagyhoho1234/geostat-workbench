// GeostatWorkbench --self-test (see self_test.hpp).
#include "self_test.hpp"

#include "gw/engines/services.hpp"
#include "gw/gslib/operation.hpp"
#include "gw/model/project.hpp"
#include "gw/ui/shell/main_window.hpp"
#include "gw/ui/shell/session.hpp"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImageReader>
#include <QMenu>
#include <QMenuBar>
#include <QPixmap>
#include <QStringList>

#if __has_include(<QtCharts/QChartView>)
#include <QtCharts/QChart>
#include <QtCharts/QChartView>
#include <QtCharts/QLineSeries>
#define GW_SELF_TEST_CHARTS 1
#endif

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <system_error>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#elif !defined(_WIN32) && __has_include(<link.h>)
#include <link.h>
#define GW_HAVE_DL_ITERATE_PHDR 1
#endif

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#endif

namespace gw::workbench {

void attach_parent_console() {
#ifdef _WIN32
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out != nullptr && out != INVALID_HANDLE_VALUE) return;   // redirected already
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) return;
    FILE* f = nullptr;
    (void)freopen_s(&f, "CONOUT$", "w", stdout);
    (void)freopen_s(&f, "CONOUT$", "w", stderr);
#endif
}

Watchdog::Watchdog() {
    bool ok = false;
    const int env = qEnvironmentVariableIntValue("GW_SELF_TEST_TIMEOUT", &ok);
    const auto limit = std::chrono::seconds(ok && env > 0 ? env : 90);
    thread_ = std::thread([this, limit] {
        std::unique_lock lock(m_);
        if (!cv_.wait_for(lock, limit, [this] { return done_; })) {
            std::fprintf(stdout, "GeostatWorkbench self-test: FAILED: timed out during '%s'\n", step_.load());
            std::fflush(stdout);
            std::_Exit(3);
        }
    });
}

Watchdog::~Watchdog() {
    {
        std::lock_guard lock(m_);
        done_ = true;
    }
    cv_.notify_all();
    thread_.join();
}

namespace {

void process_events_for(int ms) {
    QElapsedTimer t;
    t.start();
    do {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    } while (t.elapsed() < ms);
}

// GW_SELF_TEST_MODULES=<file>: the full path of every DLL (shared object on
// Linux, Mach-O image on macOS) loaded by the process, one per line
// (tools/package_smoke.ps1 and tools/package_smoke.sh check where they come from).
bool write_loaded_modules(const QString& file) {
#ifdef _WIN32
    HMODULE mods[1024];
    DWORD needed = 0;
    if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &needed)) return false;
    FILE* f = nullptr;
    if (_wfopen_s(&f, reinterpret_cast<const wchar_t*>(file.utf16()), L"w") != 0 || !f) return false;
    const DWORD n = (std::min<DWORD>)(needed / sizeof(HMODULE), 1024);
    for (DWORD i = 0; i < n; ++i) {
        wchar_t path[MAX_PATH * 4];
        if (GetModuleFileNameW(mods[i], path, MAX_PATH * 4))
            std::fprintf(f, "%s\n", QString::fromWCharArray(path).toUtf8().constData());
    }
    std::fclose(f);
    return true;
#elif defined(GW_HAVE_DL_ITERATE_PHDR)
    FILE* f = std::fopen(QFile::encodeName(file).constData(), "w");
    if (!f) return false;
    dl_iterate_phdr(
        [](dl_phdr_info* info, std::size_t, void* out) -> int {
            // The executable and the vDSO have no (or a non-path) name.
            if (info->dlpi_name && info->dlpi_name[0] == '/')
                std::fprintf(static_cast<FILE*>(out), "%s\n", info->dlpi_name);
            return 0;
        },
        f);
    std::fclose(f);
    return true;
#elif defined(__APPLE__)
    FILE* f = std::fopen(QFile::encodeName(file).constData(), "w");
    if (!f) return false;
    // Image 0 is the executable; system libraries in the shared cache are listed
    // with their /usr/lib or /System path.
    const std::uint32_t n = _dyld_image_count();
    for (std::uint32_t i = 1; i < n; ++i) {
        if (const char* name = _dyld_get_image_name(i); name && name[0] == '/')
            std::fprintf(f, "%s\n", name);
    }
    std::fclose(f);
    return true;
#else
    (void)file;
    return true;
#endif
}

QStringList menu_titles(const gw::ui::MainWindow& w) {
    QStringList out;
    for (QAction* a : w.menuBar()->actions())
        if (a->menu()) out << a->text().remove(QLatin1Char('&'));
    return out;
}

}  // namespace

int run_self_test(gw::ui::MainWindow& window, const QString& project, Watchdog& watchdog) {
    QStringList ok, failed;
    watchdog.step("show main window");
    window.setInteractive(false);   // no modal dialog can block the test
    window.show();
    process_events_for(300);

    // 1. main window with the Analysis and Data tools installed
    const QStringList menus = menu_titles(window);
    for (const char* m : {"File", "Analysis", "Data"})
        if (!menus.contains(QLatin1String(m))) failed << QStringLiteral("menu '%1' missing").arg(QLatin1String(m));
    ok << QStringLiteral("%1 menus").arg(menus.size());

    watchdog.step("services");
    // 2. services (same registration as gwb)
    std::size_t nservices = 0;
    if (auto* s = window.session()) {
        using K = gw::engines::ServiceKind;
        for (K k : {K::ExperimentalEngine, K::VariogramMapEngine, K::VariogramFitter, K::Declusterer, K::Transform,
                    K::Estimator, K::Simulator, K::Operation})
            nservices += s->services().list(k).size();
    }
    if (nservices == 0) failed << QStringLiteral("no services registered");
    ok << QStringLiteral("%1 services").arg(nservices);

    watchdog.step("schemas");
    // 3. operation schemas
    const std::filesystem::path schemas = gw::gslib::default_schemas_dir();
    std::error_code ec;
    if (!std::filesystem::is_directory(schemas, ec)) {
        failed << QStringLiteral("schemas directory not found (%1)").arg(QString::fromStdWString(schemas.wstring()));
    } else {
        const auto files = gw::gslib::list_operation_files(schemas);
        int bad = 0;
        for (const auto& f : files)
            if (!gw::gslib::load_operation(f)) ++bad;
        if (files.empty()) failed << QStringLiteral("no schemas in %1").arg(QString::fromStdWString(schemas.wstring()));
        if (bad) failed << QStringLiteral("%1 schemas do not load").arg(bad);
        ok << QStringLiteral("%1 schemas").arg(files.size());
    }

    watchdog.step("GSLIB directory");
    // 4. GSLIB executables (reported; a build tree may have none)
    const std::filesystem::path gslib = gw::gslib::default_gslib_bin_dir();
    if (!gslib.empty() && std::filesystem::is_directory(gslib, ec)) {
        const int n = static_cast<int>(gw::gslib::count_gslib_programs(gslib));   // N-76: not only *.exe
        ok << QStringLiteral("GSLIB %1 programs").arg(n);
    } else {
        ok << QStringLiteral("no GSLIB directory");
    }

    watchdog.step("Qt plugins");
    // 5. Qt plugins: platform and the SVG image format
    const QString platform = QGuiApplication::platformName();
    if (platform.isEmpty()) failed << QStringLiteral("no platform plugin");
    if (!QImageReader::supportedImageFormats().contains("svg")) failed << QStringLiteral("SVG image plugin missing");
    ok << QStringLiteral("Qt %1 %2").arg(QLatin1String(qVersion()), platform);

    watchdog.step("Qt Charts render");
    // 6. Qt Charts render
#ifdef GW_SELF_TEST_CHARTS
    {
        auto* series = new QLineSeries;
        series->append(0, 0);
        series->append(1, 1);
        auto* chart = new QChart;
        chart->addSeries(series);
        chart->createDefaultAxes();
        QChartView view(chart);
        view.resize(200, 150);
        const QPixmap pm = view.grab();
        if (pm.isNull()) failed << QStringLiteral("Qt Charts render failed");
        else ok << QStringLiteral("charts");
    }
#endif

    watchdog.step("open project");
    // 7. project
    if (!project.isEmpty()) {
        if (!window.openProject(project)) {
            failed << QStringLiteral("cannot open project %1").arg(project);
        } else {
            process_events_for(200);
            ok << QStringLiteral("project %1: %2 objects")
                      .arg(QFileInfo(project).fileName())
                      .arg(window.session()->project().list_all().size());
        }
    }

    watchdog.step("module list");
    const QString modules = qEnvironmentVariable("GW_SELF_TEST_MODULES");
    if (!modules.isEmpty() && !write_loaded_modules(modules))
        failed << QStringLiteral("cannot write the module list to %1").arg(modules);

    watchdog.step("close main window");
    window.close();
    process_events_for(50);

    const QByteArray line = failed.isEmpty()
                                ? QStringLiteral("GeostatWorkbench self-test: OK (%1)").arg(ok.join(QStringLiteral(", "))).toUtf8()
                                : QStringLiteral("GeostatWorkbench self-test: FAILED: %1 (%2)")
                                      .arg(failed.join(QStringLiteral("; ")), ok.join(QStringLiteral(", ")))
                                      .toUtf8();
    std::fprintf(stdout, "%s\n", line.constData());
    std::fflush(stdout);
    return failed.isEmpty() ? 0 : 1;
}

}  // namespace gw::workbench
