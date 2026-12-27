#pragma once
#include <QWidget>
#include <QStringList>
#include <optional>
#include "data/GeoEasData.h"

class QPushButton;
class QLabel;
class QTableWidget;
class QComboBox;
class QVBoxLayout;
class QGridLayout;

// A dock-friendly widget that owns the "load a Geo-EAS data file, preview
// it, pick which column(s) feed a chart" workflow (see the
// feature-mainwindow-chart-integration task brief, Part 1). MainWindow
// hosts one of these in a QDockWidget; the chart-picker logic in
// MainWindow reads back the currently-loaded GeoEasData and the
// currently-selected column indices when the user asks to plot.
//
// Up to 3 labeled QComboBoxes (populated from data.variableNames) let the
// user pick column roles. MainWindow's chart dispatch calls
// configureColumnPickers() with 1-3 role labels appropriate to the chosen
// chart type (e.g. {"Column"} for Histogram, {"X","Y"} for Scatter,
// {"X","Y","Value"} for LocationMap) so only the relevant combos are
// shown/enabled, without this widget needing to know anything about chart
// types itself.
class DataPreviewWidget : public QWidget {
    Q_OBJECT
public:
    explicit DataPreviewWidget(QWidget *parent = nullptr);

    // Parses `path` as a Geo-EAS file (parseGeoEasFile) and, on success,
    // populates the preview table/column combos and emits dataLoaded(). On
    // failure, reports the error via QMessageBox::warning (matching this
    // project's existing error-reporting style, e.g.
    // ParameterFormWidget/MainWindow's writeParFile/readParFile handling)
    // and leaves any previously-loaded data untouched. Public (not just
    // the "Load Data File..." button's private slot) so callers/tests can
    // drive it directly without a real QFileDialog.
    void loadFile(const QString &path);

    bool hasData() const { return m_data.has_value(); }
    // Precondition: hasData(). Returns the most recently loaded data.
    const GeoEasData &data() const { return *m_data; }

    // Index into data().variableNames selected by column combo N (1-based
    // to match the 3 physical combos), or -1 if there's no data loaded or
    // that combo is currently disabled/empty.
    int selectedColumn1() const;
    int selectedColumn2() const;
    int selectedColumn3() const;

    // Shows and relabels the first labels.size() column combos (1..3),
    // hides the rest. Called by MainWindow before reading back selections,
    // once per chart-type pick, so e.g. a 2-column chart only presents
    // "X"/"Y" while a 1-column chart only presents "Column".
    void configureColumnPickers(const QStringList &labels);

    // Sets the directory the "Load Data File..." button's QFileDialog opens
    // in (empty = Qt's own default, e.g. the last directory the OS's common
    // dialog remembers). MainWindow calls this with
    // AppConfig::recentWorkingDirectories' most-recent entry so the dialog
    // starts near the user's actual working data instead of wherever the OS
    // last left it -- see feature-appconfig-wiring.md item 4.
    void setDefaultDialogDirectory(const QString &dir) { m_defaultDialogDirectory = dir; }

signals:
    // Emitted after a successful loadFile().
    void dataLoaded();

private:
    void onLoadButtonClicked();
    void populateTable();
    void populateColumnCombos();
    int selectedColumnAt(int index) const; // index is 0-based into m_columnCombos

    QPushButton *m_loadButton;
    QLabel *m_titleLabel;
    QTableWidget *m_table;
    static constexpr int kMaxColumnPickers = 3;
    QLabel *m_columnLabels[kMaxColumnPickers];
    QComboBox *m_columnCombos[kMaxColumnPickers];
    // Tracked separately from QWidget::isVisible(): a widget/window that's
    // never actually shown (headless tests, or MainWindow constructed but
    // not exec()'d) reports isVisible() == false for every child regardless
    // of setVisible() calls, which would make selectedColumnAt() unusable
    // off-screen. This flag is set purely by configureColumnPickers().
    bool m_columnActive[kMaxColumnPickers];
    QGridLayout *m_pickersLayout;
    QString m_defaultDialogDirectory;

    std::optional<GeoEasData> m_data;
};
