#include "acquisitionpanel.h"
#include <camera_acquisition.h>
#include <stitching_canvas.h>
#include <manual_stitcher.h>
#include <preprocess.h>

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGroupBox>
#include <QFormLayout>
#include <QApplication>
#include <QImage>
#include <opencv2/imgproc.hpp>

// StitchWorker implementation
StitchWorker::StitchWorker(wsi::CameraAcquisition* camera, wsi::ManualStitcher* stitcher)
    : camera_(camera), stitcher_(stitcher) {}

void StitchWorker::start() {
    running_ = true;
    stitcher_->startSession();
    frameSkipCounter_ = 0;

    // Create timer for frame processing
    // Use 50ms interval (~20fps) for better performance with USB2.0 cameras
    timer_ = new QTimer(this);
    connect(timer_, &QTimer::timeout, this, &StitchWorker::processFrame);
    timer_->start(50);  // ~20 fps - better for USB2.0 bandwidth
}

void StitchWorker::stop() {
    running_ = false;
    if (timer_) {
        timer_->stop();
        delete timer_;
        timer_ = nullptr;
    }
    stitcher_->stopSession();
    emit finished();
}

void StitchWorker::processFrame() {
    if (!running_ || !camera_ || !stitcher_) return;

    cv::Mat frame;
    if (!camera_->grabFrame(frame) || frame.empty()) {
        return;
    }

    // Apply flat-field calibration if available
    cv::Mat processedFrame = frame;
    if (calibration_ && calibration_->isValid()) {
        processedFrame = calibration_->apply(frame);
    }

    // Convert frame to QImage for live preview (every frame)
    cv::Mat rgb;
    cv::cvtColor(processedFrame, rgb, cv::COLOR_BGR2RGB);
    QImage liveImg(rgb.data, rgb.cols, rgb.rows, rgb.step, QImage::Format_RGB888);
    QImage liveFrame = liveImg.copy();  // Deep copy

    // Process frame through stitcher
    wsi::StitchResult result = stitcher_->processFrame(processedFrame);

    // Transform global position to preview coordinates for display
    // Use scale=1.0 since we use full resolution preview (no downsampling)
    cv::Point2d previewPos = stitcher_->globalToPreviewPosition(result.globalPosition, 1.0);

    // Emit live frame with preview position (correctly aligned with background)
    emit liveFrameReady(liveFrame, previewPos.x, previewPos.y);

    // Emit result (still using global position for status display)
    emit resultReady(
        result.captured,
        result.tooBlurry,
        result.notEnoughMovement,
        result.tooMuchMovement,
        result.matchFailed,
        result.blurScore,
        result.movement,
        result.matchCount,
        result.globalPosition.x,
        result.globalPosition.y,
        result.tileCount
    );

    // Update canvas preview (but not every frame to reduce load)
    frameSkipCounter_++;
    if (result.captured || frameSkipCounter_ >= 3) {
        frameSkipCounter_ = 0;

        // Use moderate resolution for preview to reduce memory/CPU usage
        cv::Mat preview = stitcher_->getPreview(4000);  // Max 4000px for smoother performance
        if (!preview.empty()) {
            // Convert to QImage
            cv::Mat previewRgb;
            cv::cvtColor(preview, previewRgb, cv::COLOR_BGR2RGB);
            QImage qimg(previewRgb.data, previewRgb.cols, previewRgb.rows, previewRgb.step, QImage::Format_RGB888);
            emit canvasUpdated(qimg.copy());  // Deep copy for thread safety
        }
    }
}

// AcquisitionPanel implementation
AcquisitionPanel::AcquisitionPanel(wsi::CameraAcquisition* camera, wsi::StitchingCanvas* canvas, QWidget* parent)
    : QWidget(parent), camera_(camera), canvas_(canvas)
{
    // Create ManualStitcher with optimized config for 5MP USB2.0 cameras
    wsi::ManualStitcherConfig config;
    config.blurThreshold = 100.0;        // Balanced threshold for combined blur score
    config.minMovement = 30.0;           // Lower movement for more overlap (better blending)
    config.maxMovement = 500.0;          // Allow faster movements
    config.featureMinMatches = 8;        // Lower threshold + adaptive matching for featureless areas
    config.ransacThreshold = 3.0;        // Standard RANSAC threshold
    config.useTranslationOnly = true;    // Translation-only is more stable
    config.useSmallOverlapFirst = true;  // Faster feature extraction
    config.smallOverlapRatio = 0.15;     // 15% border region
    config.enablePhaseCorrelation = true;  // Fallback for featureless areas
    config.enableFeaturelessHandling = true;
    config.enableExposureCompensation = false;  // Disable - keep original camera brightness
    stitcher_ = std::make_unique<wsi::ManualStitcher>(canvas_, config);

    // Disable gain compensation in canvas to keep original tile brightness
    canvas_->setGainCompensationEnabled(false);

    setupUI();
}

AcquisitionPanel::~AcquisitionPanel() {
    stopScanning();
}

void AcquisitionPanel::setupUI() {
    auto* layout = new QVBoxLayout(this);

    // Settings group
    auto* settingsGroup = new QGroupBox("Stitching Settings");
    auto* settingsLayout = new QFormLayout(settingsGroup);

    blurThreshold_ = new QDoubleSpinBox();
    blurThreshold_->setRange(10.0, 1000.0);
    blurThreshold_->setValue(100.0);
    blurThreshold_->setToolTip("Higher = require sharper images (combined focus + gradient score)");
    settingsLayout->addRow("Blur Threshold:", blurThreshold_);

    minMovement_ = new QDoubleSpinBox();
    minMovement_->setRange(10.0, 300.0);
    minMovement_->setValue(30.0);
    minMovement_->setSuffix(" px");
    minMovement_->setToolTip("Minimum movement to capture new tile (lower = more overlap for better blending)");
    settingsLayout->addRow("Min Movement:", minMovement_);

    maxMovement_ = new QDoubleSpinBox();
    maxMovement_->setRange(100.0, 1000.0);
    maxMovement_->setValue(500.0);
    maxMovement_->setSuffix(" px");
    maxMovement_->setToolTip("Maximum movement (reject if moving too fast)");
    settingsLayout->addRow("Max Movement:", maxMovement_);

    minMatches_ = new QSpinBox();
    minMatches_->setRange(3, 100);
    minMatches_->setValue(8);
    minMatches_->setToolTip("Minimum feature matches (lower = works better with featureless areas)");
    settingsLayout->addRow("Min Matches:", minMatches_);

    layout->addWidget(settingsGroup);

    // Connect settings changes
    connect(blurThreshold_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &AcquisitionPanel::updateConfig);
    connect(minMovement_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &AcquisitionPanel::updateConfig);
    connect(maxMovement_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &AcquisitionPanel::updateConfig);
    connect(minMatches_, QOverload<int>::of(&QSpinBox::valueChanged), this, &AcquisitionPanel::updateConfig);

    // Control group
    auto* controlGroup = new QGroupBox("Control");
    auto* controlLayout = new QVBoxLayout(controlGroup);

    auto* btnRow = new QHBoxLayout();
    startBtn_ = new QPushButton("Start Scanning");
    startBtn_->setStyleSheet("QPushButton { background-color: #2a7d2a; }");
    stopBtn_ = new QPushButton("Stop");
    stopBtn_->setStyleSheet("QPushButton { background-color: #7d2a2a; }");
    stopBtn_->setEnabled(false);
    resetBtn_ = new QPushButton("Reset");
    btnRow->addWidget(startBtn_);
    btnRow->addWidget(stopBtn_);
    btnRow->addWidget(resetBtn_);
    controlLayout->addLayout(btnRow);

    layout->addWidget(controlGroup);

    // Status group
    auto* statusGroup = new QGroupBox("Real-time Status");
    auto* statusLayout = new QFormLayout(statusGroup);

    statusLabel_ = new QLabel("Ready - Click Start to begin scanning");
    statusLabel_->setStyleSheet("QLabel { font-weight: bold; }");
    statusLayout->addRow("Status:", statusLabel_);

    blurLabel_ = new QLabel("--");
    statusLayout->addRow("Blur Score:", blurLabel_);

    movementLabel_ = new QLabel("--");
    statusLayout->addRow("Movement:", movementLabel_);

    matchesLabel_ = new QLabel("--");
    statusLayout->addRow("Matches:", matchesLabel_);

    positionLabel_ = new QLabel("(0, 0)");
    statusLayout->addRow("Position:", positionLabel_);

    tilesLabel_ = new QLabel("0");
    tilesLabel_->setStyleSheet("QLabel { font-size: 18px; font-weight: bold; color: #4CAF50; }");
    statusLayout->addRow("Tiles Captured:", tilesLabel_);

    layout->addWidget(statusGroup);

    layout->addStretch();

    // Connections
    connect(startBtn_, &QPushButton::clicked, this, &AcquisitionPanel::startScanning);
    connect(stopBtn_, &QPushButton::clicked, this, &AcquisitionPanel::stopScanning);
    connect(resetBtn_, &QPushButton::clicked, this, &AcquisitionPanel::resetCanvas);
}

void AcquisitionPanel::updateConfig() {
    if (!stitcher_) return;

    wsi::ManualStitcherConfig config = stitcher_->getConfig();
    config.blurThreshold = blurThreshold_->value();
    config.minMovement = minMovement_->value();
    config.maxMovement = maxMovement_->value();
    config.featureMinMatches = minMatches_->value();
    stitcher_->setConfig(config);
}

void AcquisitionPanel::updateStatusDisplay(const QString& status, const QString& color) {
    statusLabel_->setText(status);
    statusLabel_->setStyleSheet(QString("QLabel { font-weight: bold; color: %1; }").arg(color));
}

void AcquisitionPanel::startScanning() {
    if (!camera_->isOpen()) {
        emit error("Camera not connected");
        return;
    }

    // Reset stitcher state for fresh scan (important!)
    if (stitcher_) {
        stitcher_->reset();
    }

    // Clear canvas for new scan
    if (canvas_) {
        canvas_->clear();
    }

    // Reset display
    tilesLabel_->setText("0");
    positionLabel_->setText("(0, 0)");

    isRunning_ = true;
    startBtn_->setEnabled(false);
    stopBtn_->setEnabled(true);
    resetBtn_->setEnabled(false);

    // Disable settings while running
    blurThreshold_->setEnabled(false);
    minMovement_->setEnabled(false);
    maxMovement_->setEnabled(false);
    minMatches_->setEnabled(false);

    updateStatusDisplay("Scanning... Move the stage slowly", "#4CAF50");

    // Create worker and thread
    workerThread_ = new QThread();
    worker_ = new StitchWorker(camera_, stitcher_.get());
    worker_->setCalibration(calibration_);
    worker_->moveToThread(workerThread_);

    connect(workerThread_, &QThread::started, worker_, &StitchWorker::start);
    connect(worker_, &StitchWorker::finished, workerThread_, &QThread::quit);
    connect(worker_, &StitchWorker::finished, worker_, &StitchWorker::deleteLater);
    connect(workerThread_, &QThread::finished, workerThread_, &QThread::deleteLater);

    connect(worker_, &StitchWorker::resultReady, this, &AcquisitionPanel::onStitchResult);
    connect(worker_, &StitchWorker::canvasUpdated, this, &AcquisitionPanel::onCanvasUpdate);
    connect(worker_, &StitchWorker::liveFrameReady, this, &AcquisitionPanel::onLiveFrame);

    workerThread_->start();

    emit started();
}

void AcquisitionPanel::stopScanning() {
    if (!isRunning_) return;

    isRunning_ = false;

    if (worker_) {
        worker_->stop();
    }

    // Wait for thread to finish with proper timeout handling
    if (workerThread_ && workerThread_->isRunning()) {
        workerThread_->quit();
        if (!workerThread_->wait(2000)) {
            // Thread didn't finish in time, force terminate
            qWarning() << "Worker thread did not finish in time, terminating...";
            workerThread_->terminate();
            workerThread_->wait(500);
        }
    }

    // Clean up (deleteLater will handle actual deletion)
    worker_ = nullptr;
    workerThread_ = nullptr;

    startBtn_->setEnabled(true);
    stopBtn_->setEnabled(false);
    resetBtn_->setEnabled(true);

    // Re-enable settings
    blurThreshold_->setEnabled(true);
    minMovement_->setEnabled(true);
    maxMovement_->setEnabled(true);
    minMatches_->setEnabled(true);

    updateStatusDisplay("Stopped", "white");

    emit completed();
}

void AcquisitionPanel::resetCanvas() {
    if (stitcher_) {
        stitcher_->reset();
    }

    tilesLabel_->setText("0");
    positionLabel_->setText("(0, 0)");
    blurLabel_->setText("--");
    movementLabel_->setText("--");
    matchesLabel_->setText("--");
    updateStatusDisplay("Reset - Ready to scan", "white");
}

void AcquisitionPanel::onStitchResult(bool captured, bool tooBlurry, bool notEnoughMove,
                                       bool tooMuchMove, bool matchFailed,
                                       double blurScore, double movement, int matchCount,
                                       double posX, double posY, int tileCount) {
    // Update blur score display
    QString blurText = QString::number(blurScore, 'f', 1);
    if (tooBlurry) {
        blurLabel_->setStyleSheet("QLabel { color: #f44336; }");  // Red
        blurText += " (too blurry)";
    } else {
        blurLabel_->setStyleSheet("QLabel { color: #4CAF50; }");  // Green
    }
    blurLabel_->setText(blurText);

    // Update movement display
    QString moveText = QString::number(movement, 'f', 1) + " px";
    if (notEnoughMove) {
        movementLabel_->setStyleSheet("QLabel { color: #ff9800; }");  // Orange
        moveText += " (hold still)";
    } else if (tooMuchMove) {
        movementLabel_->setStyleSheet("QLabel { color: #f44336; }");  // Red
        moveText += " (too fast!)";
    } else {
        movementLabel_->setStyleSheet("QLabel { color: #4CAF50; }");  // Green
    }
    movementLabel_->setText(moveText);

    // Update matches display
    QString matchText = QString::number(matchCount);
    if (matchFailed) {
        matchesLabel_->setStyleSheet("QLabel { color: #f44336; }");
        matchText += " (need more)";
    } else {
        matchesLabel_->setStyleSheet("QLabel { color: #4CAF50; }");
    }
    matchesLabel_->setText(matchText);

    // Update position and tile count
    positionLabel_->setText(QString("(%1, %2)").arg(posX, 0, 'f', 0).arg(posY, 0, 'f', 0));
    tilesLabel_->setText(QString::number(tileCount));

    // Update status
    if (captured) {
        updateStatusDisplay(QString("Captured tile #%1").arg(tileCount), "#4CAF50");
    } else if (tooBlurry) {
        updateStatusDisplay("Image too blurry - hold steady", "#f44336");
    } else if (notEnoughMove) {
        updateStatusDisplay("Keep moving to capture new area", "#ff9800");
    } else if (tooMuchMove) {
        updateStatusDisplay("Moving too fast - slow down!", "#f44336");
    } else if (matchFailed) {
        updateStatusDisplay("Cannot match features - adjust view", "#f44336");
    }
}

void AcquisitionPanel::onCanvasUpdate(const QImage& preview) {
    // Emit the preview for MainWindow to update background
    if (!preview.isNull()) {
        emit previewUpdated(preview);
        emit backgroundUpdated(preview);
    }
}

void AcquisitionPanel::onLiveFrame(const QImage& frame, double posX, double posY) {
    // Forward live frame to MainWindow for scanning canvas
    if (!frame.isNull()) {
        emit liveFrameUpdated(frame, posX, posY);
    }
}

void AcquisitionPanel::setCalibration(wsi::FlatFieldCalibration* calibration) {
    calibration_ = calibration;
    if (worker_) {
        worker_->setCalibration(calibration);
    }
}
