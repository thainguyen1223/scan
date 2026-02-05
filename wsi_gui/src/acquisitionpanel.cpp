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
#include <iostream>
#include <chrono>

// StitchWorker implementation
StitchWorker::StitchWorker(wsi::CameraAcquisition* camera, wsi::ManualStitcher* stitcher)
    : camera_(camera), stitcher_(stitcher) {}

void StitchWorker::start() {
    running_ = true;
    stitcher_->startSession();
    frameSkipCounter_ = 0;

    // Reset scale tracking for new scan (ToupView-like fixed scale)
    scaleInitialized_ = false;
    initialPreviewScale_ = 1.0;

    // Create timer for frame processing
    // Use 16ms interval (~60fps) for ultra-smooth preview like Promicra
    timer_ = new QTimer(this);
    timer_->setTimerType(Qt::PreciseTimer);  // Use precise timing
    connect(timer_, &QTimer::timeout, this, &StitchWorker::processFrame);
    timer_->start(16);  // ~60 fps for smooth preview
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

    // Skip processing if frame is mostly black (camera not ready)
    cv::Scalar meanVal = cv::mean(frame);
    if (meanVal[0] < 10 && meanVal[1] < 10 && meanVal[2] < 10) {
        return;  // Black frame, skip
    }

    // Apply flat-field calibration if available
    cv::Mat processedFrame = frame;
    if (calibration_ && calibration_->isValid()) {
        processedFrame = calibration_->apply(frame);
    }

    frameSkipCounter_++;

    // === PERFORMANCE OPTIMIZATION: Separate preview from stitching ===
    // 1. ALWAYS emit live frame for smooth preview (FAST path)
    // 2. Only run expensive stitcher when there's actual movement (SMART path)

    // Get current preview parameters (cached, fast - NO expensive operations!)
    cv::Point2d previewOrigin;
    double previewScale = 1.0;
    stitcher_->getPreviewParams(previewOrigin, previewScale);

    // === TOUPVIEW-LIKE FIXED SCALE ===
    // Lock preview scale after first frame to prevent shrinking when scanning larger areas
    // This is the key difference from auto-scaling preview
    if (!scaleInitialized_ && previewScale > 0) {
        initialPreviewScale_ = previewScale;
        scaleInitialized_ = true;
        std::cout << "Locked preview scale at: " << initialPreviewScale_ << std::endl;
    }

    // Use FIXED scale (not the dynamic one that shrinks)
    double fixedScale = scaleInitialized_ ? initialPreviewScale_ : previewScale;

    // Get current position from stitcher (fast, no processing)
    cv::Point2d currentPos = stitcher_->getCurrentPosition();

    // Calculate live frame position using FIXED scale
    // Position is relative to origin but scale stays constant
    double liveX = (currentPos.x - previewOrigin.x) * fixedScale;
    double liveY = (currentPos.y - previewOrigin.y) * fixedScale;

    // Calculate the SIZE the live frame should be using FIXED scale
    // This keeps the camera frame the same size regardless of how much area is scanned
    double targetWidth = processedFrame.cols * fixedScale;
    double targetHeight = processedFrame.rows * fixedScale;

    // Downscale live frame for display (performance), but track original size
    cv::Mat liveSmall;
    if (processedFrame.cols > 800) {
        // Downscale to ~800px width for smoother display
        double displayScale = 800.0 / processedFrame.cols;
        cv::resize(processedFrame, liveSmall, cv::Size(), displayScale, displayScale, cv::INTER_LINEAR);
    } else {
        liveSmall = processedFrame;
    }

    cv::Mat rgb;
    cv::cvtColor(liveSmall, rgb, cv::COLOR_BGR2RGB);
    QImage liveImg(rgb.data, rgb.cols, rgb.rows, static_cast<int>(rgb.step), QImage::Format_RGB888);

    // Scale factor to make liveSmall display at targetWidth x targetHeight
    // liveFrameScale = targetSize / actualSize
    double liveFrameScale = targetWidth / liveSmall.cols;

    // Emit live frame with correct scale to match tile size in preview
    emit liveFrameReady(liveImg.copy(), liveX, liveY, liveFrameScale);

    // === SMART STITCHING: Only process when there's likely movement ===
    // Check frame difference using fast downscaled comparison
    bool shouldProcess = false;

    if (lastProcessedFrame_.empty()) {
        // First frame - always process
        shouldProcess = true;
    } else if (frameSkipCounter_ >= 3) {
        // Throttle: ~20fps for stitching (every 3rd frame at 60fps input)
        // This keeps canvas smooth while avoiding CPU overload
        shouldProcess = true;
    }

    // Result to emit (may be from previous frame if skipping)
    static wsi::StitchResult lastResult;

    if (shouldProcess) {
        frameSkipCounter_ = 0;

        // Store frame for next comparison (clone to avoid reference issues)
        lastProcessedFrame_ = processedFrame.clone();

        // Process frame through stitcher (EXPENSIVE but only when needed)
        lastResult = stitcher_->processFrame(processedFrame);

        // Update canvas preview when tile is captured
        if (lastResult.captured) {
            // Use LARGE maxSize to prevent preview shrinking (ToupView-like)
            // 8000px allows scanning large areas without losing detail
            cv::Mat preview = stitcher_->getCachedPreview(previewOrigin, previewScale, 8000);

            if (!preview.empty()) {
                cv::Mat previewRgb;
                cv::cvtColor(preview, previewRgb, cv::COLOR_BGR2RGB);
                QImage qimg(previewRgb.data, previewRgb.cols, previewRgb.rows,
                            static_cast<int>(previewRgb.step), QImage::Format_RGB888);
                emit canvasUpdated(qimg.copy());
            }
        }
    }

    // Always emit status (use cached result if skipped)
    emit resultReady(
        lastResult.captured,
        lastResult.tooBlurry,
        lastResult.notEnoughMovement,
        lastResult.tooMuchMovement,
        lastResult.matchFailed,
        lastResult.blurScore,
        lastResult.movement,
        lastResult.matchCount,
        lastResult.globalPosition.x,
        lastResult.globalPosition.y,
        lastResult.tileCount
    );
}

// AcquisitionPanel implementation
AcquisitionPanel::AcquisitionPanel(wsi::CameraAcquisition* camera, wsi::StitchingCanvas* canvas, QWidget* parent)
    : QWidget(parent), camera_(camera), canvas_(canvas)
{
    // Create ManualStitcher with ToupView-like config for smooth real-time scanning
    wsi::ManualStitcherConfig config;
    config.blurThreshold = 50.0;         // Lower threshold - more forgiving
    config.minMovement = 50.0;           // Higher movement = less overlap = faster stitching
    config.maxMovement = 500.0;          // Limit max movement for stable matching
    config.featureMinMatches = 8;        // Require more matches for stable alignment
    config.ransacThreshold = 3.0;        // Stricter RANSAC for accurate positioning
    config.useTranslationOnly = true;    // Translation-only is faster and more stable
    config.useSmallOverlapFirst = true;  // Faster feature extraction from borders only
    config.smallOverlapRatio = 0.25;     // 25% border region for better overlap detection
    config.enablePhaseCorrelation = true;  // Fallback for featureless areas
    config.enableFeaturelessHandling = true;
    config.enableExposureCompensation = false;  // Keep original brightness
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
    blurThreshold_->setRange(10.0, 500.0);
    blurThreshold_->setValue(50.0);
    blurThreshold_->setToolTip("Blur detection threshold (lower = more forgiving, requires fast exposure < 1ms)");
    settingsLayout->addRow("Blur Threshold:", blurThreshold_);

    minMovement_ = new QDoubleSpinBox();
    minMovement_->setRange(5.0, 200.0);
    minMovement_->setValue(50.0);  // Default 50px for stable matching
    minMovement_->setSuffix(" px");
    minMovement_->setToolTip("Minimum movement to capture new tile (50-100px recommended)");
    settingsLayout->addRow("Min Movement:", minMovement_);

    maxMovement_ = new QDoubleSpinBox();
    maxMovement_->setRange(100.0, 1500.0);
    maxMovement_->setValue(500.0);  // Lower max for stable matching
    maxMovement_->setSuffix(" px");
    maxMovement_->setToolTip("Maximum movement per frame (500px recommended for stable stitching)");
    settingsLayout->addRow("Max Movement:", maxMovement_);

    minMatches_ = new QSpinBox();
    minMatches_->setRange(3, 50);
    minMatches_->setValue(6);
    minMatches_->setToolTip("Minimum feature matches (lower = faster, works with featureless areas)");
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

    // Configure camera for optimal scanning (like Promicra: exposure < 1ms)
    // This reduces motion blur during manual stage movement
    configureForScanning();

    // Reset stitcher state for fresh scan (important!)
    if (stitcher_) {
        stitcher_->reset();
    }

    // Clear canvas for new scan
    if (canvas_) {
        canvas_->clear();
        // Note: ScanningCanvas (Qt widget) has followCamera_ = true by default
        // This wsi::StitchingCanvas is the core stitching class, not the display widget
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

void AcquisitionPanel::onLiveFrame(const QImage& frame, double posX, double posY, double scale) {
    // Forward live frame to MainWindow for scanning canvas
    if (!frame.isNull()) {
        emit liveFrameUpdated(frame, posX, posY, scale);
    }
}

void AcquisitionPanel::setCalibration(wsi::FlatFieldCalibration* calibration) {
    calibration_ = calibration;
    if (worker_) {
        worker_->setCalibration(calibration);
    }
}

void AcquisitionPanel::configureForScanning() {
    // Configure camera for fast exposure to minimize motion blur
    // Promicra recommends exposure time <= 1ms for smooth scanning

    std::cout << "=== Scanning Configuration ===" << std::endl;

    // Get current camera format to check resolution
    if (camera_ && camera_->isOpen()) {
        // Flush any pending frames to start fresh
        camera_->flushFrames();
        std::cout << "  - Flushed pending frames for fresh start" << std::endl;

        auto format = camera_->getCurrentFormat();
        std::cout << "Current resolution: " << format.width << "x" << format.height << std::endl;

        // For high-res cameras (> 2MP), recommend using a lower resolution
        if (format.width > 2048 || format.height > 1200) {
            std::cout << "HIGH-RES CAMERA DETECTED: " << format.width << "x" << format.height << std::endl;
            std::cout << "  - Processing is optimized with auto-downscaling" << std::endl;
            std::cout << "  - For best FPS, consider using 2048x1080 or lower" << std::endl;
        }

        // Try to set fast exposure (1ms = 1000 microseconds)
        // This requires manual exposure mode
        camera_->setExposure(-10.0, false);  // -10 log2 ≈ ~1ms exposure

        std::cout << "  - Exposure set to fast mode (~1ms)" << std::endl;
    }

    // Configure ManualStitcher for high-res camera optimization
    if (stitcher_) {
        auto config = stitcher_->getConfig();

        // Enable auto-downscaling for processing (critical for 9MP cameras)
        config.autoDownscaleForProcessing = true;
        config.maxProcessingWidth = 1920;   // Process at 1920x1080 for speed
        config.maxProcessingHeight = 1080;

        stitcher_->setConfig(config);
        std::cout << "  - Frame processing: downscale to " << config.maxProcessingWidth
                  << "x" << config.maxProcessingHeight << " for feature detection" << std::endl;
    }

    std::cout << "For best results like Promicra PRO-SCAN:" << std::endl;
    std::cout << "  - Exposure time should be <= 1ms" << std::endl;
    std::cout << "  - Increase illumination brightness" << std::endl;
    std::cout << "  - Move stage slowly and steadily" << std::endl;
    std::cout << "===============================" << std::endl;
}
