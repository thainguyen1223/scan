#pragma once

#include <QWidget>
#include <QLabel>
#include <QComboBox>
#include <QPushButton>
#include <QCheckBox>
#include <QTimer>
#include <QFutureWatcher>
#include <opencv2/opencv.hpp>
#include <vector>
#include <camera_acquisition.h>  // For CameraDevice struct

namespace wsi {
    class CameraAcquisition;
}

class CameraPreview : public QWidget {
    Q_OBJECT

public:
    explicit CameraPreview(wsi::CameraAcquisition* camera, QWidget* parent = nullptr);
    ~CameraPreview();

signals:
    void connected();
    void disconnected();
    void frameCaptured();

public slots:
    void connectCamera();
    void disconnectCamera();
    void captureFrame();

private slots:
    void onRefreshDevices();
    void onDeviceSelected(int index);
    void onResolutionChanged(int index);
    void onHighFpsToggled(bool enabled);
    void updatePreview();
    void onDeviceEnumerationFinished();

private:
    void setupUI();
    void updateDeviceList();
    void updateDeviceListAsync();
    void updateResolutionList();
    QImage matToQImage(const cv::Mat& mat);

    wsi::CameraAcquisition* camera_;

    // UI elements
    QComboBox* deviceCombo_;
    QComboBox* resolutionCombo_;
    QCheckBox* highFpsCheck_;  // 60fps mode - uses lower resolution
    QPushButton* connectBtn_;
    QPushButton* refreshBtn_;
    QLabel* previewLabel_;
    QLabel* statusLabel_;
    QLabel* fpsLabel_;       // Show real-time FPS
    QLabel* usbWarningLabel_; // USB 2.0 warning

    // Preview timer
    QTimer* previewTimer_;

    // Async device enumeration
    QFutureWatcher<std::vector<wsi::CameraDevice>>* deviceWatcher_ = nullptr;
    std::vector<wsi::CameraDevice> cachedDevices_;  // Cache to avoid re-enumeration

    bool isConnected_ = false;
    bool isEnumerating_ = false;
};
