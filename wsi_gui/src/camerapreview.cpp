#include "camerapreview.h"
#include <camera_acquisition.h>
#ifdef HAVE_TOUPCAM
#include <toupcam_acquisition.h>
#endif

#include <iostream>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGroupBox>
#include <QImage>
#include <QPixmap>
#include <QStyle>
#include <QtConcurrent/QtConcurrent>

CameraPreview::CameraPreview(wsi::CameraAcquisition* camera, QWidget* parent)
    : QWidget(parent)
    , camera_(camera)
{
    setupUI();

    previewTimer_ = new QTimer(this);
    connect(previewTimer_, &QTimer::timeout, this, &CameraPreview::updatePreview);

    enhanceRampTimer_ = new QTimer(this);
    enhanceRampTimer_->setInterval(50);  // tick every 50ms → 40 ticks = 2 s
    connect(enhanceRampTimer_, &QTimer::timeout, this, &CameraPreview::onEnhanceRampTick);

    // Setup async device watcher
    deviceWatcher_ = new QFutureWatcher<std::vector<wsi::CameraDevice>>(this);
    connect(deviceWatcher_, &QFutureWatcher<std::vector<wsi::CameraDevice>>::finished,
            this, &CameraPreview::onDeviceEnumerationFinished);

    // Don't auto-detect cameras on startup - user clicks Refresh when ready
    deviceCombo_->addItem("Click Refresh to detect cameras");
    connectBtn_->setEnabled(false);
    statusLabel_->setText("Status: Click Refresh to scan for cameras");
}

CameraPreview::~CameraPreview() {
    disconnectCamera();
}

void CameraPreview::setupUI() {
    auto* layout = new QVBoxLayout(this);

    // Device selection
    auto* deviceGroup = new QGroupBox("Camera Device");
    auto* deviceLayout = new QVBoxLayout(deviceGroup);

    auto* deviceRow = new QHBoxLayout();
    deviceCombo_ = new QComboBox();
    refreshBtn_ = new QPushButton("Refresh");
    deviceRow->addWidget(deviceCombo_, 1);
    deviceRow->addWidget(refreshBtn_);
    deviceLayout->addLayout(deviceRow);

    resolutionCombo_ = new QComboBox();
    deviceLayout->addWidget(resolutionCombo_);

    // High FPS mode checkbox
    highFpsCheck_ = new QCheckBox("High FPS Mode (60fps)");
    highFpsCheck_->setToolTip("Use lower resolution for higher frame rate (60fps).\nBest for smooth scanning.");
    highFpsCheck_->setChecked(true);  // Default ON for smooth scanning
    deviceLayout->addWidget(highFpsCheck_);

    auto* btnRow = new QHBoxLayout();
    connectBtn_ = new QPushButton("Connect");
    connectBtn_->setProperty("cssClass", "primary");
    connectBtn_->setMinimumHeight(32);

    btnRow->addWidget(connectBtn_);
    deviceLayout->addLayout(btnRow);

    layout->addWidget(deviceGroup);

    // Preview area
    auto* previewGroup = new QGroupBox("Live Preview");
    auto* previewLayout = new QVBoxLayout(previewGroup);

    previewLabel_ = new QLabel();
    previewLabel_->setMinimumSize(320, 240);
    previewLabel_->setAlignment(Qt::AlignCenter);
    previewLabel_->setStyleSheet("background-color: #0d1117; border: 1px solid #21262d; border-radius: 6px;");
    previewLabel_->setText("No camera connected");
    previewLayout->addWidget(previewLabel_);

    // Status row with FPS
    auto* statusRow = new QHBoxLayout();
    statusLabel_ = new QLabel("Status: Disconnected");
    fpsLabel_ = new QLabel("FPS: --");
    fpsLabel_->setStyleSheet("color: #80a880; font-weight: bold;");
    statusRow->addWidget(statusLabel_);
    statusRow->addStretch();
    statusRow->addWidget(fpsLabel_);
    previewLayout->addLayout(statusRow);

    // USB warning label (hidden by default)
    usbWarningLabel_ = new QLabel();
    usbWarningLabel_->setStyleSheet(
        "color: #c0a060; background-color: #302a20; padding: 6px; "
        "border-radius: 4px; border: 1px solid #484030;");
    usbWarningLabel_->setWordWrap(true);
    usbWarningLabel_->setVisible(false);
    previewLayout->addWidget(usbWarningLabel_);

    histogram_ = new HistogramWidget();
    previewLayout->addWidget(histogram_);

    // White balance buttons row
    auto* wbRow = new QHBoxLayout();
    autoWbBtn_ = new QPushButton("Auto White Balance");
    autoWbBtn_->setToolTip("One-shot auto enhance: white balance + brightness + sharpening");
    autoWbBtn_->setMinimumHeight(26);
    resetWbBtn_ = new QPushButton("Reset WB");
    resetWbBtn_->setToolTip("Reset white balance, brightness and sharpening");
    resetWbBtn_->setMinimumHeight(26);
    wbRow->addWidget(autoWbBtn_);
    wbRow->addWidget(resetWbBtn_);
    previewLayout->addLayout(wbRow);

    layout->addWidget(previewGroup, 1);

    // Connections
    connect(refreshBtn_, &QPushButton::clicked, this, &CameraPreview::onRefreshDevices);
    connect(connectBtn_, &QPushButton::clicked, this, [this]() {
        if (isConnected_) {
            disconnectCamera();
        } else {
            connectCamera();
        }
    });
    connect(deviceCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &CameraPreview::onDeviceSelected);
    connect(resolutionCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &CameraPreview::onResolutionChanged);
    connect(highFpsCheck_, &QCheckBox::toggled, this, &CameraPreview::onHighFpsToggled);

    connect(autoWbBtn_, &QPushButton::clicked, this, [this]() {
        if (!isConnected_ || lastFrame_.empty()) return;

        // 1. White balance — hardware first, Gray World fallback
        bool hwOk = camera_->triggerAutoWhiteBalance();
        if (hwOk) {
            wbGainR_ = wbGainG_ = wbGainB_ = 1.0;
        } else {
            std::vector<cv::Mat> ch;
            cv::split(lastFrame_, ch);
            double mB = cv::mean(ch[0])[0];
            double mG = cv::mean(ch[1])[0];
            double mR = cv::mean(ch[2])[0];
            if (mR > 1 && mG > 1 && mB > 1) {
                wbGainR_ = std::max(0.5, std::min(3.0, mG / mR));
                wbGainG_ = 1.0;
                wbGainB_ = std::max(0.5, std::min(3.0, mG / mB));
            }
        }

        // 2. Auto brightness — target mean luminance 180 (bright background for microscopy)
        cv::Mat gray;
        cv::cvtColor(lastFrame_, gray, cv::COLOR_BGR2GRAY);
        double meanLum = cv::mean(gray)[0];
        if (meanLum > 5.0)
            brightnessScale_ = std::max(0.5, std::min(3.0, 180.0 / meanLum));

        // 3. Start enhance ramp: brightness + sharpness both increase gradually (2 s)
        brightnessScale_ = 1.0;          // reset to neutral — ramp will carry it to target
        sharpenStrength_ = 0.0;          // reset to no sharpening
        sharpenTarget_   = 0.6;          // target sharpening strength
        enhanceStep_     = 0;
        enhanceRampTimer_->start();
    });

    connect(resetWbBtn_, &QPushButton::clicked, this, [this]() {
        enhanceRampTimer_->stop();
        wbGainR_ = wbGainG_ = wbGainB_ = 1.0;
        brightnessScale_  = 1.0;
        sharpenStrength_  = 0.0;
        brightnessTarget_ = 1.0;
        sharpenTarget_    = 0.0;
        enhanceStep_      = 0;
    });
}

void CameraPreview::onHighFpsToggled(bool enabled) {
    // Auto-select resolution based on FPS mode
    if (!isConnected_ && resolutionCombo_->count() > 0) {
        if (enabled) {
            // Select lowest resolution for highest FPS
            int lastIndex = resolutionCombo_->count() - 1;
            if (lastIndex >= 0) {
                resolutionCombo_->setCurrentIndex(lastIndex);
                std::cout << "High FPS mode: selected lowest resolution (index " << lastIndex << ")" << std::endl;
            }
        } else {
            // Select highest resolution
            resolutionCombo_->setCurrentIndex(0);
            std::cout << "Quality mode: selected highest resolution (index 0)" << std::endl;
        }
    }
}

void CameraPreview::updateDeviceList() {
    // Synchronous version - kept for compatibility but prefer async
    updateDeviceListAsync();
}

void CameraPreview::updateDeviceListAsync() {
    if (isEnumerating_) return;

    isEnumerating_ = true;
    deviceCombo_->clear();
    deviceCombo_->addItem("Scanning for cameras...");
    connectBtn_->setEnabled(false);
    refreshBtn_->setEnabled(false);
    statusLabel_->setText("Status: Detecting cameras...");

    // Run enumeration in background thread
    QFuture<std::vector<wsi::CameraDevice>> future = QtConcurrent::run([]() {
        return wsi::CameraAcquisition::enumerateDevices();
    });
    deviceWatcher_->setFuture(future);
}

void CameraPreview::onDeviceEnumerationFinished() {
    isEnumerating_ = false;
    refreshBtn_->setEnabled(true);

    // Cache the devices to avoid re-enumeration
    cachedDevices_ = deviceWatcher_->result();

    deviceCombo_->clear();
    usbWarningLabel_->setVisible(false);

    for (const auto& device : cachedDevices_) {
        QString displayName = QString::fromStdString(device.name);

        // Add USB info to device name
        if (device.isUSB3) {
            if (device.isUSB3OverUSB2) {
                displayName += " [USB 2.0!]";
            } else {
                displayName += " [USB 3.0]";
            }
        }

        deviceCombo_->addItem(displayName, device.index);

        // Show warning if USB 3.0 camera on USB 2.0 port
        if (device.isUSB3OverUSB2) {
            usbWarningLabel_->setText(QString::fromUtf8(
                "⚠ Camera USB 3.0 đang kết nối qua cổng USB 2.0!\n"
                "FPS sẽ bị giới hạn. Hãy cắm vào cổng USB 3.0 (màu xanh) để đạt hiệu suất tối đa."));
            usbWarningLabel_->setVisible(true);
        }
    }

    if (cachedDevices_.empty()) {
        deviceCombo_->addItem("No cameras found");
        connectBtn_->setEnabled(false);
        statusLabel_->setText("Status: No cameras detected");
    } else {
        connectBtn_->setEnabled(true);
        statusLabel_->setText("Status: Ready");
        updateResolutionList();
    }
}

void CameraPreview::updateResolutionList() {
    resolutionCombo_->clear();

    int deviceIndex = deviceCombo_->currentData().toInt();

    // Find the device in our cache (no re-enumeration!)
    const wsi::CameraDevice* targetDevice = nullptr;
    for (const auto& dev : cachedDevices_) {
        if (dev.index == deviceIndex) {
            targetDevice = &dev;
            break;
        }
    }

    if (!targetDevice) {
        resolutionCombo_->addItem("Default");
        std::cout << "No device found, using default resolution" << std::endl;
        return;
    }

#ifdef HAVE_TOUPCAM
    // For ToupCam, use cached resolution info
    if (targetDevice->backend == wsi::CameraBackend::ToupCam) {
        std::cout << "ToupCam device detected, loading native resolutions..." << std::endl;

        // Get ToupCam index within ToupCam devices
        int toupIndex = 0;
        for (const auto& dev : cachedDevices_) {
            if (dev.index == deviceIndex) break;
            if (dev.backend == wsi::CameraBackend::ToupCam) toupIndex++;
        }

        // Get resolutions directly (fast - no device re-enum)
        auto resolutions = wsi::ToupCamAcquisition::getResolutions(toupIndex);
        std::cout << "Found " << resolutions.size() << " resolutions for ToupCam:" << std::endl;

        for (size_t i = 0; i < resolutions.size(); ++i) {
            QString text = QString("%1x%2")
                .arg(resolutions[i].width)
                .arg(resolutions[i].height);
            resolutionCombo_->addItem(text);
            std::cout << "  [" << i << "] " << resolutions[i].width << "x" << resolutions[i].height << std::endl;
        }

        // Auto-select resolution based on High FPS mode checkbox
        if (highFpsCheck_->isChecked()) {
            // High FPS mode: select lowest resolution (last index) for 60fps
            int lastIndex = static_cast<int>(resolutions.size()) - 1;
            if (lastIndex >= 0) {
                resolutionCombo_->setCurrentIndex(lastIndex);
                std::cout << "High FPS mode: selected lowest resolution index " << lastIndex << " for 60fps" << std::endl;
            }
        } else {
            // Quality mode: select highest resolution (index 0)
            resolutionCombo_->setCurrentIndex(0);
            std::cout << "Quality mode: selected highest resolution index 0" << std::endl;
        }
    } else
#endif
    {
        // DirectShow or fallback - just show common resolutions
        std::cout << "DirectShow device, using standard resolutions" << std::endl;
        resolutionCombo_->addItem("Default (auto)");
        resolutionCombo_->addItem("640x480");
        resolutionCombo_->addItem("1280x720");
        resolutionCombo_->addItem("1920x1080");
    }

    if (resolutionCombo_->count() == 0) {
        resolutionCombo_->addItem("Default");
    }
}

void CameraPreview::onRefreshDevices() {
    updateDeviceListAsync();
}

void CameraPreview::onDeviceSelected(int index) {
    Q_UNUSED(index);
    if (!isConnected_) {
        updateResolutionList();
    }
}

void CameraPreview::onResolutionChanged(int index) {
    Q_UNUSED(index);
    // Resolution will be applied when connecting
}

void CameraPreview::connectCamera() {
    int deviceIndex = deviceCombo_->currentData().toInt();
    int resolutionIndex = resolutionCombo_->currentIndex();

    // Find device to check backend
    const wsi::CameraDevice* targetDevice = nullptr;
    for (const auto& dev : cachedDevices_) {
        if (dev.index == deviceIndex) {
            targetDevice = &dev;
            break;
        }
    }

    std::cout << "Connecting to device " << deviceIndex
              << " with resolution index " << resolutionIndex << std::endl;

    if (camera_->open(deviceIndex)) {
        // Apply selected resolution (works for ToupCam)
        if (resolutionIndex >= 0) {
            bool resChanged = camera_->setResolutionIndex(resolutionIndex);
            std::cout << "Resolution change " << (resChanged ? "succeeded" : "not applicable") << std::endl;
        }

        isConnected_ = true;
        connectBtn_->setText("Disconnect");
        connectBtn_->setProperty("cssClass", "danger");
        connectBtn_->style()->unpolish(connectBtn_);
        connectBtn_->style()->polish(connectBtn_);

        // Show current resolution in status (re-read after resolution change)
        auto format = camera_->getCurrentFormat();
        QString backendInfo = "";
#ifdef HAVE_TOUPCAM
        if (targetDevice && targetDevice->backend == wsi::CameraBackend::ToupCam) {
            backendInfo = " [ToupCam]";
        }
#endif
        statusLabel_->setText(QString("Connected: %1x%2%3")
            .arg(format.width)
            .arg(format.height)
            .arg(backendInfo));

        std::cout << "Camera connected: " << format.width << "x" << format.height << std::endl;

        previewTimer_->start(16); // ~60 fps polling rate for smoother preview

        emit connected();
    } else {
        statusLabel_->setText("Failed to connect");
    }
}

void CameraPreview::disconnectCamera() {
    previewTimer_->stop();
    camera_->close();

    fovROI_ = cv::Rect();  // reset so it's re-detected on next connect
    isConnected_ = false;
    connectBtn_->setText("Connect");
    connectBtn_->setProperty("cssClass", "primary");
    connectBtn_->style()->unpolish(connectBtn_);
    connectBtn_->style()->polish(connectBtn_);
    statusLabel_->setText("Disconnected");
    previewLabel_->setText("No camera connected");

    emit disconnected();
}

void CameraPreview::captureFrame() {
    if (!isConnected_) return;

    cv::Mat frame;
    if (camera_->grabFrame(frame) && !frame.empty()) {
        emit frameCaptured();
    }
}

void CameraPreview::updatePreview() {
    if (!isConnected_) return;

    cv::Mat frame;
    if (camera_->grabFrame(frame) && !frame.empty()) {
        lastFrame_ = frame.clone();

        // Apply software white balance if any gain differs from 1.0
        cv::Mat display = frame;
        if (wbGainR_ != 1.0 || wbGainG_ != 1.0 || wbGainB_ != 1.0) {
            display = frame.clone();
            std::vector<cv::Mat> ch;
            cv::split(display, ch);  // B, G, R
            ch[0].convertTo(ch[0], -1, wbGainB_);
            ch[1].convertTo(ch[1], -1, wbGainG_);
            ch[2].convertTo(ch[2], -1, wbGainR_);
            cv::merge(ch, display);
        }

        // Apply auto brightness
        if (brightnessScale_ != 1.0) {
            if (display.data == frame.data) display = frame.clone();
            display.convertTo(display, -1, brightnessScale_, 0);
        }

        // Apply sharpening (unsharp mask)
        if (sharpenStrength_ > 0.0) {
            if (display.data == frame.data) display = frame.clone();
            cv::Mat blurred;
            cv::GaussianBlur(display, blurred, cv::Size(0, 0), 2.0);
            cv::addWeighted(display, 1.0 + sharpenStrength_, blurred, -sharpenStrength_, 0, display);
        }

        // Detect FOV ROI (cached after first frame) and crop for signal/histogram
        cv::Mat cropped = wsi::cropToFOV(display, fovROI_);

        // Show full frame in preview with green rectangle overlay marking the FOV crop area
        cv::Mat previewFrame = display.clone();
        if (!fovROI_.empty()) {
            cv::rectangle(previewFrame, fovROI_, cv::Scalar(0, 255, 0), 2);
        }

        QImage img = matToQImage(previewFrame);
        QPixmap pixmap = QPixmap::fromImage(img);
        pixmap = pixmap.scaled(previewLabel_->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
        previewLabel_->setPixmap(pixmap);

        histogram_->updateFrame(cropped);

        // Compute blur score (Laplacian variance)
        double blurScore = 0.0;
        {
            cv::Mat gray, lap;
            cv::cvtColor(display, gray, cv::COLOR_BGR2GRAY);
            cv::Laplacian(gray, lap, CV_64F);
            cv::Scalar mean, stddev;
            cv::meanStdDev(lap, mean, stddev);
            blurScore = stddev[0] * stddev[0];
        }

        // Forward full frame (with green FOV overlay) to scanning canvas for live preview
        emit frameReady(previewFrame, static_cast<double>(previewFrame.cols), static_cast<double>(previewFrame.rows), blurScore);

        // Update FPS display
        double fps = camera_->getActualFps();
        fpsLabel_->setText(QString("FPS: %1").arg(fps, 0, 'f', 1));

        if (fps >= 25.0) {
            fpsLabel_->setStyleSheet("color: #4CAF50; font-weight: bold;");
        } else if (fps >= 15.0) {
            fpsLabel_->setStyleSheet("color: #FF9800; font-weight: bold;");
        } else {
            fpsLabel_->setStyleSheet("color: #F44336; font-weight: bold;");
        }

        emit frameCaptured();
    }
}

void CameraPreview::onEnhanceRampTick() {
    enhanceStep_++;

    // Ease-out curve: t goes 0→1, progress = 1-(1-t)^2 (fast start, gentle finish)
    double t = static_cast<double>(enhanceStep_) / kEnhanceSteps;
    if (t > 1.0) t = 1.0;
    double progress = 1.0 - (1.0 - t) * (1.0 - t);

    // Interpolate both values from neutral → target
    brightnessScale_ = 1.0 + (brightnessTarget_ - 1.0) * progress;
    sharpenStrength_ = sharpenTarget_ * progress;

    if (enhanceStep_ >= kEnhanceSteps) {
        brightnessScale_ = brightnessTarget_;
        sharpenStrength_ = sharpenTarget_;
        enhanceRampTimer_->stop();
    }
}

QImage CameraPreview::matToQImage(const cv::Mat& mat) {
    if (mat.type() == CV_8UC3) {
        cv::Mat rgb;
        cv::cvtColor(mat, rgb, cv::COLOR_BGR2RGB);
        return QImage(rgb.data, rgb.cols, rgb.rows, rgb.step, QImage::Format_RGB888).copy();
    } else if (mat.type() == CV_8UC1) {
        return QImage(mat.data, mat.cols, mat.rows, mat.step, QImage::Format_Grayscale8).copy();
    }
    return QImage();
}
