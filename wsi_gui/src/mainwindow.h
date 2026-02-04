#pragma once

#include <QMainWindow>
#include <QDockWidget>
#include <QStatusBar>
#include <QProgressBar>
#include <QLabel>
#include <QTimer>
#include <QImage>
#include <QStackedWidget>
#include <memory>
#include <scan_controller.h>
#include <auto_stage.h>
#include <stage_config.h>
#include <preprocess.h>
#include <opencv2/opencv.hpp>
#include <QtConcurrent>


class CameraPreview;
class StageControl;
class AcquisitionPanel;
class ImageViewer;
class ScanningCanvas;

namespace wsi {
    class CameraAcquisition;
    class StitchingCanvas;
}

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow();

protected:
    void closeEvent(QCloseEvent* event) override;

private slots:
    void onNewProject();
    void onOpenProject();
    void onSaveProject();
    void onImportLandingMed();
    void onExport();
    void onSettings();
    void onCalibration();
    void onAbout();

    void onCameraConnected();
    void onCameraDisconnected();
    void onFrameCaptured();

    void onAcquisitionStarted();
    void onAcquisitionProgress(int current, int total);
    void onAcquisitionCompleted();
    void onAcquisitionError(const QString& error);
    void onPreviewUpdated(const QImage& preview);
    void onLiveFrameUpdated(const QImage& frame, double posX, double posY, double scale);
    void onBackgroundUpdated(const QImage& background);

    void onStartScan();
    void onStageSettings();
    void updateStatusBar();

private:
    void createActions();
    void createMenus();
    void createToolBars();
    void createDockWidgets();
    void createStatusBar();
    void loadSettings();
    void saveSettings();

    // Central widgets
    QStackedWidget* centralStack_;
    ImageViewer* imageViewer_;
    ScanningCanvas* scanningCanvas_;

    // Dock widgets
    QDockWidget* cameraDock_;
    QDockWidget* stageDock_;
    QDockWidget* acquisitionDock_;

    // Panels
    CameraPreview* cameraPreview_;
    StageControl* stageControl_;
    AcquisitionPanel* acquisitionPanel_;

    // Status bar widgets
    QLabel* statusLabel_;
    QProgressBar* progressBar_;
    QLabel* fpsLabel_;
    QLabel* memoryLabel_;

    // Core components
    std::unique_ptr<wsi::CameraAcquisition> camera_;
    std::unique_ptr<wsi::StitchingCanvas> canvas_;
    std::unique_ptr<wsi::ScanController> scanController_; // auto stage controller

    // Flat-field calibration
    wsi::FlatFieldCalibration calibration_;

    // DIY Stage configuration
    wsi::StageHardwareConfig stageConfig_;
    bool stageConfigured_ = false;

    // State
    QString currentProjectPath_;
    bool isAcquiring_ = false;

    // Timers
    QTimer* statusTimer_;
};
