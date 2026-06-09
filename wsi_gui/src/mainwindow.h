#pragma once

#include <QMainWindow>
#include <QAction>
#include <QDockWidget>
#include <QPushButton>
#include <QStatusBar>
#include <QProgressBar>
#include <QLabel>
#include <QTimer>
#include <QImage>
#include <QStackedWidget>
#include <QMenu>
#include <memory>
#include <atomic>
#include <scan_controller.h>
#include <auto_stage.h>
#include <stage_config.h>
#include <preprocess.h>
#include <tile_pyramid.h>
#include <stitcher_pipeline.h>
#include <opencv2/opencv.hpp>
#include <QtConcurrent>
#include "acquisitionpanel.h"


class CameraPreview;
class StageControl;
class AcquisitionPanel;
class ImageViewer;
class ScanningCanvas;
class GlTileRenderer;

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
    void onHelpContent();

    void onCameraConnected();
    void onCameraDisconnected();
    void onFrameCaptured();

    void onAcquisitionStarted();
    void onAcquisitionProgress(int current, int total);
    void onAcquisitionCompleted();
    void onAcquisitionReset();
    void onAcquisitionError(const QString& error);
    void onPreviewUpdated(const QImage& preview);
    void onLiveFrameUpdated(const QImage& frame, double posX, double posY, double scale);
    void onBackgroundUpdated(const QImage& background, double originX, double originY, double worldScale);

    // New pipeline slots
    void onPipelineStatusUpdated(wsi::PipelineStatus status);
    void onPipelineLiveFrame(cv::Mat frame, double worldX, double worldY, double worldW, double worldH, double blurScore);
    void onPipelineError(QString message);

    void onStartScan();
    void onStageSettings();
    void updateStatusBar();
    void onPreviewFrame(cv::Mat frame, double worldW, double worldH, double blurScore);

private:
    void createActions();
    void createMenus();
    void createToolBars();
    void createDockWidgets();
    void createStatusBar();
    void loadSettings();
    void saveSettings();
    void retranslateUi();

    // Central widgets
    QStackedWidget* centralStack_;
    ImageViewer* imageViewer_;
    ScanningCanvas* scanningCanvas_;     // Legacy (kept for fallback)
    GlTileRenderer* glRenderer_;         // New OpenGL renderer

    // Menus
    QMenu* fileMenu_  = nullptr;
    QMenu* viewMenu_  = nullptr;
    QMenu* toolsMenu_ = nullptr;
    QMenu* helpMenu_  = nullptr;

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
    QLabel* coordLabel_;

    // Language toggle button (toolbar)
    QPushButton* langToggleBtn_ = nullptr;

    // Menu actions (needed for retranslation)
    QAction* newAction_        = nullptr;
    QAction* openAction_       = nullptr;
    QAction* saveAction_       = nullptr;
    QAction* importAction_     = nullptr;
    QAction* exportAction_     = nullptr;
    QAction* exitAction_       = nullptr;
    QAction* restoreAllAction_ = nullptr;
    QAction* startScanAction_  = nullptr;
    QAction* calibrationAction_= nullptr;
    QAction* settingsAction_   = nullptr;
    QAction* helpContentAction_= nullptr;
    QAction* aboutAction_      = nullptr;
    QAction* aboutQtAction_    = nullptr;
    // Toolbar actions
    QAction* tbNewAct_   = nullptr;
    QAction* tbOpenAct_  = nullptr;
    QAction* tbSaveAct_  = nullptr;
    QAction* tbImportAct_= nullptr;
    QAction* tbExportAct_= nullptr;
    QAction* tbScanAct_  = nullptr;

    // Core components
    std::unique_ptr<wsi::CameraAcquisition> camera_;
    std::unique_ptr<wsi::StitchingCanvas> canvas_;          // Legacy
    std::unique_ptr<wsi::TilePyramid> pyramid_;             // New tile pyramid
    std::unique_ptr<wsi::StitcherPipeline> pipeline_;       // New async pipeline
    std::unique_ptr<wsi::ScanController> scanController_;   // auto stage controller

    // Flat-field calibration
    wsi::FlatFieldCalibration calibration_;

    // DIY Stage configuration
    wsi::StageHardwareConfig stageConfig_;
    bool stageConfigured_ = false;

    // State
    QString currentProjectPath_;
    bool isAcquiring_ = false;

    // Preview-mode phase correlation (for live status before scanning)
    cv::Mat previewPrevGray_;
    cv::Mat previewHann_;

    // Last known scan position — used to anchor preview frame near scanned tiles
    cv::Point2d lastScanPos_{0, 0};

    // Tracks whether tracking was lost after scanning stopped, so we can
    // re-enable followCamera when tracking re-establishes (camera reached a new area).
    bool postScanTrackingWasLost_ = false;

    // Cached FOV bounding rect for preview crop (same as pipeline's fovROI_)
    cv::Rect previewFovROI_;

    // Timers
    QTimer* statusTimer_;
};
