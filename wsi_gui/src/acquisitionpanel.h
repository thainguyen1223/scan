#pragma once

#include <QWidget>
#include <QPushButton>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QGroupBox>
#include <QCheckBox>
#include <QSlider>
#include <QProgressBar>
#include <QLabel>
#include <QTimer>
#include <QThread>
#include <memory>
#include <opencv2/core.hpp>
#include <stitcher_pipeline.h>

namespace wsi {
    class CameraAcquisition;
    class StitchingCanvas;
    class ManualStitcher;
    class FlatFieldCalibration;
    struct StitchResult;
    struct ManualStitcherConfig;
}

class StitchWorker;

class AcquisitionPanel : public QWidget {
    Q_OBJECT

public:
    AcquisitionPanel(wsi::CameraAcquisition* camera, wsi::StitchingCanvas* canvas, QWidget* parent = nullptr);
    ~AcquisitionPanel();

    void setStartEnabled(bool enabled);
    bool isStartEnabled() const;

    // Update status labels from live preview frames (before scanning starts)
    void updatePreviewStatus(double blurScore, double movement, double confidence);

signals:
    void started();
    void progress(int current, int total);
    void completed();
    void error(const QString& message);
    void previewUpdated(const QImage& preview);
    void liveFrameUpdated(const QImage& frame, double posX, double posY, double scale);
    void backgroundUpdated(const QImage& background, double originX, double originY, double worldScale);
    void requestFrame();
    void configChanged();
    void resetRequested();

public slots:
    void startScanning();
    void stopScanning();
    void resetCanvas();
    void setCalibration(wsi::FlatFieldCalibration* calibration);

    // Update status from new StitcherPipeline (called by MainWindow)
    void updatePipelineStatus(const wsi::PipelineStatus& status);

    // Return a PipelineConfig populated from the current GUI spinbox values
    wsi::PipelineConfig toPipelineConfig() const;

private slots:
    void onStitchResult(bool captured, bool tooBlurry, bool notEnoughMove,
                        bool tooMuchMove, bool matchFailed,
                        double blurScore, double movement, int matchCount,
                        double posX, double posY, int tileCount);
    void onCanvasUpdate(const QImage& preview, double originX, double originY, double worldScale);
    void onLiveFrame(const QImage& frame, double posX, double posY, double scale);
    void updateConfig();

private:
    void setupUI();
    void retranslateUi();
    void updateStatusDisplay(const QString& status, const QString& color = "white");
    void configureForScanning();

    wsi::CameraAcquisition* camera_;
    wsi::StitchingCanvas* canvas_;
    std::unique_ptr<wsi::ManualStitcher> stitcher_;

    // Worker thread
    QThread* workerThread_ = nullptr;
    StitchWorker* worker_ = nullptr;

    // Group boxes (needed for retranslation)
    QGroupBox* settingsGroup_;
    QGroupBox* postProcessGroup_;
    QGroupBox* controlGroup_;
    QGroupBox* statusGroup_;

    // Form-row labels (needed for retranslation)
    QLabel* blurThresholdLbl_;
    QLabel* minMovementLbl_;
    QLabel* maxMovementLbl_;
    QLabel* minMatchesLbl_;
    QLabel* brightnessLbl_;
    QLabel* contrastLbl_;
    QLabel* saturationLbl_;
    QLabel* statusRowLbl_;
    QLabel* blurScoreRowLbl_;
    QLabel* movementRowLbl_;
    QLabel* matchesRowLbl_;
    QLabel* positionRowLbl_;
    QLabel* tilesCapturedRowLbl_;

    // UI elements - Settings
    QDoubleSpinBox* blurThreshold_;
    QDoubleSpinBox* minMovement_;
    QDoubleSpinBox* maxMovement_;
    QSpinBox* minMatches_;
    // Grid snap
    QCheckBox*      gridSnapCheck_;
    QDoubleSpinBox* gridOverlapSpin_;
    QLabel*         gridSnapLbl_;
    QLabel*         gridOverlapLbl_;

    // UI elements - Post-processing
    QSlider* brightnessSlider_;
    QSlider* contrastSlider_;
    QSlider* saturationSlider_;
    QLabel* brightnessValueLabel_;
    QLabel* contrastValueLabel_;
    QLabel* saturationValueLabel_;
    QPushButton* resetPostProcessBtn_;

    // UI elements - Control
    QPushButton* startBtn_;
    QPushButton* stopBtn_;
    QPushButton* resetBtn_;

    // UI elements - Status
    QLabel* statusLabel_;
    QLabel* blurLabel_;
    QLabel* movementLabel_;
    QLabel* matchesLabel_;
    QLabel* positionLabel_;
    QLabel* tilesLabel_;

    // State
    QTimer* frameTimer_;
    bool isRunning_ = false;

    // Flat-field calibration
    wsi::FlatFieldCalibration* calibration_ = nullptr;
};

// Worker class for background processing
class StitchWorker : public QObject {
    Q_OBJECT

public:
    StitchWorker(wsi::CameraAcquisition* camera, wsi::ManualStitcher* stitcher);

    void setCalibration(wsi::FlatFieldCalibration* calibration) { calibration_ = calibration; }

public slots:
    void start();
    void stop();
    void processFrame();

signals:
    void resultReady(bool captured, bool tooBlurry, bool notEnoughMove,
                     bool tooMuchMove, bool matchFailed,
                     double blurScore, double movement, int matchCount,
                     double posX, double posY, int tileCount);
    void canvasUpdated(const QImage& preview, double originX, double originY, double worldScale);
    void liveFrameReady(const QImage& frame, double posX, double posY, double scale);
    void finished();

private:
    wsi::CameraAcquisition* camera_;
    wsi::ManualStitcher* stitcher_;
    wsi::FlatFieldCalibration* calibration_ = nullptr;
    bool running_ = false;
    QTimer* timer_ = nullptr;
    int frameSkipCounter_ = 0;
    cv::Mat lastProcessedFrame_;  // For frame difference detection (performance optimization)
    cv::Rect fovROI_;             // Cached circular FOV bounding rect (auto-detected once)
};
