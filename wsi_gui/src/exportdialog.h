#pragma once

#include <QDialog>
#include <QLineEdit>
#include <QComboBox>
#include <QSpinBox>
#include <QCheckBox>

namespace wsi { class StitchingCanvas; }

class ExportDialog : public QDialog {
    Q_OBJECT

public:
    ExportDialog(wsi::StitchingCanvas* canvas, QWidget* parent = nullptr);

private slots:
    void onBrowse();
    void onExport();

private:
    void setupUI();

    wsi::StitchingCanvas* canvas_;
    QLineEdit* pathEdit_;
    QComboBox* formatCombo_;
    QSpinBox* pyramidLevels_;
    QCheckBox* uploadToCloud_;
};
