#pragma once

#include <QDialog>
#include <QLineEdit>
#include <QComboBox>
#include <QSpinBox>
#include <QCheckBox>

namespace wsi { class StitchingCanvas; class TilePyramid; }

class ExportDialog : public QDialog {
    Q_OBJECT

public:
    // New pipeline constructor (TilePyramid-based)
    ExportDialog(wsi::TilePyramid* pyramid, QWidget* parent = nullptr);
    // Legacy constructor (StitchingCanvas-based)
    ExportDialog(wsi::StitchingCanvas* canvas, QWidget* parent = nullptr);

private slots:
    void onBrowse();
    void onExport();

private:
    void setupUI();

    wsi::StitchingCanvas* canvas_ = nullptr;
    wsi::TilePyramid* pyramid_ = nullptr;
    QLineEdit* pathEdit_;
    QComboBox* formatCombo_;
    QSpinBox* pyramidLevels_;
    QCheckBox* uploadToCloud_;
};
