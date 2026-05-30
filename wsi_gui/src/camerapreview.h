#pragma once

#include <QWidget>
#include <QLabel>
#include <QGroupBox>
#include <QComboBox>
#include <QPushButton>
#include <QCheckBox>
#include <QTimer>
#include <QFutureWatcher>
#include <opencv2/opencv.hpp>
#include <vector>
#include <camera_acquisition.h>  // For CameraDevice struct
#include <preprocess.h>
#include "histogram_widget.h"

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
    // Emits display frame (BGR) + native camera resolution + blur score for live canvas overlay
    void frameReady(cv::Mat frame, double worldW, double worldH, double blurScore);
    // Emitted when white balance / brightness changes so the scan canvas can sync colors
    void colorCorrectionChanged(double gainR, double gainG, double gainB, double brightness);

public slots:
    void connectCamera();
    void disconnectCamera();
    void captureFrame();

    // Called by MainWindow to sync pipeline's detected FOV crop to this preview
    void setFovROI(const cv::Rect& roi) { if (!roi.empty()) fovROI_ = roi; }

    // Apply current WB gains + brightness + sharpness to any frame (used by GL canvas)
    cv::Mat applyDisplayProcessing(const cv::Mat& src) const;

private slots:
    void onRefreshDevices();
    void onDeviceSelected(int index);
    void onResolutionChanged(int index);
    void onHighFpsToggled(bool enabled);
    void updatePreview();
    void onDeviceEnumerationFinished();
    void onEnhanceRampTick();

private:
    void setupUI();
    void retranslateUi();
    void updateDeviceList();
    void updateDeviceListAsync();
    void updateResolutionList();
    QImage matToQImage(const cv::Mat& mat);

    wsi::CameraAcquisition* camera_;

    // UI elements
    QGroupBox* deviceGroup_;
    QGroupBox* previewGroup_;
    QComboBox* deviceCombo_;
    QComboBox* resolutionCombo_;
    QCheckBox* highFpsCheck_;
    QPushButton* connectBtn_;
    QPushButton* refreshBtn_;
    QLabel* previewLabel_;
    QLabel* statusLabel_;
    QLabel* fpsLabel_;
    QLabel* usbWarningLabel_;
    HistogramWidget* histogram_;

    // Preview timer
    QTimer* previewTimer_;

    // Enhance ramp: every 50ms tick, both brightness & sharpness step toward target
    QTimer* enhanceRampTimer_ = nullptr;
    int     enhanceStep_      = 0;
    static constexpr int kEnhanceSteps = 40; // 40 × 50ms = 2 s
    double brightnessTarget_  = 1.0;
    double sharpenTarget_     = 0.0;

    // Async device enumeration
    QFutureWatcher<std::vector<wsi::CameraDevice>>* deviceWatcher_ = nullptr;
    std::vector<wsi::CameraDevice> cachedDevices_;  // Cache to avoid re-enumeration

    bool isConnected_ = false;
    bool isEnumerating_ = false;

    // Cached circular FOV bounding rect (detected once, reused for speed)
    // Also set externally via setFovROI() from MainWindow when pipeline detects it.
    cv::Rect fovROI_;

    // Last raw frame (for software AWB calculation)
    cv::Mat lastFrame_;


    // Currently applied enhance values (ramped gradually toward targets)
    double brightnessScale_ = 1.0;
    double sharpenStrength_ = 0.0;
};
