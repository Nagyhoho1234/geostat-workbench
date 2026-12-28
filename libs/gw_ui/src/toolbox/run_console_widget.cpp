#include "toolbox/run_console_widget.hpp"

#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace gw::ui {

RunConsoleWidget::RunConsoleWidget(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* bar = new QHBoxLayout();
    state_ = new QLabel(tr("Idle"), this);
    cancel_ = new QPushButton(tr("Cancel"), this);
    cancel_->setEnabled(false);
    bar->addWidget(state_, 1);
    bar->addWidget(cancel_);
    layout->addLayout(bar);
    text_ = new QPlainTextEdit(this);
    text_->setReadOnly(true);
    text_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    text_->setMaximumBlockCount(20000);
    layout->addWidget(text_, 1);

    connect(cancel_, &QPushButton::clicked, this, [this] {
        cancel_->setEnabled(false);
        state_->setText(tr("Cancelling…"));
        emit cancelRequested();
        if (runner_) runner_->cancel();
    });
}

void RunConsoleWidget::attach(IRunner* runner, bool follow_finished) {
    disconnect(out_conn_);
    disconnect(fin_conn_);
    runner_ = runner;
    if (!runner) return;
    out_conn_ = connect(runner, &IRunner::outputLine, this, &RunConsoleWidget::appendLine);
    if (!follow_finished) return;
    fin_conn_ = connect(runner, &IRunner::finished, this,
                        [this](ObjectId, RunRecord::State s) { finish(s); });
}

void RunConsoleWidget::begin(const QString& title) {
    if (lines_ > 0) text_->appendPlainText(QString());
    text_->appendHtml(QStringLiteral("<b>%1</b>").arg(title.toHtmlEscaped()));
    running_ = true;
    cancel_->setEnabled(true);
    state_->setText(tr("Running"));
}

void RunConsoleWidget::appendLine(const QString& line, bool isStderr) {
    ++lines_;
    if (isStderr) {
        ++stderr_lines_;
        text_->appendHtml(QStringLiteral("<span style='color:#b00020; white-space:pre'>%1</span>")
                              .arg(line.toHtmlEscaped()));
    } else {
        text_->appendPlainText(line);
    }
}

void RunConsoleWidget::finish(RunRecord::State state, const QString& summary) {
    running_ = false;
    cancel_->setEnabled(false);
    const QString name = QString::fromUtf8(run_state_name(state).data(),
                                           static_cast<qsizetype>(run_state_name(state).size()));
    QString text = tr("Finished: %1").arg(name);
    if (!summary.isEmpty()) text += QStringLiteral(" — ") + summary;
    state_->setText(text);
    text_->appendHtml(QStringLiteral("<i>%1</i>").arg(text.toHtmlEscaped()));
}

void RunConsoleWidget::clear() {
    text_->clear();
    lines_ = stderr_lines_ = 0;
    if (!running_) state_->setText(tr("Idle"));
}

QString RunConsoleWidget::plainText() const { return text_->toPlainText(); }
QString RunConsoleWidget::stateText() const { return state_->text(); }

}  // namespace gw::ui
