#pragma once

#include <QWidget>
#include <QLabel>
#include <QComboBox>
#include <QPushButton>
#include <QTimer>
#include <opencv2/opencv.hpp>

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
    void updatePreview();

private:
    void setupUI();
    void updateDeviceList();
    void updateResolutionList();
    QImage matToQImage(const cv::Mat& mat);

    wsi::CameraAcquisition* camera_;

    // UI elements
    QComboBox* deviceCombo_;
    QComboBox* resolutionCombo_;
    QPushButton* connectBtn_;
    QPushButton* refreshBtn_;
    QLabel* previewLabel_;
    QLabel* statusLabel_;

    // Preview timer
    QTimer* previewTimer_;

    bool isConnected_ = false;
};
