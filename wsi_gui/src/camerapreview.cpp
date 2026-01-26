#include "camerapreview.h"
#include <camera_acquisition.h>

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGroupBox>
#include <QImage>
#include <QPixmap>

CameraPreview::CameraPreview(wsi::CameraAcquisition* camera, QWidget* parent)
    : QWidget(parent)
    , camera_(camera)
{
    setupUI();

    previewTimer_ = new QTimer(this);
    connect(previewTimer_, &QTimer::timeout, this, &CameraPreview::updatePreview);

    updateDeviceList();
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

    auto* btnRow = new QHBoxLayout();
    connectBtn_ = new QPushButton("Connect");
    btnRow->addWidget(connectBtn_);
    deviceLayout->addLayout(btnRow);

    layout->addWidget(deviceGroup);

    // Preview area
    auto* previewGroup = new QGroupBox("Live Preview");
    auto* previewLayout = new QVBoxLayout(previewGroup);

    previewLabel_ = new QLabel();
    previewLabel_->setMinimumSize(320, 240);
    previewLabel_->setAlignment(Qt::AlignCenter);
    previewLabel_->setStyleSheet("background-color: #1a1a1a; border: 1px solid #333;");
    previewLabel_->setText("No camera connected");
    previewLayout->addWidget(previewLabel_);

    statusLabel_ = new QLabel("Status: Disconnected");
    previewLayout->addWidget(statusLabel_);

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
}

void CameraPreview::updateDeviceList() {
    deviceCombo_->clear();

    auto devices = wsi::CameraAcquisition::enumerateDevices();
    for (const auto& device : devices) {
        deviceCombo_->addItem(QString::fromStdString(device.name), device.index);
    }

    if (devices.empty()) {
        deviceCombo_->addItem("No cameras found");
        connectBtn_->setEnabled(false);
    } else {
        connectBtn_->setEnabled(true);
        updateResolutionList();
    }
}

void CameraPreview::updateResolutionList() {
    resolutionCombo_->clear();

    int deviceIndex = deviceCombo_->currentData().toInt();
    auto formats = wsi::CameraAcquisition::getAvailableFormats(deviceIndex);

    for (const auto& format : formats) {
        QString text = QString("%1x%2 @ %3fps (%4)")
            .arg(format.width)
            .arg(format.height)
            .arg(format.fps, 0, 'f', 0)
            .arg(QString::fromStdString(format.fourcc));
        resolutionCombo_->addItem(text);
    }

    if (formats.empty()) {
        resolutionCombo_->addItem("Default");
    }
}

void CameraPreview::onRefreshDevices() {
    updateDeviceList();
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

    if (camera_->open(deviceIndex)) {
        isConnected_ = true;
        connectBtn_->setText("Disconnect");
        statusLabel_->setText("Status: Connected");
        previewTimer_->start(33); // ~30 fps

        emit connected();
    } else {
        statusLabel_->setText("Status: Failed to connect");
    }
}

void CameraPreview::disconnectCamera() {
    previewTimer_->stop();
    camera_->close();

    isConnected_ = false;
    connectBtn_->setText("Connect");
    statusLabel_->setText("Status: Disconnected");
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
        QImage img = matToQImage(frame);
        QPixmap pixmap = QPixmap::fromImage(img);
        pixmap = pixmap.scaled(previewLabel_->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
        previewLabel_->setPixmap(pixmap);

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
