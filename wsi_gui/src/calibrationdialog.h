#pragma once

#include <QDialog>
#include <QLabel>
#include <QPushButton>
#include <QProgressBar>
#include <QTimer>
#include <QCheckBox>
#include <memory>
#include <preprocess.h>

namespace wsi {
    class CameraAcquisition;
}

class CalibrationDialog : public QDialog {
    Q_OBJECT

public:
    explicit CalibrationDialog(wsi::CameraAcquisition* camera, QWidget* parent = nullptr);
    ~CalibrationDialog();

    // Get the computed calibration
    const wsi::FlatFieldCalibration& getCalibration() const { return calibration_; }
    bool hasValidCalibration() const { return calibration_.isValid(); }

signals:
    void calibrationCompleted(bool success);

private slots:
    void onCaptureFlatField();
    void onCaptureDarkField();
    void onComputeCalibration();
    void onSaveCalibration();
    void onLoadCalibration();
    void onClearFrames();
    void onTogglePreview(bool enabled);
    void updatePreview();

private:
    void setupUI();
    void updateStatus();
    QImage matToQImage(const cv::Mat& mat);

    wsi::CameraAcquisition* camera_;
    wsi::FlatFieldCalibration calibration_;

    // UI elements
    QLabel* previewLabel_;
    QLabel* flatFieldCountLabel_;
    QLabel* darkFieldCountLabel_;
    QLabel* uniformityLabel_;
    QLabel* statusLabel_;
    QLabel* instructionLabel_;

    QPushButton* captureFlatBtn_;
    QPushButton* captureDarkBtn_;
    QPushButton* computeBtn_;
    QPushButton* saveBtn_;
    QPushButton* loadBtn_;
    QPushButton* clearBtn_;
    QCheckBox* showCorrectedCheck_;

    QProgressBar* progressBar_;
    QTimer* previewTimer_;

    bool showCorrected_ = false;
    int captureCount_ = 0;
};
