#include "acquisitionpanel.h"
#include "language_manager.h"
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
    config.blurThreshold = 60.0;         // Reject motion-blurred frames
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
    settingsGroup_ = new QGroupBox();
    auto* settingsLayout = new QFormLayout(settingsGroup_);

    blurThreshold_ = new QDoubleSpinBox();
    blurThreshold_->setRange(5.0, 500.0);
    blurThreshold_->setValue(60.0);
    blurThresholdLbl_ = new QLabel();
    settingsLayout->addRow(blurThresholdLbl_, blurThreshold_);

    minMovement_ = new QDoubleSpinBox();
    minMovement_->setRange(5.0, 200.0);
    minMovement_->setValue(15.0);
    minMovement_->setSuffix(" px");
    minMovementLbl_ = new QLabel();
    settingsLayout->addRow(minMovementLbl_, minMovement_);

    maxMovement_ = new QDoubleSpinBox();
    // Phase correlation wraps (gives wrong offsets) above ~499px for the default 768px processing window.
    // Cap UI range at 499 to prevent accepting wrapped/incorrect position estimates.
    maxMovement_->setRange(100.0, 499.0);
    maxMovement_->setValue(400.0);
    maxMovement_->setSuffix(" px");
    maxMovementLbl_ = new QLabel();
    settingsLayout->addRow(maxMovementLbl_, maxMovement_);

    minMatches_ = new QSpinBox();
    minMatches_->setRange(3, 50);
    minMatches_->setValue(6);
    minMatchesLbl_ = new QLabel();
    settingsLayout->addRow(minMatchesLbl_, minMatches_);

    // Grid snap
    gridSnapLbl_ = new QLabel();
    gridSnapCheck_ = new QCheckBox();
    gridSnapCheck_->setChecked(false);
    settingsLayout->addRow(gridSnapLbl_, gridSnapCheck_);

    gridOverlapLbl_ = new QLabel();
    gridOverlapSpin_ = new QDoubleSpinBox();
    gridOverlapSpin_->setRange(0.0, 50.0);
    gridOverlapSpin_->setValue(20.0);
    gridOverlapSpin_->setSuffix(" %");
    gridOverlapSpin_->setSingleStep(5.0);
    settingsLayout->addRow(gridOverlapLbl_, gridOverlapSpin_);

    layout->addWidget(settingsGroup_);

    // Connect settings changes
    connect(blurThreshold_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &AcquisitionPanel::updateConfig);
    connect(minMovement_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &AcquisitionPanel::updateConfig);
    connect(maxMovement_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &AcquisitionPanel::updateConfig);
    connect(minMatches_, QOverload<int>::of(&QSpinBox::valueChanged), this, &AcquisitionPanel::updateConfig);
    connect(gridSnapCheck_, &QCheckBox::toggled, this, &AcquisitionPanel::updateConfig);
    connect(gridOverlapSpin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &AcquisitionPanel::updateConfig);

    // Post-processing group
    postProcessGroup_ = new QGroupBox();
    auto* postProcessLayout = new QFormLayout(postProcessGroup_);

    // Helper lambda: create a labeled slider row (stores label pointer for retranslation)
    auto makeSliderRow = [&](QLabel*& lbl, QSlider*& slider, QLabel*& valueLabel) {
        lbl = new QLabel();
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
        postProcessLayout->addRow(lbl, row);
    };

    makeSliderRow(brightnessLbl_, brightnessSlider_, brightnessValueLabel_);
    makeSliderRow(contrastLbl_,   contrastSlider_,   contrastValueLabel_);
    makeSliderRow(saturationLbl_, saturationSlider_, saturationValueLabel_);

    resetPostProcessBtn_ = new QPushButton();
    postProcessLayout->addRow("", resetPostProcessBtn_);

    layout->addWidget(postProcessGroup_);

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
    controlGroup_ = new QGroupBox();
    auto* controlLayout = new QVBoxLayout(controlGroup_);

    auto* btnRow = new QHBoxLayout();
    startBtn_ = new QPushButton();
    startBtn_->setProperty("cssClass", "success");
    startBtn_->setMinimumHeight(32);
    stopBtn_ = new QPushButton();
    stopBtn_->setProperty("cssClass", "danger");
    stopBtn_->setMinimumHeight(32);
    stopBtn_->setEnabled(false);
    resetBtn_ = new QPushButton();
    resetBtn_->setMinimumHeight(32);
    btnRow->addWidget(startBtn_);
    btnRow->addWidget(stopBtn_);
    btnRow->addWidget(resetBtn_);
    controlLayout->addLayout(btnRow);

    layout->addWidget(controlGroup_);

    // Status group
    statusGroup_ = new QGroupBox();
    auto* statusLayout = new QFormLayout(statusGroup_);

    statusLabel_ = new QLabel();
    statusLabel_->setStyleSheet("QLabel { font-weight: bold; color: #c9d1d9; }");
    statusLabel_->setWordWrap(true);
    statusLabel_->setMinimumHeight(38);
    statusLabel_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    statusRowLbl_ = new QLabel();
    statusLayout->addRow(statusRowLbl_, statusLabel_);

    blurLabel_ = new QLabel("--");
    blurScoreRowLbl_ = new QLabel();
    statusLayout->addRow(blurScoreRowLbl_, blurLabel_);

    movementLabel_ = new QLabel("--");
    movementRowLbl_ = new QLabel();
    statusLayout->addRow(movementRowLbl_, movementLabel_);

    matchesLabel_ = new QLabel("--");
    matchesRowLbl_ = new QLabel();
    statusLayout->addRow(matchesRowLbl_, matchesLabel_);

    positionLabel_ = new QLabel("(0, 0)");
    positionRowLbl_ = new QLabel();
    statusLayout->addRow(positionRowLbl_, positionLabel_);

    tilesLabel_ = new QLabel("0");
    tilesLabel_->setProperty("cssClass", "value-large");
    tilesCapturedRowLbl_ = new QLabel();
    statusLayout->addRow(tilesCapturedRowLbl_, tilesLabel_);

    layout->addWidget(statusGroup_);

    layout->addStretch();

    // Apply all translated strings once
    retranslateUi();

    // Register for future language switches
    LanguageManager::instance().addCallback([this]() { retranslateUi(); });

    startBtn_->setEnabled(false);
    updateStatusDisplay(LM_TR("Kết nối camera để bắt đầu", "Connect camera to begin"), "#808080");

    // Connections
    connect(startBtn_, &QPushButton::clicked, this, &AcquisitionPanel::startScanning);
    connect(stopBtn_, &QPushButton::clicked, this, &AcquisitionPanel::stopScanning);
    connect(resetBtn_, &QPushButton::clicked, this, &AcquisitionPanel::resetCanvas);
}

void AcquisitionPanel::retranslateUi() {
    settingsGroup_->setTitle(    LM_TR("Cài đặt ghép ảnh",  "Stitching Settings"));
    postProcessGroup_->setTitle( LM_TR("Hậu xử lý",         "Post-processing"));
    controlGroup_->setTitle(     LM_TR("Điều khiển",         "Control"));
    statusGroup_->setTitle(      LM_TR("Trạng thái thực",    "Real-time Status"));

    blurThresholdLbl_->setText(  LM_TR("Ngưỡng mờ:",         "Blur Threshold:"));
    minMovementLbl_->setText(    LM_TR("Di chuyển tối thiểu:","Min Movement:"));
    maxMovementLbl_->setText(    LM_TR("Di chuyển tối đa:",   "Max Movement:"));
    minMatchesLbl_->setText(     LM_TR("Số khớp tối thiểu:",  "Min Matches:"));
    brightnessLbl_->setText(     LM_TR("Độ sáng:",            "Brightness:"));
    contrastLbl_->setText(       LM_TR("Độ tương phản:",      "Contrast:"));
    saturationLbl_->setText(     LM_TR("Độ bão hòa:",         "Saturation:"));
    statusRowLbl_->setText(      LM_TR("Trạng thái:",         "Status:"));
    blurScoreRowLbl_->setText(   LM_TR("Điểm sắc nét:",       "Blur Score:"));
    movementRowLbl_->setText(    LM_TR("Di chuyển:",          "Movement:"));
    matchesRowLbl_->setText(     LM_TR("Độ tin cậy:",         "Confidence:"));
    positionRowLbl_->setText(    LM_TR("Vị trí:",             "Position:"));
    tilesCapturedRowLbl_->setText(LM_TR("Ảnh đã chụp:",       "Tiles Captured:"));

    if (!startBtn_->isEnabled() && !isRunning_)
        updateStatusDisplay(LM_TR("Kết nối camera để bắt đầu", "Connect camera to begin"), "#808080");
    else if (startBtn_->isEnabled() && !isRunning_)
        updateStatusDisplay(LM_TR("Đang xem trước - Nhấn Bắt đầu để quét",
                                   "Preview live - Click Start to begin scanning"), "#c9d1d9");

    gridSnapLbl_->setText(       LM_TR("Căn lưới:",        "Grid Snap:"));
    gridOverlapLbl_->setText(    LM_TR("Overlap lưới:",    "Grid Overlap:"));

    gridSnapCheck_->setToolTip(
        LM_TR("Snap tile vào ô lưới gần nhất — loại bỏ drift, đúng tọa độ cho snake scan",
              "Snap each tile to nearest grid cell — eliminates drift, correct coords for snake scan"));
    gridOverlapSpin_->setToolTip(
        LM_TR("Phần trăm chồng lên giữa các ô lưới (0-50%)",
              "Overlap percentage between adjacent grid cells (0-50%)"));

    blurThreshold_->setToolTip(  LM_TR("Ngưỡng phát hiện mờ (cao hơn = nghiêm ngặt hơn)",
                                        "Blur detection threshold (higher = stricter)"));
    minMovement_->setToolTip(    LM_TR("Di chuyển tối thiểu để chụp tile mới (15-50px)",
                                        "Minimum movement to capture new tile (15-50px)"));
    maxMovement_->setToolTip(    LM_TR("Di chuyển tối đa mỗi khung hình",
                                        "Maximum movement per frame"));
    minMatches_->setToolTip(     LM_TR("Số đặc trưng khớp tối thiểu (thấp hơn = nhanh hơn)",
                                        "Minimum feature matches (lower = faster)"));

    startBtn_->setText(          LM_TR("Bắt đầu quét", "Start Scanning"));
    stopBtn_->setText(           LM_TR("Dừng",          "Stop"));
    resetBtn_->setText(          LM_TR("Đặt lại",       "Reset"));
    resetPostProcessBtn_->setText(LM_TR("Đặt lại",      "Reset"));
    resetPostProcessBtn_->setToolTip(
        LM_TR("Đặt lại độ sáng, tương phản và bão hòa về mặc định",
              "Reset brightness, contrast and saturation to defaults"));
}

void AcquisitionPanel::setStartEnabled(bool enabled) {
    startBtn_->setEnabled(enabled);
    if (enabled && !isRunning_) {
        updateStatusDisplay(LM_TR("Đang xem trước - Nhấn Bắt đầu để quét",
                                   "Preview live - Click Start to begin scanning"), "#c9d1d9");
    } else if (!enabled) {
        updateStatusDisplay(LM_TR("Đang chờ xem trước camera...",
                                   "Waiting for camera preview..."), "#808080");
    }
}

bool AcquisitionPanel::isStartEnabled() const {
    return startBtn_->isEnabled();
}

void AcquisitionPanel::updatePreviewStatus(double blurScore, double movement, double confidence) {
    if (isRunning_) return;  // Pipeline handles its own updates during scanning

    double thresh = blurThreshold_->value();

    QString blurText = QString::number(blurScore, 'f', 1);
    if (blurScore < thresh) {
        blurLabel_->setStyleSheet("QLabel { color: #c07070; }");
        blurText += " (blurry)";
    } else {
        blurLabel_->setStyleSheet("QLabel { color: #80a880; }");
    }
    blurLabel_->setText(blurText);

    movementLabel_->setText(QString::number(movement, 'f', 1) + " px");
    movementLabel_->setStyleSheet("QLabel { color: #80a880; }");

    matchesLabel_->setText(LM_TR("Tin cậy: %1", "Conf: %1").arg(confidence, 0, 'f', 2));
    matchesLabel_->setStyleSheet(confidence > 0.15
        ? "QLabel { color: #80a880; }" : "QLabel { color: #c07070; }");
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

    updateStatusDisplay(LM_TR("Đang quét... Di chuyển bàn mẫu chậm",
                              "Scanning... Move the stage slowly"), "#80a880");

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

    updateStatusDisplay(LM_TR("Đã dừng", "Stopped"), "#b0b0b0");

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
    updateStatusDisplay(LM_TR("Đặt lại - Sẵn sàng quét", "Reset - Ready to scan"), "#b0b0b0");
    emit resetRequested();
}

void AcquisitionPanel::onStitchResult(bool captured, bool tooBlurry, bool notEnoughMove,
                                       bool tooMuchMove, bool matchFailed,
                                       double blurScore, double movement, int matchCount,
                                       double posX, double posY, int tileCount) {
    // Update blur score display
    QString blurText = QString::number(blurScore, 'f', 1);
    if (tooBlurry) {
        blurLabel_->setStyleSheet("QLabel { color: #c07070; }");
        blurText += LM_TR(" (quá mờ)", " (too blurry)");
    } else {
        blurLabel_->setStyleSheet("QLabel { color: #80a880; }");
    }
    blurLabel_->setText(blurText);

    // Update movement display
    QString moveText = QString::number(movement, 'f', 1) + " px";
    if (notEnoughMove) {
        movementLabel_->setStyleSheet("QLabel { color: #b0a060; }");
        moveText += LM_TR(" (giữ yên)", " (hold still)");
    } else if (tooMuchMove) {
        movementLabel_->setStyleSheet("QLabel { color: #c07070; }");
        moveText += LM_TR(" (quá nhanh!)", " (too fast!)");
    } else {
        movementLabel_->setStyleSheet("QLabel { color: #80a880; }");
    }
    movementLabel_->setText(moveText);

    // Update matches display
    QString matchText = QString::number(matchCount);
    if (matchFailed) {
        matchesLabel_->setStyleSheet("QLabel { color: #c07070; }");
        matchText += LM_TR(" (cần thêm)", " (need more)");
    } else {
        matchesLabel_->setStyleSheet("QLabel { color: #80a880; }");
    }
    matchesLabel_->setText(matchText);

    // Update position and tile count
    positionLabel_->setText(QString("(%1, %2)").arg(posX, 0, 'f', 0).arg(posY, 0, 'f', 0));
    tilesLabel_->setText(QString::number(tileCount));

    // Update status
    if (captured) {
        updateStatusDisplay(LM_TR("Đã chụp tile #%1", "Captured tile #%1").arg(tileCount), "#80a880");
    } else if (tooBlurry) {
        updateStatusDisplay(LM_TR("Ảnh quá mờ - giữ yên", "Image too blurry - hold steady"), "#c07070");
    } else if (notEnoughMove) {
        updateStatusDisplay(LM_TR("Tiếp tục di chuyển để chụp vùng mới", "Keep moving to capture new area"), "#b0a060");
    } else if (tooMuchMove) {
        updateStatusDisplay(LM_TR("Di chuyển quá nhanh - chậm lại!", "Moving too fast - slow down!"), "#c07070");
    } else if (matchFailed) {
        updateStatusDisplay(LM_TR("Không thể khớp đặc trưng - điều chỉnh góc nhìn",
                                   "Cannot match features - adjust view"), "#c07070");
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
    // Tắt exposure compensation: reference lấy từ frame đầu tiên nên khi
    // camera di chuyển qua vùng sáng/tối khác nhau sẽ tạo ra patchwork
    cfg.enableExposureCompensation = false;
    // Grid snap
    cfg.enableGridSnap = gridSnapCheck_->isChecked();
    cfg.gridOverlap    = gridOverlapSpin_->value() / 100.0;
    return cfg;
}

void AcquisitionPanel::updatePipelineStatus(const wsi::PipelineStatus& status) {
    // Update UI from pipeline status (replaces StitchWorker's resultReady signal)
    blurLabel_->setText(QString::number(status.blurScore, 'f', 1));
    blurLabel_->setStyleSheet(status.blurScore > blurThreshold_->value()
        ? "QLabel { color: #80a880; }" : "QLabel { color: #c07070; }");

    movementLabel_->setText(QString::number(status.movement, 'f', 1) + " px");
    movementLabel_->setStyleSheet("QLabel { color: #80a880; }");

    matchesLabel_->setText(LM_TR("Tin cậy: %1", "Conf: %1").arg(status.phaseConfidence, 0, 'f', 2));
    matchesLabel_->setStyleSheet(status.phaseConfidence > 0.15
        ? "QLabel { color: #80a880; }" : "QLabel { color: #c07070; }");

    positionLabel_->setText(QString("(%1, %2)")
        .arg(status.position.x, 0, 'f', 0)
        .arg(status.position.y, 0, 'f', 0));
    tilesLabel_->setText(QString::number(status.tileCount));

    if (!status.tracking) {
        updateStatusDisplay(LM_TR("Mất theo dõi -\ndi chuyển chậm",
                                   "Tracking lost -\nmove slowly"), "#c07070");
    } else if (status.tileCount > 0) {
        updateStatusDisplay(LM_TR("Đang quét\n%1ms / khung hình", "Scanning\n%1ms / frame")
            .arg(status.lastProcessTimeMs, 0, 'f', 1), "#80a880");
    }
}

void AcquisitionPanel::configureForScanning() {
    // Keep user's selected resolution for smooth scanning FPS.
    // Quality improvements come from sharpening + AWB, not resolution switch.
    std::cout << "=== Scanning Configuration ===" << std::endl;

    if (camera_ && camera_->isOpen()) {
        camera_->flushFrames();
        auto format = camera_->getCurrentFormat();
        std::cout << "  Resolution: " << format.width << "x" << format.height << std::endl;
        std::cout << "  Auto-exposure active (SDK managed)" << std::endl;
    }

    std::cout << "  Move stage slowly and steadily" << std::endl;
    std::cout << "===============================" << std::endl;
}
