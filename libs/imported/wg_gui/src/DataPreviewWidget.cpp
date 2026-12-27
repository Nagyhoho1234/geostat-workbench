#include "DataPreviewWidget.h"

#include <QVBoxLayout>
#include <QGridLayout>
#include <QPushButton>
#include <QLabel>
#include <QTableWidget>
#include <QComboBox>
#include <QFileDialog>
#include <QMessageBox>

DataPreviewWidget::DataPreviewWidget(QWidget *parent) : QWidget(parent) {
    auto *outerLayout = new QVBoxLayout(this);

    m_loadButton = new QPushButton("Load Data File...", this);
    outerLayout->addWidget(m_loadButton);
    connect(m_loadButton, &QPushButton::clicked, this, &DataPreviewWidget::onLoadButtonClicked);

    m_titleLabel = new QLabel("No data loaded", this);
    outerLayout->addWidget(m_titleLabel);

    m_table = new QTableWidget(this);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    outerLayout->addWidget(m_table, /*stretch=*/1);

    m_pickersLayout = new QGridLayout();
    outerLayout->addLayout(m_pickersLayout);
    static const char *kDefaultLabels[kMaxColumnPickers] = {"Column 1", "Column 2", "Column 3"};
    for (int i = 0; i < kMaxColumnPickers; ++i) {
        m_columnLabels[i] = new QLabel(kDefaultLabels[i], this);
        m_columnCombos[i] = new QComboBox(this);
        m_pickersLayout->addWidget(m_columnLabels[i], i, 0);
        m_pickersLayout->addWidget(m_columnCombos[i], i, 1);
        m_columnLabels[i]->setVisible(false);
        m_columnCombos[i]->setVisible(false);
        m_columnActive[i] = false;
    }
}

void DataPreviewWidget::onLoadButtonClicked() {
    QString path = QFileDialog::getOpenFileName(this, "Open Geo-EAS Data File", m_defaultDialogDirectory);
    if (path.isEmpty())
        return;
    loadFile(path);
}

void DataPreviewWidget::loadFile(const QString &path) {
    QString error;
    auto parsed = parseGeoEasFile(path, &error);
    if (!parsed.has_value()) {
        QMessageBox::warning(this, "Failed to load data file", error);
        return;
    }

    m_data = *parsed;
    populateTable();
    populateColumnCombos();
    emit dataLoaded();
}

void DataPreviewWidget::populateTable() {
    if (!m_data.has_value())
        return;

    m_titleLabel->setText(QString("%1  (%2 variables, %3 rows)")
                               .arg(m_data->title)
                               .arg(m_data->variableNames.size())
                               .arg(m_data->rows.size()));

    m_table->clear();
    m_table->setColumnCount(m_data->variableNames.size());
    m_table->setHorizontalHeaderLabels(m_data->variableNames);
    m_table->setRowCount(m_data->rows.size());
    for (int r = 0; r < m_data->rows.size(); ++r) {
        const QVector<double> &row = m_data->rows[r];
        for (int c = 0; c < row.size(); ++c) {
            auto *item = new QTableWidgetItem(QString::number(row[c]));
            m_table->setItem(r, c, item);
        }
    }
}

void DataPreviewWidget::populateColumnCombos() {
    if (!m_data.has_value())
        return;
    for (int i = 0; i < kMaxColumnPickers; ++i) {
        m_columnCombos[i]->clear();
        m_columnCombos[i]->addItems(m_data->variableNames);
        // A sensible default so a chart requiring multiple distinct
        // columns (e.g. Scatter's X/Y) doesn't start with every combo
        // pointing at column 0; showError() in the chart views still
        // handles an out-of-range/duplicate selection gracefully.
        int defaultIndex = qMin(i, m_data->variableNames.size() - 1);
        if (defaultIndex >= 0)
            m_columnCombos[i]->setCurrentIndex(defaultIndex);
    }
}

void DataPreviewWidget::configureColumnPickers(const QStringList &labels) {
    for (int i = 0; i < kMaxColumnPickers; ++i) {
        bool active = i < labels.size();
        m_columnLabels[i]->setVisible(active);
        m_columnCombos[i]->setVisible(active);
        m_columnCombos[i]->setEnabled(active);
        m_columnActive[i] = active;
        if (active)
            m_columnLabels[i]->setText(labels[i]);
    }
}

int DataPreviewWidget::selectedColumnAt(int index) const {
    if (!m_data.has_value() || !m_columnActive[index])
        return -1;
    return m_columnCombos[index]->currentIndex();
}

int DataPreviewWidget::selectedColumn1() const { return selectedColumnAt(0); }
int DataPreviewWidget::selectedColumn2() const { return selectedColumnAt(1); }
int DataPreviewWidget::selectedColumn3() const { return selectedColumnAt(2); }
