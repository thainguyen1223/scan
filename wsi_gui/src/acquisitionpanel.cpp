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

    // Create timer for frame processing
    // Use 16ms interval (~60fps) for ultra-smooth preview like Promicra
    timer_ = new QTimer(this);
    timer_->setTimerType(Qt::PreciseTimer);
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

    // Crop to circular FOV (remove black borders from microscope eyepiece)
    // The ROI is detected once on the first frame and cached for performance
    processedFrame = wsi::cropToFOV(processedFrame, fovROI_);

    frameSkipCounter_++;

    // === WORLD COORDINATE SYSTEM ===
    // Everything uses the stitcher's global pixel coordinate system.
    // The ScanningCanvas handles zoom/pan for display.

    // Get current position in WORLD coordinates (stitcher's global pixel space)
    cv::Point2d currentPos = stitcher_->getCurrentPosition();

    // Live frame position = current position in world coords
    double liveX = currentPos.x;
    double liveY = currentPos.y;

    // Downscale live frame for display performance
    cv::Mat liveSmall;
    if (processedFrame.cols > 800) {
        double displayScale = 800.0 / processedFrame.cols;
        cv::resize(processedFrame, liveSmall, cv::Size(), displayScale, displayScale, cv::INTER_LINEAR);
    } else {
        liveSmall = processedFrame;
    }

    cv::Mat rgb;
    cv::cvtColor(liveSmall, rgb, cv::COLOR_BGR2RGB);
    QImage liveImg(rgb.data, rgb.cols, rgb.rows, static_cast<int>(rgb.step), QImage::Format_RGB888);

    // liveFrameScale: multiply QImage pixel dimensions by this to get WORLD dimensions
    // e.g., if camera is 2048px and we display at 800px, scale = 2048/800 = 2.56
    double liveFrameScale = static_cast<double>(processedFrame.cols) / liveSmall.cols;

    // Emit live frame with WORLD position and scale
    emit liveFrameReady(liveImg.copy(), liveX, liveY, liveFrameScale);

    // === SMART STITCHING: Only process when there's likely movement ===
    bool shouldProcess = false;

    if (lastProcessedFrame_.empty()) {
        shouldProcess = true;
    } else if (frameSkipCounter_ >= 3) {
        shouldProcess = true;
    }

    // Result to emit (may be from previous frame if skipping)
    static wsi::StitchResult lastResult;

    if (shouldProcess) {
        frameSkipCounter_ = 0;
        lastProcessedFrame_ = processedFrame.clone();

        // Process frame through stitcher (EXPENSIVE but only when needed)
        lastResult = stitcher_->processFrame(processedFrame);

        // Update canvas preview when tile is captured
        if (lastResult.captured) {
            cv::Point2d previewOrigin;
            double previewScale = 1.0;
            cv::Mat preview = stitcher_->getCachedPreview(previewOrigin, previewScale, 4000);

            if (!preview.empty()) {
                // worldScale: multiply preview pixels by this to get world pixels
                double worldScale = 1.0 / previewScale;

                std::cout << "[BG] origin=(" << previewOrigin.x << "," << previewOrigin.y
                          << ") previewScale=" << previewScale
                          << " worldScale=" << worldScale
                          << " imgSize=" << preview.cols << "x" << preview.rows
                          << " tiles=" << lastResult.tileCount << std::endl;

                cv::Mat previewRgb;
                cv::cvtColor(preview, previewRgb, cv::COLOR_BGR2RGB);
                QImage qimg(previewRgb.data, previewRgb.cols, previewRgb.rows,
                            static_cast<int>(previewRgb.step), QImage::Format_RGB888);
                emit canvasUpdated(qimg.copy(), previewOrigin.x, previewOrigin.y, worldScale);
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
    config.blurThreshold = 25.0;         // Lower threshold - more forgiving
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
    blurThreshold_->setRange(5.0, 500.0);
    blurThreshold_->setValue(25.0);
    blurThreshold_->setToolTip("Blur detection threshold (lower = more forgiving)");
    settingsLayout->addRow("Blur Threshold:", blurThreshold_);

    minMovement_ = new QDoubleSpinBox();
    minMovement_->setRange(5.0, 200.0);
    minMovement_->setValue(15.0);  // Dense overlap like ToupView Pro-Scan
    minMovement_->setSuffix(" px");
    minMovement_->setToolTip("Minimum movement to capture new tile (15-50px recommended)");
    settingsLayout->addRow("Min Movement:", minMovement_);

    maxMovement_ = new QDoubleSpinBox();
    maxMovement_->setRange(100.0, 2000.0);
    maxMovement_->setValue(800.0);
    maxMovement_->setSuffix(" px");
    maxMovement_->setToolTip("Maximum movement per frame (800px for natural hand scanning)");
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

    // Post-processing group
    auto* postProcessGroup = new QGroupBox("Post-processing");
    auto* postProcessLayout = new QFormLayout(postProcessGroup);

    // Helper lambda: create a labeled slider row
    auto makeSliderRow = [&](const QString& label, QSlider*& slider, QLabel*& valueLabel) {
        auto* row = new QHBoxLayout();
        slider = new QSlider(Qt::Horizontal);
        slider->setRange(-100, 100);
        slider->setValue(0);
        slider->setTickPosition(QSlider::NoTicks);
        valueLabel = new QLabel("0");
        valueLabel->setFixedWidth(30);
        valueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        row->addWidget(slider);
        row->addWidget(valueLabel);
        postProcessLayout->addRow(label, row);
    };

    makeSliderRow("Brightness:", brightnessSlider_, brightnessValueLabel_);
    makeSliderRow("Contrast:",   contrastSlider_,   contrastValueLabel_);
    makeSliderRow("Saturation:", saturationSlider_,  saturationValueLabel_);

    resetPostProcessBtn_ = new QPushButton("Reset");
    resetPostProcessBtn_->setToolTip("Reset brightness, contrast and saturation to defaults");
    postProcessLayout->addRow("", resetPostProcessBtn_);

    layout->addWidget(postProcessGroup);

    // Connect post-processing sliders
    connect(brightnessSlider_, &QSlider::valueChanged, this, [this](int v) {
        brightnessValueLabel_->setText(QString::number(v));
        emit configChanged();
    });
    connect(contrastSlider_, &QSlider::valueChanged, this, [this](int v) {
        contrastValueLabel_->setText(QString::number(v));
        emit configChanged();
    });
    connect(saturationSlider_, &QSlider::valueChanged, this, [this](int v) {
        saturationValueLabel_->setText(QString::number(v));
        emit configChanged();
    });
    connect(resetPostProcessBtn_, &QPushButton::clicked, this, [this]() {
        brightnessSlider_->setValue(0);
        contrastSlider_->setValue(0);
        saturationSlider_->setValue(0);
    });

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
    configureForScanning();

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

    // NOTE: The new StitcherPipeline (owned by MainWindow) handles all frame
    // capture and stitching. We do NOT create a StitchWorker thread here.
    // MainWindow::onAcquisitionStarted() will start the pipeline when it
    // receives our started() signal.

    emit started();
}

void AcquisitionPanel::stopScanning() {
    if (!isRunning_) return;

    isRunning_ = false;

    // Legacy StitchWorker cleanup (if it was used)
    if (worker_) {
        worker_->stop();
    }
    if (workerThread_ && workerThread_->isRunning()) {
        workerThread_->quit();
        if (!workerThread_->wait(2000)) {
            qWarning() << "Worker thread did not finish in time, terminating...";
            workerThread_->terminate();
            workerThread_->wait(500);
        }
    }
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

    // MainWindow::onAcquisitionCompleted() will stop the pipeline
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

void AcquisitionPanel::onCanvasUpdate(const QImage& preview, double originX, double originY, double worldScale) {
    // Emit the preview for MainWindow to update background
    if (!preview.isNull()) {
        emit previewUpdated(preview);
        emit backgroundUpdated(preview, originX, originY, worldScale);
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

wsi::PipelineConfig AcquisitionPanel::toPipelineConfig() const {
    wsi::PipelineConfig cfg;  // starts with optimized defaults
    cfg.blurThreshold = blurThreshold_->value();
    cfg.minMovement   = minMovement_->value();
    cfg.maxMovement   = maxMovement_->value();
    // Post-processing
    cfg.brightness  = static_cast<double>(brightnessSlider_->value());
    cfg.contrast    = static_cast<double>(contrastSlider_->value());
    cfg.saturation  = static_cast<double>(saturationSlider_->value());
    // All other settings (phase correlator, FOV crop, keyframes, etc.)
    // use the optimized defaults from PipelineConfig struct
    return cfg;
}

void AcquisitionPanel::updatePipelineStatus(const wsi::PipelineStatus& status) {
    // Update UI from pipeline status (replaces StitchWorker's resultReady signal)
    blurLabel_->setText(QString::number(status.blurScore, 'f', 1));
    blurLabel_->setStyleSheet(status.blurScore > blurThreshold_->value()
        ? "QLabel { color: #4CAF50; }" : "QLabel { color: #f44336; }");

    movementLabel_->setText(QString::number(status.movement, 'f', 1) + " px");
    movementLabel_->setStyleSheet("QLabel { color: #4CAF50; }");

    matchesLabel_->setText(QString("conf: %1").arg(status.phaseConfidence, 0, 'f', 2));
    matchesLabel_->setStyleSheet(status.phaseConfidence > 0.15
        ? "QLabel { color: #4CAF50; }" : "QLabel { color: #f44336; }");

    positionLabel_->setText(QString("(%1, %2)")
        .arg(status.position.x, 0, 'f', 0)
        .arg(status.position.y, 0, 'f', 0));
    tilesLabel_->setText(QString::number(status.tileCount));

    if (!status.tracking) {
        updateStatusDisplay("Tracking lost - move slowly", "#f44336");
    } else if (status.tileCount > 0) {
        updateStatusDisplay(QString("Scanning: %1 tiles | %2ms")
            .arg(status.tileCount)
            .arg(status.lastProcessTimeMs, 0, 'f', 1), "#4CAF50");
    }
}

void AcquisitionPanel::configureForScanning() {
    // Configure camera for optimal scanning performance across all ToupTek models
    // Tested: E3ISPM09000KPA/KPB (9MP), E3ISPM05000KPA (5MP)

    std::cout << "=== Scanning Configuration ===" << std::endl;

    if (camera_ && camera_->isOpen()) {
        // Flush any pending frames to start fresh
        camera_->flushFrames();
        std::cout << "  - Flushed pending frames for fresh start" << std::endl;

        auto format = camera_->getCurrentFormat();
        std::cout << "Current resolution: " << format.width << "x" << format.height << std::endl;

        // === AUTO-OPTIMIZE RESOLUTION FOR SCANNING ===
        // For cameras with high resolution, automatically switch to a lower
        // resolution that gives better FPS.  This is critical for cameras like
        // E3ISPM05000KPA (2592x1944) which barely reach 30fps at full res.
        // Target: width <= 2048 to ensure >= 30 FPS on most ToupTek cameras.
        if (format.width > 2048 || format.height > 1536) {
            std::cout << "HIGH-RES DETECTED (" << format.width << "x" << format.height
                      << ") - looking for faster resolution..." << std::endl;

            // Try resolution index 1 (second-highest, typically ~2048px or lower)
            bool switched = camera_->setResolutionIndex(1);
            if (switched) {
                auto newFormat = camera_->getCurrentFormat();
                std::cout << "  - Switched to " << newFormat.width << "x" << newFormat.height
                          << " for better FPS" << std::endl;

                // If still too large, try index 2
                if (newFormat.width > 2048 || newFormat.height > 1536) {
                    switched = camera_->setResolutionIndex(2);
                    if (switched) {
                        newFormat = camera_->getCurrentFormat();
                        std::cout << "  - Switched to " << newFormat.width << "x" << newFormat.height << std::endl;
                    }
                }
            }
        }

        // === EXPOSURE: Keep auto-exposure for universal compatibility ===
        // Don't force manual exposure — different cameras and microscope
        // setups have different light levels.  Auto-exposure with reasonable
        // limits gives the best results across all ToupTek camera models.
        // The ToupCam SDK's auto-exposure (set in toupcam_acquisition::open)
        // already limits exposure to 30ms / gain 250 which caps at ~30fps.
        // Just log the current setting.
        std::cout << "  - Using auto-exposure (set by camera SDK)" << std::endl;
        std::cout << "  - For sharper images: increase illumination brightness" << std::endl;
    }

    // Configure ManualStitcher for high-res camera optimization
    if (stitcher_) {
        auto config = stitcher_->getConfig();

        // Enable auto-downscaling for processing (critical for all cameras)
        config.autoDownscaleForProcessing = true;
        config.maxProcessingWidth = 1920;
        config.maxProcessingHeight = 1080;

        stitcher_->setConfig(config);
        std::cout << "  - Frame processing: downscale to " << config.maxProcessingWidth
                  << "x" << config.maxProcessingHeight << " for feature detection" << std::endl;
    }

    std::cout << "Tips for best scanning performance:" << std::endl;
    std::cout << "  - Check 'High FPS' in Camera panel for lower-res cameras" << std::endl;
    std::cout << "  - Increase illumination brightness" << std::endl;
    std::cout << "  - Move stage slowly and steadily" << std::endl;
    std::cout << "===============================" << std::endl;
}
