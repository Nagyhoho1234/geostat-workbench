#pragma once
// =============================================================================
//  self_test.hpp — GeostatWorkbench --self-test [project.gwproj]
// =============================================================================
//  Runs on the fully built main window (every menu and tool installed as in a
//  normal start): shows it, processes events, then checks the menus, the
//  registered services, the schemas directory, the Qt image/platform plugins,
//  a Qt Charts render and, when given, opening a project. Prints one line
//  ("GeostatWorkbench self-test: OK (...)" or "... FAILED: ...") on stdout
//  and returns the process exit code: 0 success, 1 a check failed (3: the
//  watchdog below stopped a step that blocked).
//  Works with QT_QPA_PLATFORM=offscreen (no display needed).
// =============================================================================

#include <QString>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace gw::ui {
class MainWindow;
}

namespace gw::workbench {

// Connects stdout/stderr to the parent console when the GUI executable (no
// console of its own) was started from one; a no-op when they are already
// redirected (pipes, files) or on other platforms.
void attach_parent_console();

// If a step blocks (a modal dialog, a deadlock, a hang while the window is
// destroyed), a watchdog thread prints the step and exits with code 3
// instead of hanging the caller. GW_SELF_TEST_TIMEOUT (seconds, default 90)
// sets the limit. Create it before the main window so that it also covers
// the window's destruction.
class Watchdog {
public:
    Watchdog();
    ~Watchdog();
    Watchdog(const Watchdog&) = delete;
    Watchdog& operator=(const Watchdog&) = delete;
    void step(const char* s) noexcept { step_.store(s); }

private:
    std::mutex m_;
    std::condition_variable cv_;
    bool done_ = false;
    std::atomic<const char*> step_{"build main window"};
    std::thread thread_;
};

[[nodiscard]] int run_self_test(gw::ui::MainWindow& window, const QString& project, Watchdog& watchdog);

}  // namespace gw::workbench
