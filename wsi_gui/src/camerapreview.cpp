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
    previewLabel_->setStyleSheet("background-color: #14161a; border: 1px solid #2a2c34; border-radius: 6px;");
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
        // Show full raw camera frame in preview (user expects to see the
        // complete circular FOV as output by the eyepiece optics)
        QImage img = matToQImage(frame);
        QPixmap pixmap = QPixmap::fromImage(img);
        pixmap = pixmap.scaled(previewLabel_->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
        previewLabel_->setPixmap(pixmap);

        // Update FPS display
        double fps = camera_->getActualFps();
        fpsLabel_->setText(QString("FPS: %1").arg(fps, 0, 'f', 1));

        // Color code FPS
        if (fps >= 25.0) {
            fpsLabel_->setStyleSheet("color: #4CAF50; font-weight: bold;"); // Green
        } else if (fps >= 15.0) {
            fpsLabel_->setStyleSheet("color: #FF9800; font-weight: bold;"); // Orange
        } else {
            fpsLabel_->setStyleSheet("color: #F44336; font-weight: bold;"); // Red
        }

        emit frameCaptured();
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
