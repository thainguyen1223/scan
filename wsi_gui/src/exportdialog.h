#pragma once

#include <QtWidgets/QDialog>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QCheckBox>
#include <ome_tiff_writer.h>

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
    QComboBox* objectiveCombo_;
    QSpinBox* pyramidLevels_;
    QCheckBox* uploadToCloud_;

    // Build OmeMetadata from current UI selections
    wsi::OmeMetadata buildMetadata() const;
};
