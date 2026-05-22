#include "exportdialog.h"
#include <stitching_canvas.h>
#include <tile_pyramid.h>
#include <ome_tiff_writer.h>

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QGroupBox>
#include <QPushButton>
#include <QFileDialog>
#include <QMessageBox>
#include <QImageWriter>
#include <QStandardPaths>
#include <QDir>
#include <QDateTime>
#include <opencv2/imgcodecs.hpp>

ExportDialog::ExportDialog(wsi::TilePyramid* pyramid, QWidget* parent)
    : QDialog(parent), pyramid_(pyramid)
{
    setWindowTitle("Export Image");
    setMinimumWidth(400);
    setupUI();
}

ExportDialog::ExportDialog(wsi::StitchingCanvas* canvas, QWidget* parent)
    : QDialog(parent), canvas_(canvas)
{
    setWindowTitle("Export Image");
    setMinimumWidth(400);
    setupUI();
}

void ExportDialog::setupUI() {
    auto* layout = new QVBoxLayout(this);

    // Output settings
    auto* outputGroup = new QGroupBox("Output");
    auto* outputLayout = new QFormLayout(outputGroup);

    auto* pathRow = new QHBoxLayout();
    pathEdit_ = new QLineEdit();

    // Set default export directory only (user chooses filename and format)
    // QString defaultDir = "D:/Backup/DELL/ABT/PathoCam/wsi_core/test";
    QString defaultDir = "C:/Newfolder/congty/ABTScanner/PathoCam/wsi_core/test";

    
    QDir dir(defaultDir);
    if (!dir.exists()) {
        dir.mkpath(".");
    }
    pathEdit_->setText(defaultDir + "/");
    pathEdit_->setPlaceholderText("Choose output path via Browse...");

    auto* browseBtn = new QPushButton("Browse...");
    pathRow->addWidget(pathEdit_, 1);
    pathRow->addWidget(browseBtn);
    outputLayout->addRow("Path:", pathRow);

    formatCombo_ = new QComboBox();
    formatCombo_->addItem("BigTIFF (.tiff) - Recommended for WSI");
    formatCombo_->addItem("PNG (.png) - Lossless, web compatible");
    formatCombo_->addItem("JPEG (.jpg) - Smaller file size");
    formatCombo_->addItem("OME-TIFF (.ome.tiff) - Scientific format");
    formatCombo_->addItem("SVS - Aperio (.svs) - Pathology viewers");
    outputLayout->addRow("Format:", formatCombo_);

    objectiveCombo_ = new QComboBox();
    objectiveCombo_->addItem("4x  — 2.50 µm/px",  QVariant::fromValue(4));
    objectiveCombo_->addItem("10x — 1.00 µm/px",  QVariant::fromValue(10));
    objectiveCombo_->addItem("40x — 0.25 µm/px",  QVariant::fromValue(40));
    objectiveCombo_->addItem("100x — 0.10 µm/px", QVariant::fromValue(100));
    objectiveCombo_->setCurrentIndex(1);  // default: 10x
    outputLayout->addRow("Objective:", objectiveCombo_);

    pyramidLevels_ = new QSpinBox();
    pyramidLevels_->setRange(1, 10);
    pyramidLevels_->setValue(4);
    outputLayout->addRow("Pyramid Levels:", pyramidLevels_);

    layout->addWidget(outputGroup);

    // Cloud upload
    auto* cloudGroup = new QGroupBox("Cloud Upload");
    auto* cloudLayout = new QVBoxLayout(cloudGroup);

    uploadToCloud_ = new QCheckBox("Upload to AWS S3 after export");
    cloudLayout->addWidget(uploadToCloud_);

    layout->addWidget(cloudGroup);

    // Buttons
    auto* btnRow = new QHBoxLayout();
    auto* cancelBtn = new QPushButton("Cancel");
    auto* exportBtn = new QPushButton("Export");
    exportBtn->setDefault(true);
    btnRow->addStretch();
    btnRow->addWidget(cancelBtn);
    btnRow->addWidget(exportBtn);
    layout->addLayout(btnRow);

    // Connections
    connect(browseBtn, &QPushButton::clicked, this, &ExportDialog::onBrowse);
    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
    connect(exportBtn, &QPushButton::clicked, this, &ExportDialog::onExport);
}

wsi::OmeMetadata ExportDialog::buildMetadata() const {
    wsi::OmeMetadata meta;
    int mag = objectiveCombo_->currentData().toInt();

    double pixSize = 0.25 * (40.0 / mag);  // calibrated from 40x baseline

    meta.magnification  = mag;
    meta.objectiveLens  = std::to_string(mag) + "x";
    meta.pixelSizeX     = pixSize;
    meta.pixelSizeY     = pixSize;

    switch (mag) {
        case 4:   meta.numericalAperture = 0.10; break;
        case 10:  meta.numericalAperture = 0.25; break;
        case 40:  meta.numericalAperture = 0.65; break;
        case 100: meta.numericalAperture = 1.25; break;
        default:  meta.numericalAperture = 0.25; break;
    }

    return meta;
}

void ExportDialog::onBrowse() {
    QString filter;
    switch (formatCombo_->currentIndex()) {
        case 0: filter = "BigTIFF (*.tiff)"; break;
        case 1: filter = "PNG Image (*.png)"; break;
        case 2: filter = "JPEG Image (*.jpg *.jpeg)"; break;
        case 3: filter = "OME-TIFF (*.ome.tiff)"; break;
        case 4: filter = "SVS Files (*.svs)"; break;
        default: filter = "All Files (*)"; break;
    }

    QString path = QFileDialog::getSaveFileName(this, "Export As",
        pathEdit_->text().isEmpty() ? "D:/Backup/DELL/ABT/PathoCam/wsi_core/test" : pathEdit_->text(),
        filter);
    if (!path.isEmpty()) {
        pathEdit_->setText(path);
    }
}

void ExportDialog::onExport() {
    if (pathEdit_->text().isEmpty()) {
        QMessageBox::warning(this, "Export", "Please specify an output path.");
        return;
    }

    bool success = false;
    QString path = pathEdit_->text();

    // Auto-add extension if not present
    QString expectedExt;
    switch (formatCombo_->currentIndex()) {
        case 0: expectedExt = ".tiff"; break;
        case 1: expectedExt = ".png"; break;
        case 2: expectedExt = ".jpg"; break;
        case 3: expectedExt = ".ome.tiff"; break;
        case 4: expectedExt = ".svs"; break;
        default: expectedExt = ".tiff"; break;
    }

    if (!path.toLower().endsWith(expectedExt) &&
        !(formatCombo_->currentIndex() == 2 && path.toLower().endsWith(".jpeg"))) {
        path += expectedExt;
        pathEdit_->setText(path);
    }

    // Ensure output directory exists
    QDir outDir = QFileInfo(path).absoluteDir();
    if (!outDir.exists()) {
        outDir.mkpath(".");
    }

    std::string outputPath = path.toStdString();
    int levels = pyramidLevels_->value();
    wsi::OmeMetadata meta = buildMetadata();

    if (pyramid_) {
        switch (formatCombo_->currentIndex()) {
            case 0:  // BigTIFF
            case 3:  // OME-TIFF
                success = wsi::writeOmeTiffFromPyramid(outputPath, *pyramid_, meta, levels);
                break;
            case 1:  // PNG
            case 2:  // JPEG
            {
                cv::Mat image = wsi::exportPyramidToMat(*pyramid_);
                if (!image.empty()) {
                    std::vector<int> params;
                    if (formatCombo_->currentIndex() == 2) {
                        params.push_back(cv::IMWRITE_JPEG_QUALITY);
                        params.push_back(95);
                    } else {
                        params.push_back(cv::IMWRITE_PNG_COMPRESSION);
                        params.push_back(6);
                    }
                    success = cv::imwrite(outputPath, image, params);
                }
                break;
            }
            case 4:  // SVS
                success = wsi::writeSvsFromPyramid(outputPath, *pyramid_, meta, levels);
                break;
            default:
                success = wsi::writeOmeTiffFromPyramid(outputPath, *pyramid_, meta, levels);
                break;
        }
    } else if (canvas_) {
        switch (formatCombo_->currentIndex()) {
            case 0:  // BigTIFF
            case 3:  // OME-TIFF
                success = wsi::writeOmeTiff(outputPath, *canvas_, meta, levels);
                break;
            case 1:  // PNG
            case 2:  // JPEG
            {
                cv::Mat image = canvas_->exportLevel(0);
                if (!image.empty()) {
                    std::vector<int> params;
                    if (formatCombo_->currentIndex() == 2) {
                        params.push_back(cv::IMWRITE_JPEG_QUALITY);
                        params.push_back(95);
                    } else {
                        params.push_back(cv::IMWRITE_PNG_COMPRESSION);
                        params.push_back(6);
                    }
                    success = cv::imwrite(outputPath, image, params);
                }
                break;
            }
            case 4:  // SVS
                success = wsi::writeSvs(outputPath, *canvas_, meta, levels);
                break;
            default:
                success = wsi::writeOmeTiff(outputPath, *canvas_, meta, levels);
                break;
        }
    } else {
        QMessageBox::critical(this, "Export", "No image data available to export.");
        return;
    }

    if (success) {
        QMessageBox::information(this, "Export",
            QString("Export completed successfully.\n\nFile: %1").arg(path));
        accept();
    } else {
        QMessageBox::critical(this, "Export", "Export failed. Check console for details.");
    }
}
