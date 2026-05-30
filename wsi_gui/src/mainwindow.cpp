#include "mainwindow.h"
#include "language_manager.h"
#include "camerapreview.h"
#include "stagecontrol.h"
#include "acquisitionpanel.h"
#include "imageviewer.h"
#include "scanningcanvas.h"
#include "gl_tile_renderer.h"
#include "exportdialog.h"
#include "settingsdialog.h"
#include "calibrationdialog.h"

#ifdef HAVE_SERIAL_PORT
#include "stage_settings_dialog.h"
#include <grbl_stage.h>
#endif

#include <camera_acquisition.h>
#include <stitching_canvas.h>
#include <preprocess.h>
#include <landingmed_importer.h>
#include <stage_config.h>

#include <opencv2/imgproc.hpp>
#include <opencv2/video.hpp>

#include <QMenuBar>
#include <QToolBar>
#include <QStatusBar>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QSettings>
#include <QCloseEvent>
#include <QApplication>
#include <QImage>
#include <QWidget>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QSizePolicy>
#include <QScrollArea>
#include <QDesktopServices>
#include <QUrl>
#include <QFileInfo>

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent)
    , camera_(std::make_unique<wsi::CameraAcquisition>())
    , canvas_(std::make_unique<wsi::StitchingCanvas>())
    , pyramid_(std::make_unique<wsi::TilePyramid>())
{
    setWindowTitle("ABT Scanner");
    setMinimumSize(1200, 800);
    resize(1400, 900);

    createActions();
    createMenus();
    createToolBars();
    createDockWidgets();
    createStatusBar();

    // Central widgets - stacked for switching between modes
    centralStack_ = new QStackedWidget(this);

    imageViewer_ = new ImageViewer(this);
    scanningCanvas_ = new ScanningCanvas(this);
    glRenderer_ = new GlTileRenderer(pyramid_.get(), this);

    centralStack_->addWidget(imageViewer_);      // Index 0 - Normal view
    centralStack_->addWidget(scanningCanvas_);   // Index 1 - Legacy scanning view
    centralStack_->addWidget(glRenderer_);       // Index 2 - New OpenGL scanning view

    setCentralWidget(centralStack_);

    // Start with OpenGL renderer (new pipeline)
    centralStack_->setCurrentIndex(2);

    // Create pipeline (connects camera -> ring buffer -> stitcher -> pyramid)
    pipeline_ = std::make_unique<wsi::StitcherPipeline>(pyramid_.get(), this);

    // Connect pipeline signals to GL renderer
    connect(pipeline_.get(), &wsi::StitcherPipeline::tilesInserted,
            glRenderer_, &GlTileRenderer::onTilesInserted,
            Qt::QueuedConnection);

    connect(pipeline_.get(), &wsi::StitcherPipeline::statusUpdated,
            this, &MainWindow::onPipelineStatusUpdated,
            Qt::QueuedConnection);

    connect(pipeline_.get(), &wsi::StitcherPipeline::liveFrameReady,
            this, &MainWindow::onPipelineLiveFrame,
            Qt::QueuedConnection);

    connect(pipeline_.get(), &wsi::StitcherPipeline::errorOccurred,
            this, &MainWindow::onPipelineError,
            Qt::QueuedConnection);

    // Update coordinate label when mouse moves over canvas
    connect(glRenderer_, &GlTileRenderer::positionChanged, this, [this](QPointF worldPos) {
        coordLabel_->setText(QString("X: %1  Y: %2 px")
            .arg(static_cast<int>(worldPos.x()))
            .arg(static_cast<int>(worldPos.y())));
    });

    // Status timer
    statusTimer_ = new QTimer(this);
    connect(statusTimer_, &QTimer::timeout, this, &MainWindow::updateStatusBar);
    statusTimer_->start(1000);

    // Apply translations and register for future language switches
    retranslateUi();
    LanguageManager::instance().addCallback([this]() { retranslateUi(); });

    loadSettings();
}

void MainWindow::retranslateUi() {
    // Window title
    setWindowTitle("ABT Scanner");

    // Menu titles
    if (fileMenu_)  fileMenu_->setTitle( LM_TR("&Tệp tin",   "&File"));
    if (viewMenu_)  viewMenu_->setTitle( LM_TR("&Xem",       "&View"));
    if (toolsMenu_) toolsMenu_->setTitle(LM_TR("&Công cụ",   "&Tools"));
    if (helpMenu_)  helpMenu_->setTitle( LM_TR("&Trợ giúp",  "&Help"));

    // File actions
    if (newAction_)    newAction_->setText(   LM_TR("&Dự án mới",    "&New Project"));
    if (openAction_)   openAction_->setText(  LM_TR("&Mở dự án...",  "&Open Project..."));
    if (saveAction_)   saveAction_->setText(  LM_TR("&Lưu dự án",    "&Save Project"));
    if (importAction_) importAction_->setText(LM_TR("Nhập...",        "Import..."));
    if (exportAction_) exportAction_->setText(LM_TR("&Xuất...",       "&Export..."));
    if (exitAction_)   exitAction_->setText(  LM_TR("Tho&át",         "E&xit"));

    // View actions
    if (restoreAllAction_) restoreAllAction_->setText(
        LM_TR("Khôi phục tất cả bảng", "Restore All Panels"));

    // Tools actions
    if (startScanAction_)  startScanAction_->setText( LM_TR("&Bắt đầu quét tự động",    "&Start Auto Scan"));
    if (calibrationAction_) calibrationAction_->setText(LM_TR("Hiệu chỉnh &trường phẳng...","&Flat-Field Calibration..."));
    if (settingsAction_)   settingsAction_->setText(  LM_TR("Cài &đặt...",               "&Settings..."));

    // Help actions
    if (helpContentAction_) helpContentAction_->setText(LM_TR("&Hướng dẫn sử dụng", "&Help Content"));
    if (aboutAction_)       aboutAction_->setText(     LM_TR("&Giới thiệu ABT Scanner", "&About ABT Scanner"));
    if (aboutQtAction_)     aboutQtAction_->setText(   LM_TR("Giới thiệu &Qt",          "About &Qt"));

    // Toolbar actions
    if (tbNewAct_) {
        tbNewAct_->setText(   LM_TR("Mới",      "New"));
        tbNewAct_->setToolTip(LM_TR("Tạo dự án mới (Ctrl+N)", "Create new project (Ctrl+N)"));
    }
    if (tbOpenAct_) {
        tbOpenAct_->setText(   LM_TR("Mở",  "Open"));
        tbOpenAct_->setToolTip(LM_TR("Mở dự án có sẵn (Ctrl+O)", "Open existing project (Ctrl+O)"));
    }
    if (tbSaveAct_) {
        tbSaveAct_->setText(   LM_TR("Lưu",  "Save"));
        tbSaveAct_->setToolTip(LM_TR("Lưu dự án hiện tại (Ctrl+S)", "Save current project (Ctrl+S)"));
    }
    if (tbImportAct_) {
        tbImportAct_->setText(   LM_TR("Nhập",  "Import"));
        tbImportAct_->setToolTip(LM_TR("Nhập dữ liệu (Ctrl+I)", "Import data (Ctrl+I)"));
    }
    if (tbExportAct_) {
        tbExportAct_->setText(   LM_TR("Xuất",  "Export"));
        tbExportAct_->setToolTip(LM_TR("Xuất ảnh tiêu bản (Ctrl+E)", "Export slide image (Ctrl+E)"));
    }
    if (tbScanAct_) {
        tbScanAct_->setText(   LM_TR("Quét (F5)",  "Scan (F5)"));
        tbScanAct_->setToolTip(LM_TR("Bắt đầu quét tự động (F5)", "Start auto-scan (F5)"));
    }

    // Dock titles
    if (cameraDock_)      cameraDock_->setWindowTitle(    LM_TR("Xem trước camera", "Camera Preview"));
    if (stageDock_)       stageDock_->setWindowTitle(     LM_TR("Điều khiển bàn mẫu", "Stage Control"));
    if (acquisitionDock_) acquisitionDock_->setWindowTitle(LM_TR("Thu thập ảnh",    "Acquisition"));

    // Language button: show the OTHER language (current active shown as icon)
    if (langToggleBtn_) {
        bool isVi = LanguageManager::instance().isVi();
        langToggleBtn_->setText(isVi ? "VI | EN" : "EN | VI");
        langToggleBtn_->setToolTip(isVi ? "Chuyển sang tiếng Anh / Switch to English"
                                        : "Chuyển sang tiếng Việt / Switch to Vietnamese");
    }
}

MainWindow::~MainWindow() {
    // Stop pipeline before destruction
    if (pipeline_ && pipeline_->isRunning()) {
        pipeline_->stop();
    }
    saveSettings();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (isAcquiring_) {
        auto result = QMessageBox::question(this, LM_TR("Đang quét","Acquisition in Progress"),
            LM_TR("Đang trong quá trình quét. Bạn có chắc muốn thoát không?",
                  "An acquisition is in progress. Are you sure you want to quit?"),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);

        if (result == QMessageBox::No) {
            event->ignore();
            return;
        }

        // Stop pipeline on quit
        if (pipeline_ && pipeline_->isRunning()) {
            pipeline_->stop();
        }
    }

    saveSettings();
    event->accept();
}

void MainWindow::createActions() {
    // Actions are created in createMenus
}

void MainWindow::createMenus() {
    // File menu
    fileMenu_ = menuBar()->addMenu("");
    newAction_ = fileMenu_->addAction("", this, &MainWindow::onNewProject);
    newAction_->setShortcut(QKeySequence::New);
    openAction_ = fileMenu_->addAction("", this, &MainWindow::onOpenProject);
    openAction_->setShortcut(QKeySequence::Open);
    saveAction_ = fileMenu_->addAction("", this, &MainWindow::onSaveProject);
    saveAction_->setShortcut(QKeySequence::Save);
    fileMenu_->addSeparator();
    importAction_ = fileMenu_->addAction("", this, &MainWindow::onImportLandingMed);
    importAction_->setShortcut(QKeySequence("Ctrl+I"));
    exportAction_ = fileMenu_->addAction("", this, &MainWindow::onExport);
    exportAction_->setShortcut(QKeySequence("Ctrl+E"));
    fileMenu_->addSeparator();
    exitAction_ = fileMenu_->addAction("", this, &QWidget::close);
    exitAction_->setShortcut(QKeySequence::Quit);

    // View menu
    viewMenu_ = menuBar()->addMenu("");

    // Tools menu
    toolsMenu_ = menuBar()->addMenu("");
    startScanAction_ = toolsMenu_->addAction("", this, &MainWindow::onStartScan);
    startScanAction_->setShortcut(QKeySequence(Qt::Key_F5));
    toolsMenu_->addSeparator();
    calibrationAction_ = toolsMenu_->addAction("", this, &MainWindow::onCalibration);
    calibrationAction_->setShortcut(QKeySequence("Ctrl+Shift+C"));

#ifdef HAVE_SERIAL_PORT
    QAction* stageSettingsAction = toolsMenu_->addAction("", this, &MainWindow::onStageSettings);
    stageSettingsAction->setShortcut(QKeySequence("Ctrl+Shift+G"));
#endif

    toolsMenu_->addSeparator();
    settingsAction_ = toolsMenu_->addAction("", this, &MainWindow::onSettings);
    settingsAction_->setShortcut(QKeySequence("Ctrl+,"));

    // Help menu
    helpMenu_ = menuBar()->addMenu("");
    helpContentAction_ = helpMenu_->addAction("", this, &MainWindow::onHelpContent);
    helpContentAction_->setShortcut(QKeySequence::HelpContents);
    helpMenu_->addSeparator();
    aboutAction_   = helpMenu_->addAction("", this, &MainWindow::onAbout);
    aboutQtAction_ = helpMenu_->addAction("", qApp, &QApplication::aboutQt);
}

void MainWindow::createToolBars() {
    QToolBar* mainToolBar = addToolBar("Main");
    mainToolBar->setObjectName("MainToolBar");
    mainToolBar->setMovable(false);
    mainToolBar->setIconSize(QSize(16, 16));

    tbNewAct_    = mainToolBar->addAction("", this, &MainWindow::onNewProject);
    tbOpenAct_   = mainToolBar->addAction("", this, &MainWindow::onOpenProject);
    tbSaveAct_   = mainToolBar->addAction("", this, &MainWindow::onSaveProject);
    mainToolBar->addSeparator();
    tbImportAct_ = mainToolBar->addAction("", this, &MainWindow::onImportLandingMed);
    tbExportAct_ = mainToolBar->addAction("", this, &MainWindow::onExport);
    mainToolBar->addSeparator();
    tbScanAct_   = mainToolBar->addAction("", this, &MainWindow::onStartScan);

    // Language toggle button
    langToggleBtn_ = new QPushButton("VI | EN");
    langToggleBtn_->setFixedHeight(26);
    langToggleBtn_->setFixedWidth(58);
    langToggleBtn_->setStyleSheet(
        "QPushButton {"
        "  background-color: #21262d; color: #c9d1d9;"
        "  border: 1px solid #30363d; border-radius: 4px;"
        "  font-size: 9pt; font-weight: bold; padding: 0 4px;"
        "}"
        "QPushButton:hover { background-color: #1f6feb; color: #ffffff; border-color: #1f6feb; }"
        "QPushButton:pressed { background-color: #1158c7; }");
    langToggleBtn_->setToolTip("Chuyển đổi ngôn ngữ / Switch language");
    connect(langToggleBtn_, &QPushButton::clicked, this, [this]() {
        LanguageManager::instance().toggle();
        retranslateUi();
    });
    mainToolBar->addWidget(langToggleBtn_);
    mainToolBar->addSeparator();

    // Spacer to push logo to the right
    QWidget* spacer = new QWidget();
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    spacer->setAttribute(Qt::WA_TransparentForMouseEvents);
    mainToolBar->addWidget(spacer);

    // ABT logo badge: [circle ABT] [ABT Scanner / IMAGING SOLUTIONS]
    QWidget* logoBadge = new QWidget();
    logoBadge->setObjectName("abtLogoBadge");
    logoBadge->setStyleSheet("QWidget#abtLogoBadge { background: transparent; border: none; }");

    QHBoxLayout* badgeLayout = new QHBoxLayout(logoBadge);
    badgeLayout->setContentsMargins(4, 2, 12, 2);
    badgeLayout->setSpacing(10);

    // Circle icon with "ABT" text
    QLabel* circleLabel = new QLabel("ABT");
    circleLabel->setFixedSize(38, 38);
    circleLabel->setAlignment(Qt::AlignCenter);
    circleLabel->setStyleSheet(
        "QLabel {"
        "  border: 2px solid #1f6feb;"
        "  border-radius: 19px;"
        "  color: #e6edf3;"
        "  font-weight: 700;"
        "  font-size: 9pt;"
        "  background-color: #0d1f3c;"
        "}"
    );
    badgeLayout->addWidget(circleLabel);

    // Right side: two lines of text
    QWidget* textBlock = new QWidget();
    textBlock->setStyleSheet("background: transparent; border: none;");
    QVBoxLayout* textLayout = new QVBoxLayout(textBlock);
    textLayout->setContentsMargins(0, 0, 0, 0);
    textLayout->setSpacing(1);

    QLabel* titleLabel = new QLabel("ABT Scanner");
    titleLabel->setStyleSheet(
        "background: transparent; border: none;"
        "color: #e6edf3; font-weight: 700; font-size: 10pt;"
    );
    textLayout->addWidget(titleLabel);

    QLabel* subLabel = new QLabel("IMAGING SOLUTIONS");
    subLabel->setStyleSheet(
        "background: transparent; border: none;"
        "color: #58a6ff; font-size: 7pt; letter-spacing: 1px;"
    );
    textLayout->addWidget(subLabel);

    badgeLayout->addWidget(textBlock);

    mainToolBar->addWidget(logoBadge);
}

// Helper: wrap a widget inside a QScrollArea that inherits background
static QScrollArea* makeDockScrollArea(QWidget* content)
{
    auto* scroll = new QScrollArea();
    scroll->setWidget(content);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroll->setFrameShape(QFrame::NoFrame);          // no ugly border inside dock
    return scroll;
}

void MainWindow::createDockWidgets() {
    // Camera preview dock
    cameraDock_ = new QDockWidget("", this);
    cameraDock_->setObjectName("CameraDock");
    cameraPreview_ = new CameraPreview(camera_.get(), this);
    cameraDock_->setWidget(makeDockScrollArea(cameraPreview_));
    addDockWidget(Qt::LeftDockWidgetArea, cameraDock_);

    connect(cameraPreview_, &CameraPreview::connected, this, &MainWindow::onCameraConnected);
    connect(cameraPreview_, &CameraPreview::disconnected, this, &MainWindow::onCameraDisconnected);
    connect(cameraPreview_, &CameraPreview::frameCaptured, this, &MainWindow::onFrameCaptured);

    // Forward live frames to GL renderer + compute real-time status when not scanning
    connect(cameraPreview_, &CameraPreview::frameReady,
            this, &MainWindow::onPreviewFrame);

    // Sync WB/brightness color correction from CameraPreview to GL scan canvas
    connect(cameraPreview_, &CameraPreview::colorCorrectionChanged,
            this, [this](double gainR, double gainG, double gainB, double brightness) {
        glRenderer_->setColorCorrection(gainR, gainG, gainB, brightness);
    });

    // Stage control dock
    stageDock_ = new QDockWidget("", this);
    stageDock_->setObjectName("StageDock");
    stageControl_ = new StageControl(this);
    stageDock_->setWidget(makeDockScrollArea(stageControl_));
    addDockWidget(Qt::LeftDockWidgetArea, stageDock_);

    // Acquisition panel dock
    acquisitionDock_ = new QDockWidget("", this);
    acquisitionDock_->setObjectName("AcquisitionDock");
    acquisitionPanel_ = new AcquisitionPanel(camera_.get(), canvas_.get(), this);
    acquisitionDock_->setWidget(makeDockScrollArea(acquisitionPanel_));
    addDockWidget(Qt::RightDockWidgetArea, acquisitionDock_);

    connect(acquisitionPanel_, &AcquisitionPanel::started, this, &MainWindow::onAcquisitionStarted);
    connect(acquisitionPanel_, &AcquisitionPanel::progress, this, &MainWindow::onAcquisitionProgress);
    connect(acquisitionPanel_, &AcquisitionPanel::completed, this, &MainWindow::onAcquisitionCompleted);
    connect(acquisitionPanel_, &AcquisitionPanel::resetRequested, this, &MainWindow::onAcquisitionReset);
    connect(acquisitionPanel_, &AcquisitionPanel::error, this, &MainWindow::onAcquisitionError);
    connect(acquisitionPanel_, &AcquisitionPanel::previewUpdated, this, &MainWindow::onPreviewUpdated);
    connect(acquisitionPanel_, &AcquisitionPanel::liveFrameUpdated, this, &MainWindow::onLiveFrameUpdated);
    connect(acquisitionPanel_, &AcquisitionPanel::backgroundUpdated, this, &MainWindow::onBackgroundUpdated);

    // Live-update pipeline config when post-processing sliders change
    connect(acquisitionPanel_, &AcquisitionPanel::configChanged, this, [this]() {
        if (pipeline_) {
            wsi::PipelineConfig cfg = acquisitionPanel_->toPipelineConfig();
            if (calibration_.isValid()) cfg.enableFlatField = true;
            pipeline_->setConfig(cfg);
        }
    });

    // Tab docks on the left
    tabifyDockWidget(cameraDock_, stageDock_);
    cameraDock_->raise();

    // Set dock widget minimum widths for better proportions
    cameraDock_->setMinimumWidth(300);
    stageDock_->setMinimumWidth(300);
    acquisitionDock_->setMinimumWidth(280);

    // ── Populate View menu with dock toggle actions ──────────────────────────
    // Each dock's toggleViewAction() is a checkable action that shows/hides the dock.
    if (viewMenu_) {
        viewMenu_->addAction(cameraDock_->toggleViewAction());
        viewMenu_->addAction(stageDock_->toggleViewAction());
        viewMenu_->addAction(acquisitionDock_->toggleViewAction());
        viewMenu_->addSeparator();
        // "Restore all panels" convenience action
        restoreAllAction_ = viewMenu_->addAction("", this, [this]() {
            cameraDock_->show();
            cameraDock_->raise();
            stageDock_->show();
            acquisitionDock_->show();
        });
        restoreAllAction_->setShortcut(QKeySequence("Ctrl+Shift+R"));
    }
}

void MainWindow::createStatusBar() {
    statusLabel_ = new QLabel(LM_TR("Sẵn sàng", "Ready"));
    statusBar()->addWidget(statusLabel_, 1);

    progressBar_ = new QProgressBar();
    progressBar_->setMaximumWidth(200);
    progressBar_->setMaximumHeight(14);
    progressBar_->setVisible(false);
    statusBar()->addPermanentWidget(progressBar_);

    fpsLabel_ = new QLabel("FPS: --");
    statusBar()->addPermanentWidget(fpsLabel_);

    memoryLabel_ = new QLabel("Tiles: --");
    statusBar()->addPermanentWidget(memoryLabel_);

    coordLabel_ = new QLabel("X: -- Y: -- px");
    coordLabel_->setMinimumWidth(160);
    coordLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    statusBar()->addPermanentWidget(coordLabel_);
}

void MainWindow::loadSettings() {
    QSettings settings("ABT Scanner", "WSI Scanner");

    restoreGeometry(settings.value("geometry").toByteArray());
    restoreState(settings.value("windowState").toByteArray());

    // Safety: if all docks ended up hidden (e.g. after a bad saved state),
    // force them visible so the user is never left with a bare canvas.
    if (!cameraDock_->isVisible() && !stageDock_->isVisible() && !acquisitionDock_->isVisible()) {
        cameraDock_->show();
        stageDock_->show();
        acquisitionDock_->show();
        cameraDock_->raise();
    }

    // Load stage configuration
    if (settings.contains("stage/port")) {
        stageConfig_.serialPort = settings.value("stage/port").toString().toStdString();
        stageConfig_.baudRate = settings.value("stage/baudRate", 115200).toInt();
        stageConfig_.axisX.stepsPerMm = settings.value("stage/stepsPerMmX", 800.0).toDouble();
        stageConfig_.axisY.stepsPerMm = settings.value("stage/stepsPerMmY", 800.0).toDouble();
        stageConfig_.axisZ.stepsPerMm = settings.value("stage/stepsPerMmZ", 800.0).toDouble();
        stageConfigured_ = true;
    }
}

void MainWindow::saveSettings() {
    QSettings settings("ABT Scanner", "WSI Scanner");

    settings.setValue("geometry", saveGeometry());
    settings.setValue("windowState", saveState());
}

void MainWindow::onNewProject() {
    // Confirm if there are captured tiles (unsaved data)
    bool hasTiles = !pyramid_->isEmpty();
    if (hasTiles) {
        auto reply = QMessageBox::question(this, LM_TR("Dự án mới","New Project"),
            LM_TR("Dự án hiện tại có %1 tile chưa lưu.\n\nBạn có chắc muốn tạo dự án mới không?",
                  "Current project has %1 unsaved tiles.\n\nAre you sure you want to create a new project?")
                .arg(pyramid_->tileCount()),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (reply != QMessageBox::Yes) return;
    }

    // Stop scanning if in progress
    if (isAcquiring_) {
        acquisitionPanel_->stopScanning();
    }

    // Stop pipeline before clearing data
    if (pipeline_ && pipeline_->isRunning()) {
        pipeline_->stop();
    }

    // Clear all project data
    currentProjectPath_.clear();
    isAcquiring_ = false;
    lastScanPos_ = {0, 0};
    canvas_ = std::make_unique<wsi::StitchingCanvas>();
    pyramid_->clear();
    imageViewer_->clear();
    scanningCanvas_->clear();
    glRenderer_->clear();
    glRenderer_->setFollowCamera(true);

    // Switch to GL renderer and restart pipeline in preview-only mode
    centralStack_->setCurrentIndex(2);
    if (camera_->isOpen()) {
        wsi::PipelineConfig cfg = acquisitionPanel_->toPipelineConfig();
        if (calibration_.isValid()) cfg.enableFlatField = true;
        pipeline_->setConfig(cfg);
        pipeline_->setStitchingEnabled(false);
        pipeline_->resetSession();
        pipeline_->start(camera_.get());
        statusLabel_->setText(LM_TR("Dự án mới — đang xem trước camera","New project — camera preview active"));
    } else {
        statusLabel_->setText(LM_TR("Đã tạo dự án mới","New project created"));
    }
}

void MainWindow::onOpenProject() {
    QString path = QFileDialog::getOpenFileName(this, LM_TR("Mở dự án","Open Project"),
        QString(), LM_TR("ABT Scanner Projects (*.pcam *.pcam2);;Tất cả các tệp (*)",
                         "ABT Scanner Projects (*.pcam *.pcam2);;All Files (*)"));

    if (path.isEmpty()) return;

    // Try new format first (.pcam2)
    if (path.endsWith(".pcam2") || pyramid_->loadFromFile(path.toStdString())) {
        currentProjectPath_ = path;
        glRenderer_->invalidateAllTiles();
        statusLabel_->setText(LM_TR("Đã tải dự án: %1 tile từ %2","Project loaded: %1 tiles from %2")
            .arg(pyramid_->tileCount())
            .arg(QFileInfo(path).fileName()));
        centralStack_->setCurrentIndex(2); // Switch to GL renderer
        glRenderer_->fitToWindow();
        return;
    }

    // Fall back to legacy format (.pcam)
    if (canvas_->loadFromFile(path.toStdString())) {
        currentProjectPath_ = path;
        statusLabel_->setText(LM_TR("Đã tải dự án: %1 tile từ %2","Project loaded: %1 tiles from %2")
            .arg(canvas_->getTileCount())
            .arg(QFileInfo(path).fileName()));

        // Update preview
        cv::Mat preview = canvas_->exportLevel(0);
        if (!preview.empty()) {
            cv::Mat rgb;
            cv::cvtColor(preview, rgb, cv::COLOR_BGR2RGB);
            QImage qimg(rgb.data, rgb.cols, rgb.rows, static_cast<int>(rgb.step), QImage::Format_RGB888);
            imageViewer_->setImage(qimg.copy());
            scanningCanvas_->setBackground(qimg.copy());
        }
        centralStack_->setCurrentIndex(1); // Legacy canvas
    } else {
        QMessageBox::warning(this, LM_TR("Lỗi tải","Load Error"),
            LM_TR("Không thể tải dự án từ: ","Failed to load project from: ") + path);
    }
}

void MainWindow::onSaveProject() {
    // Check both old and new storage
    bool hasPyramidData = !pyramid_->isEmpty();
    bool hasCanvasData = !canvas_->isEmpty();

    if (!hasPyramidData && !hasCanvasData) {
        QMessageBox::information(this, LM_TR("Chưa có gì để lưu","Nothing to Save"),
            LM_TR("Chưa chụp được tile nào. Hãy bắt đầu quét để chụp tile.",
                  "No tiles have been captured yet. Start scanning to capture tiles."));
        return;
    }

    if (currentProjectPath_.isEmpty()) {
        QString filter = hasPyramidData
            ? LM_TR("ABT Scanner v2 Projects (*.pcam2)","ABT Scanner v2 Projects (*.pcam2)")
            : LM_TR("ABT Scanner Projects (*.pcam)","ABT Scanner Projects (*.pcam)");
        QString path = QFileDialog::getSaveFileName(this, LM_TR("Lưu dự án","Save Project"), QString(), filter);
        if (path.isEmpty()) return;
        currentProjectPath_ = path;
    }

    bool saved = false;
    if (hasPyramidData) {
        // Ensure .pcam2 extension
        if (!currentProjectPath_.endsWith(".pcam2")) {
            currentProjectPath_ += ".pcam2";
        }
        saved = pyramid_->saveToFile(currentProjectPath_.toStdString());
        if (saved) {
            statusLabel_->setText(LM_TR("Đã lưu dự án: %1 tile vào %2","Project saved: %1 tiles to %2")
                .arg(pyramid_->tileCount())
                .arg(QFileInfo(currentProjectPath_).fileName()));
        }
    } else {
        saved = canvas_->saveToFile(currentProjectPath_.toStdString());
        if (saved) {
            statusLabel_->setText(LM_TR("Đã lưu dự án: %1 tile vào %2","Project saved: %1 tiles to %2")
                .arg(canvas_->getTileCount())
                .arg(QFileInfo(currentProjectPath_).fileName()));
        }
    }

    if (!saved) {
        QMessageBox::warning(this, LM_TR("Lỗi lưu","Save Error"),
            LM_TR("Không thể lưu dự án vào: ","Failed to save project to: ") + currentProjectPath_);
    }
}

void MainWindow::onImportLandingMed() {
    QString folderPath = QFileDialog::getExistingDirectory(this, LM_TR("Nhập thư mục","Import Folder"),
        QString(), QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);

    if (folderPath.isEmpty()) return;

    // Show progress dialog
    statusLabel_->setText(LM_TR("Đang nhập dữ liệu...","Importing data..."));
    progressBar_->setVisible(true);
    progressBar_->setRange(0, 100);
    progressBar_->setValue(0);
    QApplication::processEvents();

    wsi::LandingMedImporter importer;

    // Set progress callback
    importer.setProgressCallback([this](int current, int total) {
        int percent = (total > 0) ? (current * 100 / total) : 0;
        progressBar_->setValue(percent);
        QApplication::processEvents();
    });

    // Import base level only for faster loading
    if (importer.importBaseLevel(folderPath.toStdString(), *canvas_)) {
        const auto& info = importer.getScanInfo();

        statusLabel_->setText(LM_TR("Đã nhập: %1 (%2x%3 điểm ảnh, %4 tile)",
                                     "Imported: %1 (%2x%3 pixels, %4 tiles)")
            .arg(QString::fromStdString(info.sampleId))
            .arg(static_cast<int>(info.overviewWidth))
            .arg(static_cast<int>(info.overviewHeight))
            .arg(canvas_->getTileCount()));

        // Update preview
        cv::Mat preview = canvas_->exportLevel(0);
        if (!preview.empty()) {
            // ── Fill thin black seam lines between tiles ──────────────────
            // Pixel ≤3 brightness = canvas gaps / tile-boundary vignetting.
            // Dilate neighbouring content into those near-zero pixels so
            // seam lines disappear without affecting real tissue structure.
            {
                cv::Mat gray;
                cv::cvtColor(preview, gray, cv::COLOR_BGR2GRAY);
                cv::Mat seamMask;
                cv::threshold(gray, seamMask, 3, 255, cv::THRESH_BINARY_INV);
                if (cv::countNonZero(seamMask) > 0) {
                    cv::Mat filled;
                    cv::dilate(preview, filled,
                               cv::getStructuringElement(cv::MORPH_RECT, cv::Size(3, 3)));
                    filled.copyTo(preview, seamMask);
                }
            }
            // ─────────────────────────────────────────────────────────────

            cv::Mat rgb;
            cv::cvtColor(preview, rgb, cv::COLOR_BGR2RGB);
            QImage qimg(rgb.data, rgb.cols, rgb.rows, static_cast<int>(rgb.step), QImage::Format_RGB888);
            imageViewer_->setImage(qimg.copy());
            scanningCanvas_->setGridVisible(false); // Hide tile-grid overlay for imported images
            scanningCanvas_->setBackground(qimg.copy(), false); // Don't auto-fit yet; fit after widget is shown
            centralStack_->setCurrentIndex(1); // Switch to scanning canvas to show imported image
            scanningCanvas_->fitToWindow();    // Fit now that widget has correct dimensions
        }

        currentProjectPath_.clear();  // Mark as unsaved
    } else {
        QMessageBox::warning(this, LM_TR("Lỗi nhập","Import Error"),
            LM_TR("Không thể nhập thư mục:\n%1","Failed to import folder:\n%1")
            .arg(QString::fromStdString(importer.getLastError())));
        statusLabel_->setText(LM_TR("Nhập thất bại","Import failed"));
    }

    progressBar_->setVisible(false);
}

void MainWindow::onExport() {
    ExportDialog dialog(pyramid_.get(), this);
    if (dialog.exec() == QDialog::Accepted) {
        statusLabel_->setText("Export completed");
    }
}

void MainWindow::onSettings() {
    SettingsDialog dialog(this);
    dialog.exec();
}

void MainWindow::onCalibration() {
    CalibrationDialog dialog(camera_.get(), this);

    // If we have existing calibration, pre-load it
    if (calibration_.isValid()) {
        // Dialog will show option to keep or replace
    }

    if (dialog.exec() == QDialog::Accepted && dialog.hasValidCalibration()) {
        calibration_ = dialog.getCalibration();
        statusLabel_->setText(LM_TR("Đã áp dụng hiệu chỉnh (Độ đồng đều: %1%)",
                                     "Calibration applied (Uniformity: %1%)")
            .arg(calibration_.getUniformityScore(), 0, 'f', 1));

        // Pass calibration to acquisition panel and pipeline
        acquisitionPanel_->setCalibration(&calibration_);
        if (pipeline_) {
            pipeline_->setFlatFieldCalibration(calibration_);
        }
    }
}

void MainWindow::onAbout() {
    QMessageBox box(this);
    box.setWindowTitle("Giới thiệu / About  –  ABT Scanner");
    box.setTextFormat(Qt::RichText);
    box.setText(
        "<div style='min-width:420px; font-family:Segoe UI,Arial,sans-serif;'>"

        // ── Logo / tên sản phẩm ──────────────────────────────────
        "<div style='text-align:center; padding:12px 0 6px 0;'>"
        "<span style='display:inline-block; background:#1a6a8a; color:#ffffff;"
        "             border-radius:28px; width:56px; height:56px; line-height:56px;"
        "             font-size:18px; font-weight:bold; letter-spacing:1px;'>ABT</span>"
        "<h2 style='margin:8px 0 2px 0; color:#c8d8e8; font-size:20px;'>ABT Scanner</h2>"
        "<p style='margin:0; color:#7090a0; font-size:12px; letter-spacing:2px;'>"
        "IMAGING SOLUTIONS</p>"
        "</div>"

        "<hr style='border:none; border-top:1px solid #2e3a44; margin:10px 0;'>"

        // ── Bảng thông tin nhãn ─────────────────────────────────
        "<table style='width:100%; font-size:12px; border-collapse:collapse;'>"

        "<tr><td style='color:#7a9aaa; padding:3px 8px; white-space:nowrap;'>"
        "Tên sản phẩm</td>"
        "<td style='color:#d0dce8; padding:3px 4px;'>Máy quét tiêu bản thủ công (InnoCell mScan)</td></tr>"

        "<tr><td style='color:#7a9aaa; padding:3px 8px; white-space:nowrap;'>"
        "Mã sản phẩm</td>"
        "<td style='color:#d0dce8; padding:3px 4px;'>IMS-01</td></tr>"

        "<tr><td style='color:#7a9aaa; padding:3px 8px; white-space:nowrap;'>"
        "Số phiên bản</td>"
        "<td style='color:#d0dce8; padding:3px 4px;'>"  
        "<b style='color:#4fc3f7;'>2.0.0</b></td></tr>"

        "<tr><td style='color:#7a9aaa; padding:3px 8px; white-space:nowrap;'>"
        "Nhà phát hành</td>"
        "<td style='color:#d0dce8; padding:3px 4px;'>"
        "CÔNG TY TNHH GIẢI PHÁP Y SINH ABT</td></tr>"

        "<tr><td style='color:#7a9aaa; padding:3px 8px; white-space:nowrap;'>"
        "Bản quyền</td>"
        "<td style='color:#d0dce8; padding:3px 4px;'>"
        "&copy; 2025&ndash;2026 CÔNG TY TNHH GIẢI PHÁP Y SINH ABT</td></tr>"

        "<tr><td style='color:#7a9aaa; padding:3px 8px; white-space:nowrap;'>"
        "Website</td>"
        "<td style='color:#d0dce8; padding:3px 4px;'>"
        "<a href='https://abtvn.com/' style='color:#4fc3f7; text-decoration:none;'>"
        "abtvn.com</a></td></tr>"

        "</table>"

        "<hr style='border:none; border-top:1px solid #2e3a44; margin:10px 0;'>"

        // ── Cấu hình cài đặt ────────────────────────────────────
        "<p style='color:#7a9aaa; font-size:11px; margin:4px 8px 2px 8px;'>"
        "<b>Cấu hình cài đặt tối thiểu</b></p>"
        "<table style='width:100%; font-size:11px; color:#b0bcc8; border-collapse:collapse;'>"

        "<tr><td style='padding:2px 8px; color:#6a8a9a;'>Hệ điều hành</td>"
        "<td style='padding:2px 4px;'>Windows 10 / 11 (64-bit)</td></tr>"

        "<tr><td style='padding:2px 8px; color:#6a8a9a;'>CPU</td>"
        "<td style='padding:2px 4px;'>Intel Core i5 thế hệ 8 trở lên</td></tr>"

        "<tr><td style='padding:2px 8px; color:#6a8a9a;'>RAM</td>"
        "<td style='padding:2px 4px;'>8 GB (khuyến nghị 16 GB)</td></tr>"

        "<tr><td style='padding:2px 8px; color:#6a8a9a;'>Màn hình</td>"
        "<td style='padding:2px 4px;'>1920 &times; 1080, 60 Hz</td></tr>"

        "<tr><td style='padding:2px 8px; color:#6a8a9a;'>Camera</td>"
        "<td style='padding:2px 4px;'>USB 3.0 / GigE (UVC tương thích)</td></tr>"

        "<tr><td style='padding:2px 8px; color:#6a8a9a;'>Lưu trữ</td>"
        "<td style='padding:2px 4px;'>500 MB trống (dữ liệu scan tùy kích thước)</td></tr>"

        "</table>"

        "<hr style='border:none; border-top:1px solid #2e3a44; margin:10px 0;'>"

        // ── Mô tả & thư viện ────────────────────────────────────
        "<p style='font-size:11px; color:#8090a0; margin:4px 8px; line-height:1.5;'>"
        "Phần mềm chụp tiêu bản toàn trường (Whole Slide Imaging) dùng cho "
        "giải phẫu bệnh kỹ thuật số, hỗ trợ ghép ảnh tự động và xuất ảnh "
        "định dạng BigTIFF / SVS."
        "</p>"
        "<p style='font-size:10px; color:#506070; margin:4px 8px;'>"
        "Powered by &nbsp;"
        "<b>Qt 6</b> &bull; <b>OpenCV</b> &bull; <b>OpenGL</b>"
        "</p>"

        "</div>"
    );

    // Enable clickable external links inside the rich-text label
    if (auto* lbl = box.findChild<QLabel*>())
        lbl->setOpenExternalLinks(true);

    // Style the QMessageBox to match dark theme
    box.setStyleSheet(
        "QMessageBox { background-color: #1c2128; }"
        "QLabel       { color: #c8d8e8; }"
        "QPushButton  { background:#263040; color:#c8d8e8; border:1px solid #3a4c5c;"
        "               border-radius:4px; padding:5px 18px; min-width:70px; }"
        "QPushButton:hover { background:#2e4050; }"
    );

    box.exec();
}

void MainWindow::onHelpContent() {
    // Search order: PDF first, then HTML; beside exe, then docs/, then Help/
    const QStringList candidates = {
        QCoreApplication::applicationDirPath() + "/ABT_Scanner_HDSD.pdf",
        QCoreApplication::applicationDirPath() + "/ABT_Scanner_HDSD.html",
        QCoreApplication::applicationDirPath() + "/docs/ABT_Scanner_HDSD.pdf",
        QCoreApplication::applicationDirPath() + "/docs/ABT_Scanner_HDSD.html",
        QCoreApplication::applicationDirPath() + "/Help/ABT_Scanner_HDSD.pdf",
        QCoreApplication::applicationDirPath() + "/Help/ABT_Scanner_HDSD.html",
    };

    for (const QString& path : candidates) {
        if (QFileInfo::exists(path)) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
            return;
        }
    }

    // File not found – inform the user
    QMessageBox::information(
        this,
        "Hướng dẫn sử dụng",
        "Không tìm thấy file hướng dẫn sử dụng.\n\n"
        "Vui lòng đặt file ABT_Scanner_HDSD.pdf (hoặc .html)\n"
        "vào một trong các thư mục sau:\n\n"
        "  • " + QCoreApplication::applicationDirPath() + "\n"
        "  • " + QCoreApplication::applicationDirPath() + "/docs\n"
        "  • " + QCoreApplication::applicationDirPath() + "/Help"
    );
}

void MainWindow::onCameraConnected() {
    statusLabel_->setText(LM_TR("Đã kết nối camera","Camera connected"));
    acquisitionPanel_->setEnabled(true);
    // Start button enabled once pipeline emits its first status update
    acquisitionPanel_->setStartEnabled(false);

    // Update tile size based on camera resolution
    auto format = camera_->getCurrentFormat();
    if (format.width > 0 && format.height > 0) {
        scanningCanvas_->setTileSize(format.width, format.height);
        glRenderer_->setTileSize(format.width, format.height);
    }

    // Switch to GL renderer immediately for live preview
    centralStack_->setCurrentIndex(2);

    // Reset view and pipeline state — mirrors onAcquisitionReset so the
    // initial live-preview always looks the same as after clicking Reset.
    glRenderer_->clear();
    glRenderer_->setFollowCamera(true);

    // Start pipeline in preview-only mode (no tile insertion)
    if (pipeline_ && camera_->isOpen()) {
        wsi::PipelineConfig cfg = acquisitionPanel_->toPipelineConfig();
        if (calibration_.isValid()) cfg.enableFlatField = true;
        pipeline_->setConfig(cfg);
        pipeline_->setStitchingEnabled(false);
        pipeline_->resetSession();   // Reset FOV cache & tracking — same as Reset button
        pipeline_->start(camera_.get());
    }
}

void MainWindow::onCameraDisconnected() {
    statusLabel_->setText(LM_TR("Camera ngắt kết nối","Camera disconnected"));
    acquisitionPanel_->setEnabled(false);
    previewPrevGray_ = cv::Mat();
    previewHann_ = cv::Mat();
    previewFovROI_ = cv::Rect();

    // Stop pipeline if running
    if (pipeline_ && pipeline_->isRunning()) {
        pipeline_->stop();
    }
}

void MainWindow::onFrameCaptured() {
    // Update FPS display
    double fps = camera_->getActualFps();
    fpsLabel_->setText(QString("FPS: %1").arg(fps, 0, 'f', 1));

    // Enable Start Scanning once the live preview (and blur scope) has actual data
    if (!isAcquiring_ && !acquisitionPanel_->isStartEnabled()) {
        acquisitionPanel_->setStartEnabled(true);
    }
}

void MainWindow::onAcquisitionStarted() {
    isAcquiring_ = true;
    progressBar_->setVisible(false);
    statusLabel_->setText(LM_TR("Đang quét... Di chuyển bàn mẫu chậm","Scanning... Move the stage slowly"));

    centralStack_->setCurrentIndex(2);
    glRenderer_->setFollowCamera(true);

    // Just enable tile insertion — pipeline is already running from camera connect.
    // No canvas clear and no reset so the transition is seamless.
    if (pipeline_) {
        wsi::PipelineConfig cfg = acquisitionPanel_->toPipelineConfig();
        if (calibration_.isValid()) cfg.enableFlatField = true;
        pipeline_->setConfig(cfg);

        if (!pipeline_->isRunning() && camera_->isOpen()) {
            // Fallback: pipeline not running (e.g. camera reconnected) — start it
            pipeline_->setStitchingEnabled(true);
            pipeline_->start(camera_.get());
        } else {
            pipeline_->setStitchingEnabled(true);
        }
    }
}

void MainWindow::onAcquisitionProgress(int current, int total) {
    Q_UNUSED(current);
    Q_UNUSED(total);
}

void MainWindow::onAcquisitionCompleted() {
    isAcquiring_ = false;
    progressBar_->setVisible(false);
    statusLabel_->setText(LM_TR("Đã dừng quét - đang xem trước trực tiếp","Scanning stopped - live preview active"));

    // Disable tile insertion — pipeline keeps running for live preview
    if (pipeline_ && pipeline_->isRunning()) {
        pipeline_->setStitchingEnabled(false);
    }

    // Keep view fixed on stitched tiles initially.
    // onPipelineStatusUpdated() will re-enable followCamera automatically when
    // tracking is lost+re-established (camera moved to a new area).
    glRenderer_->setFollowCamera(false);
    postScanTrackingWasLost_ = false;
}

void MainWindow::onAcquisitionReset() {
    // Clear the canvas and restart pipeline in preview-only mode.
    // Called when user clicks the Reset button (only available when not scanning).
    isAcquiring_ = false;
    glRenderer_->clear();
    lastScanPos_ = {0, 0};
    glRenderer_->setFollowCamera(true);

    if (pipeline_ && camera_->isOpen()) {
        wsi::PipelineConfig cfg = acquisitionPanel_->toPipelineConfig();
        if (calibration_.isValid()) cfg.enableFlatField = true;
        pipeline_->setConfig(cfg);
        pipeline_->setStitchingEnabled(false);
        pipeline_->resetSession();          // Clears pyramid and tracking state
        pipeline_->start(camera_.get());    // Restart in preview mode
    }

    statusLabel_->setText(LM_TR("Đặt lại hoàn tất - sẵn sàng quét","Reset complete - ready to scan"));
}

void MainWindow::onPreviewUpdated(const QImage& preview) {
    if (!preview.isNull()) {
        imageViewer_->setImage(preview);
    }
}

void MainWindow::onLiveFrameUpdated(const QImage& frame, double posX, double posY, double scale) {
    // Legacy path - forward to ScanningCanvas if it's the active view
    if (centralStack_->currentIndex() == 1 && !frame.isNull()) {
        scanningCanvas_->setLiveFrame(frame, QPointF(posX, posY), scale);
        scanningCanvas_->setCurrentPosition(QPointF(posX, posY));
    }
}

void MainWindow::onBackgroundUpdated(const QImage& background, double originX, double originY, double worldScale) {
    // Legacy path - forward to ScanningCanvas if it's the active view
    if (centralStack_->currentIndex() == 1 && !background.isNull()) {
        scanningCanvas_->setBackgroundWorld(background, originX, originY, worldScale);
    }
}

// ─── New Pipeline Slots ─────────────────────────────────────────

void MainWindow::onPipelineStatusUpdated(wsi::PipelineStatus status) {
    glRenderer_->setStatus(status);

    // Track last scan position so live overlay stays near tiles after Stop
    lastScanPos_ = status.position;

    // After scanning stops: when tracking is lost (camera moved to new area)
    // then re-established, re-enable followCamera so the canvas follows the
    // live overlay to wherever the camera is now.
    if (!isAcquiring_) {
        if (!status.tracking) {
            postScanTrackingWasLost_ = true;
        } else if (postScanTrackingWasLost_) {
            postScanTrackingWasLost_ = false;
            glRenderer_->setFollowCamera(true);
        }
    }

    // Update acquisition panel with pipeline status (blur, movement, confidence)
    acquisitionPanel_->updatePipelineStatus(status);

    // Enable Start Scanning once pipeline is live (proves camera is streaming)
    if (!isAcquiring_ && !acquisitionPanel_->isStartEnabled()) {
        acquisitionPanel_->setStartEnabled(true);
    }

    // Update status bar
    fpsLabel_->setText(QString("Cap: %1 | Stitch: %2 fps | %3ms")
        .arg(status.captureFps, 0, 'f', 1)
        .arg(status.stitchFps, 0, 'f', 1)
        .arg(status.lastProcessTimeMs, 0, 'f', 1));

    if (isAcquiring_) {
        if (!status.tracking) {
            statusLabel_->setText(LM_TR("Mất theo dõi - di chuyển chậm hoặc quay về vùng đã quét",
                                         "Tracking lost - move slowly or return to scanned area"));
        } else if (status.tileCount > 0) {
            statusLabel_->setText(LM_TR("Đang quét: %1 tile | Vị trí: (%2, %3)",
                                        "Scanning: %1 tiles | Pos: (%2, %3)")
                .arg(status.tileCount)
                .arg(status.position.x, 0, 'f', 0)
                .arg(status.position.y, 0, 'f', 0));
        }
    }
}

void MainWindow::onPipelineLiveFrame(cv::Mat frame, double worldX, double worldY, double worldW, double worldH, double blurScore) {
    // Apply WB/brightness/sharpness from CameraPreview so scan canvas matches preview color
    if (cameraPreview_) {
        frame = cameraPreview_->applyDisplayProcessing(frame);
    }
    glRenderer_->setLiveFrame(frame, worldX, worldY, worldW, worldH, blurScore);

    // Sync pipeline's detected FOV ROI to camera preview so both crop identically
    if (pipeline_ && cameraPreview_) {
        cv::Rect roi = pipeline_->getFovROI();
        if (!roi.empty()) cameraPreview_->setFovROI(roi);
    }
}

void MainWindow::onPipelineError(QString message) {
    statusLabel_->setText(LM_TR("Lỗi pipeline: ","Pipeline error: ") + message);
}

void MainWindow::onPreviewFrame(cv::Mat frame, double worldW, double worldH, double blurScore) {
    // Pipeline handles live frame and status when running — skip the CameraPreview path
    if (pipeline_ && pipeline_->isRunning()) return;

    // Frame already has green FOV overlay from CameraPreview — send directly to canvas
    glRenderer_->setLiveFrame(frame, lastScanPos_.x, lastScanPos_.y, worldW, worldH, blurScore);

    // Phase correlation on 256x256 grayscale for live movement + confidence
    cv::Mat gray, scaled;
    cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
    cv::resize(gray, scaled, cv::Size(256, 256));

    double movement = 0.0, confidence = 0.0;
    if (!previewPrevGray_.empty()) {
        if (previewHann_.empty())
            cv::createHanningWindow(previewHann_, scaled.size(), CV_64F);
        cv::Mat f1, f2;
        scaled.convertTo(f1, CV_64F);
        previewPrevGray_.convertTo(f2, CV_64F);
        cv::Point2d offset = cv::phaseCorrelate(f2, f1, previewHann_, &confidence);
        double pxScale = static_cast<double>(frame.cols) / 256.0;
        movement = std::sqrt(offset.x * offset.x + offset.y * offset.y) * pxScale;
    }
    previewPrevGray_ = scaled;

    acquisitionPanel_->updatePreviewStatus(blurScore, movement, confidence);
}

// ─── Legacy Slots ───────────────────────────────────────────────

void MainWindow::onAcquisitionError(const QString& error) {
    isAcquiring_ = false;
    progressBar_->setVisible(false);
    statusLabel_->setText("Acquisition failed: " + error);

    QMessageBox::critical(this, "Acquisition Error", error);
}

void MainWindow::updateStatusBar() {
    // Update memory usage
    memoryLabel_->setText(LM_TR("\u2B1A Tile: %1","\u2B1A Tiles: %1").arg(pyramid_->tileCount()));
}

void MainWindow::onStageSettings() {
#ifdef HAVE_SERIAL_PORT
    StageSettingsDialog dialog(this);
    dialog.setConfig(stageConfig_);

    if (dialog.exec() == QDialog::Accepted) {
        stageConfig_ = dialog.getConfig();
        stageConfigured_ = true;

        // Save to settings
        QSettings settings("ABT Scanner", "WSI Scanner");
        settings.setValue("stage/port", QString::fromStdString(stageConfig_.serialPort));
        settings.setValue("stage/baudRate", stageConfig_.baudRate);
        settings.setValue("stage/stepsPerMmX", stageConfig_.axisX.stepsPerMm);
        settings.setValue("stage/stepsPerMmY", stageConfig_.axisY.stepsPerMm);
        settings.setValue("stage/stepsPerMmZ", stageConfig_.axisZ.stepsPerMm);

        statusLabel_->setText(LM_TR("Đã cập nhật cài đặt bàn mẫu - Cổng: ",
                                     "Stage settings updated - Port: ") +
            QString::fromStdString(stageConfig_.serialPort));

        // Reset scan controller to use new settings
        scanController_.reset();
    }
#else
    QMessageBox::information(this, "Not Available",
        "DIY Stage support requires Qt SerialPort module.\n\n"
        "To enable this feature:\n"
        "1. Open Qt Maintenance Tool\n"
        "2. Select 'Add or Remove Components'\n"
        "3. Enable 'Qt Serial Port' under Additional Libraries\n"
        "4. Rebuild the application");
#endif
}

void MainWindow::onStartScan() {
    // F5 = toggle Start/Stop scanning using the new StitcherPipeline system.
    // The old ScanController (MockStage) path has been removed — it never moved
    // the real stage and always reported "Scan Complete" with 0 tiles.

    if (!camera_->isOpen()) {
        QMessageBox::warning(this, LM_TR("Chưa kết nối camera","Camera Not Connected"),
            LM_TR("Vui lòng kết nối camera trước khi quét.\n"
                  "Sử dụng bảng Camera bên trái để kết nối.",
                  "Please connect a camera before scanning.\n"
                  "Use the Camera panel on the left to connect."));
        return;
    }

    if (isAcquiring_) {
        // F5 while scanning → stop
        acquisitionPanel_->stopScanning();
    } else {
        // F5 to start → delegate to acquisition panel (StitcherPipeline)
        acquisitionPanel_->startScanning();
    }
}
