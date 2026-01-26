#include "calibrationdialog.h"
#include <camera_acquisition.h>

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGroupBox>
#include <QFormLayout>
#include <QFileDialog>
#include <QMessageBox>
#include <QApplication>

CalibrationDialog::CalibrationDialog(wsi::CameraAcquisition* camera, QWidget* parent)
    : QDialog(parent)
    , camera_(camera)
{
    setWindowTitle("Flat-Field Calibration");
    setMinimumSize(700, 600);
    setupUI();

    // Start preview timer
    previewTimer_ = new QTimer(this);
    connect(previewTimer_, &QTimer::timeout, this, &CalibrationDialog::updatePreview);
    previewTimer_->start(100);  // 10 FPS preview

    updateStatus();
}

CalibrationDialog::~CalibrationDialog() {
    previewTimer_->stop();
}

void CalibrationDialog::setupUI() {
    auto* mainLayout = new QHBoxLayout(this);

    // Left side - preview
    auto* previewGroup = new QGroupBox("Camera Preview");
    auto* previewLayout = new QVBoxLayout(previewGroup);

    previewLabel_ = new QLabel();
    previewLabel_->setMinimumSize(400, 300);
    previewLabel_->setAlignment(Qt::AlignCenter);
    previewLabel_->setStyleSheet("background-color: #1a1a1a; border: 1px solid #333;");
    previewLayout->addWidget(previewLabel_);

    showCorrectedCheck_ = new QCheckBox("Show corrected preview");
    showCorrectedCheck_->setEnabled(false);
    connect(showCorrectedCheck_, &QCheckBox::toggled, this, &CalibrationDialog::onTogglePreview);
    previewLayout->addWidget(showCorrectedCheck_);

    mainLayout->addWidget(previewGroup, 2);

    // Right side - controls
    auto* controlWidget = new QWidget();
    auto* controlLayout = new QVBoxLayout(controlWidget);

    // Instructions
    auto* instrGroup = new QGroupBox("Instructions");
    auto* instrLayout = new QVBoxLayout(instrGroup);
    instructionLabel_ = new QLabel(
        "1. Point camera at uniform white/gray surface\n"
        "2. Ensure even illumination (no shadows)\n"
        "3. Capture 5-10 flat-field frames\n"
        "4. (Optional) Cover lens and capture dark frames\n"
        "5. Click 'Compute Calibration'\n"
        "6. Save calibration for future use"
    );
    instructionLabel_->setWordWrap(true);
    instrLayout->addWidget(instructionLabel_);
    controlLayout->addWidget(instrGroup);

    // Flat-field capture
    auto* flatGroup = new QGroupBox("Flat-Field Capture");
    auto* flatLayout = new QVBoxLayout(flatGroup);

    captureFlatBtn_ = new QPushButton("Capture Flat-Field Frame");
    captureFlatBtn_->setStyleSheet("background-color: #4CAF50; color: white; padding: 8px;");
    connect(captureFlatBtn_, &QPushButton::clicked, this, &CalibrationDialog::onCaptureFlatField);
    flatLayout->addWidget(captureFlatBtn_);

    flatFieldCountLabel_ = new QLabel("Frames captured: 0");
    flatLayout->addWidget(flatFieldCountLabel_);

    controlLayout->addWidget(flatGroup);

    // Dark-field capture
    auto* darkGroup = new QGroupBox("Dark-Field Capture (Optional)");
    auto* darkLayout = new QVBoxLayout(darkGroup);

    captureDarkBtn_ = new QPushButton("Capture Dark Frame");
    captureDarkBtn_->setStyleSheet("background-color: #333; color: white; padding: 8px;");
    connect(captureDarkBtn_, &QPushButton::clicked, this, &CalibrationDialog::onCaptureDarkField);
    darkLayout->addWidget(captureDarkBtn_);

    darkFieldCountLabel_ = new QLabel("Frames captured: 0");
    darkLayout->addWidget(darkFieldCountLabel_);

    controlLayout->addWidget(darkGroup);

    // Actions
    auto* actionGroup = new QGroupBox("Actions");
    auto* actionLayout = new QVBoxLayout(actionGroup);

    computeBtn_ = new QPushButton("Compute Calibration");
    computeBtn_->setStyleSheet("background-color: #2196F3; color: white; padding: 8px;");
    computeBtn_->setEnabled(false);
    connect(computeBtn_, &QPushButton::clicked, this, &CalibrationDialog::onComputeCalibration);
    actionLayout->addWidget(computeBtn_);

    auto* ioLayout = new QHBoxLayout();
    saveBtn_ = new QPushButton("Save...");
    saveBtn_->setEnabled(false);
    connect(saveBtn_, &QPushButton::clicked, this, &CalibrationDialog::onSaveCalibration);
    ioLayout->addWidget(saveBtn_);

    loadBtn_ = new QPushButton("Load...");
    connect(loadBtn_, &QPushButton::clicked, this, &CalibrationDialog::onLoadCalibration);
    ioLayout->addWidget(loadBtn_);

    actionLayout->addLayout(ioLayout);

    clearBtn_ = new QPushButton("Clear All Frames");
    connect(clearBtn_, &QPushButton::clicked, this, &CalibrationDialog::onClearFrames);
    actionLayout->addWidget(clearBtn_);

    controlLayout->addWidget(actionGroup);

    // Status
    auto* statusGroup = new QGroupBox("Status");
    auto* statusLayout = new QFormLayout(statusGroup);

    uniformityLabel_ = new QLabel("--");
    statusLayout->addRow("Uniformity Score:", uniformityLabel_);

    statusLabel_ = new QLabel("Ready");
    statusLayout->addRow("Status:", statusLabel_);

    progressBar_ = new QProgressBar();
    progressBar_->setVisible(false);
    statusLayout->addRow(progressBar_);

    controlLayout->addWidget(statusGroup);

    // Dialog buttons
    controlLayout->addStretch();

    auto* btnLayout = new QHBoxLayout();
    auto* cancelBtn = new QPushButton("Cancel");
    auto* applyBtn = new QPushButton("Apply && Close");
    applyBtn->setDefault(true);

    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
    connect(applyBtn, &QPushButton::clicked, [this]() {
        if (calibration_.isValid()) {
            emit calibrationCompleted(true);
            accept();
        } else {
            QMessageBox::information(this, "No Calibration",
                "No valid calibration computed. Click Cancel to exit or compute calibration first.");
        }
    });

    btnLayout->addStretch();
    btnLayout->addWidget(cancelBtn);
    btnLayout->addWidget(applyBtn);
    controlLayout->addLayout(btnLayout);

    mainLayout->addWidget(controlWidget, 1);
}

void CalibrationDialog::onCaptureFlatField() {
    if (!camera_ || !camera_->isCapturing()) {
        QMessageBox::warning(this, "Camera Error", "Camera is not connected or capturing.");
        return;
    }

    cv::Mat frame = camera_->getCurrentFrame();
    if (frame.empty()) {
        QMessageBox::warning(this, "Capture Error", "Failed to capture frame.");
        return;
    }

    calibration_.addFlatFieldFrame(frame);
    updateStatus();

    statusLabel_->setText("Flat-field frame captured");
}

void CalibrationDialog::onCaptureDarkField() {
    if (!camera_ || !camera_->isCapturing()) {
        QMessageBox::warning(this, "Camera Error", "Camera is not connected or capturing.");
        return;
    }

    cv::Mat frame = camera_->getCurrentFrame();
    if (frame.empty()) {
        QMessageBox::warning(this, "Capture Error", "Failed to capture frame.");
        return;
    }

    calibration_.addDarkFrame(frame);
    updateStatus();

    statusLabel_->setText("Dark frame captured");
}

void CalibrationDialog::onComputeCalibration() {
    statusLabel_->setText("Computing calibration...");
    progressBar_->setVisible(true);
    progressBar_->setRange(0, 0);  // Indeterminate
    QApplication::processEvents();

    bool success = calibration_.computeCalibration();

    progressBar_->setVisible(false);

    if (success) {
        statusLabel_->setText("Calibration computed successfully!");
        uniformityLabel_->setText(QString("%1%").arg(calibration_.getUniformityScore(), 0, 'f', 1));
        saveBtn_->setEnabled(true);
        showCorrectedCheck_->setEnabled(true);
        showCorrectedCheck_->setChecked(true);

        QMessageBox::information(this, "Success",
            QString("Calibration computed successfully!\n\nUniformity Score: %1%\n\n"
                    "Higher score = better illumination uniformity.")
            .arg(calibration_.getUniformityScore(), 0, 'f', 1));
    } else {
        statusLabel_->setText("Calibration failed!");
        QMessageBox::warning(this, "Error", "Failed to compute calibration. Try capturing more frames.");
    }
}

void CalibrationDialog::onSaveCalibration() {
    QString path = QFileDialog::getSaveFileName(this, "Save Calibration",
        "calibration.yml", "Calibration Files (*.yml *.yaml)");

    if (path.isEmpty()) return;

    if (calibration_.save(path.toStdString())) {
        statusLabel_->setText("Calibration saved");
        QMessageBox::information(this, "Saved", "Calibration saved to: " + path);
    } else {
        QMessageBox::warning(this, "Error", "Failed to save calibration.");
    }
}

void CalibrationDialog::onLoadCalibration() {
    QString path = QFileDialog::getOpenFileName(this, "Load Calibration",
        QString(), "Calibration Files (*.yml *.yaml)");

    if (path.isEmpty()) return;

    if (calibration_.load(path.toStdString())) {
        statusLabel_->setText("Calibration loaded");
        uniformityLabel_->setText(QString("%1%").arg(calibration_.getUniformityScore(), 0, 'f', 1));
        saveBtn_->setEnabled(true);
        showCorrectedCheck_->setEnabled(true);
        computeBtn_->setEnabled(false);

        QMessageBox::information(this, "Loaded",
            QString("Calibration loaded from: %1\n\nUniformity Score: %2%")
            .arg(path)
            .arg(calibration_.getUniformityScore(), 0, 'f', 1));
    } else {
        QMessageBox::warning(this, "Error", "Failed to load calibration from: " + path);
    }
}

void CalibrationDialog::onClearFrames() {
    calibration_.clearFrames();
    updateStatus();
    statusLabel_->setText("All frames cleared");
    showCorrectedCheck_->setChecked(false);
    showCorrectedCheck_->setEnabled(false);
}

void CalibrationDialog::onTogglePreview(bool enabled) {
    showCorrected_ = enabled;
}

void CalibrationDialog::updatePreview() {
    if (!camera_ || !camera_->isCapturing()) {
        previewLabel_->setText("Camera not connected");
        return;
    }

    cv::Mat frame = camera_->getCurrentFrame();
    if (frame.empty()) {
        return;
    }

    // Apply calibration if enabled
    if (showCorrected_ && calibration_.isValid()) {
        frame = calibration_.apply(frame);
    }

    // Convert to QImage and display
    QImage qimg = matToQImage(frame);
    if (!qimg.isNull()) {
        QPixmap pixmap = QPixmap::fromImage(qimg);
        previewLabel_->setPixmap(pixmap.scaled(previewLabel_->size(),
            Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }
}

void CalibrationDialog::updateStatus() {
    int flatCount = calibration_.getFlatFieldFrameCount();
    int darkCount = calibration_.getDarkFrameCount();

    flatFieldCountLabel_->setText(QString("Frames captured: %1").arg(flatCount));
    darkFieldCountLabel_->setText(QString("Frames captured: %1").arg(darkCount));

    computeBtn_->setEnabled(flatCount >= 1);
}

QImage CalibrationDialog::matToQImage(const cv::Mat& mat) {
    if (mat.empty()) return QImage();

    cv::Mat rgb;
    if (mat.channels() == 3) {
        cv::cvtColor(mat, rgb, cv::COLOR_BGR2RGB);
    } else if (mat.channels() == 1) {
        cv::cvtColor(mat, rgb, cv::COLOR_GRAY2RGB);
    } else {
        return QImage();
    }

    return QImage(rgb.data, rgb.cols, rgb.rows,
        static_cast<int>(rgb.step), QImage::Format_RGB888).copy();
}
