#pragma once
// =============================================================================
//  toolbox/run_console_widget.hpp — console of one toolbox run: stdout and
//  stderr as they arrive (stderr in red), state line, Cancel button
// =============================================================================

#include "toolbox/toolbox_services.hpp"

#include <QPointer>
#include <QWidget>

class QLabel;
class QPlainTextEdit;
class QPushButton;

namespace gw::ui {

class RunConsoleWidget : public QWidget {
    Q_OBJECT
public:
    explicit RunConsoleWidget(QWidget* parent = nullptr);

    // Follows a runner: its output lines, (follow_finished) its finished()
    // signal, and Cancel calls runner->cancel(). The runner may be replaced
    // or destroyed.
    void attach(IRunner* runner, bool follow_finished = true);

    // Starts a new section ("Running kt3d…"); enables Cancel.
    void begin(const QString& title);
    void appendLine(const QString& line, bool isStderr);
    void finish(RunRecord::State state, const QString& summary = {});
    void clear();

    [[nodiscard]] bool isRunning() const noexcept { return running_; }
    [[nodiscard]] QString plainText() const;
    [[nodiscard]] int lineCount() const noexcept { return lines_; }
    [[nodiscard]] int stderrLineCount() const noexcept { return stderr_lines_; }
    [[nodiscard]] QString stateText() const;
    [[nodiscard]] QPushButton* cancelButton() const noexcept { return cancel_; }

signals:
    void cancelRequested();

private:
    QPlainTextEdit* text_ = nullptr;
    QLabel* state_ = nullptr;
    QPushButton* cancel_ = nullptr;
    QPointer<IRunner> runner_;
    QMetaObject::Connection out_conn_, fin_conn_;
    bool running_ = false;
    int lines_ = 0;
    int stderr_lines_ = 0;
};

}  // namespace gw::ui
