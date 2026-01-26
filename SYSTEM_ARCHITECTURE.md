# PathoCam - Mô Tả Chi Tiết Kiến Trúc Hệ Thống

> **Version:** 1.0.0
> **Ngày cập nhật:** 2026-01-12
> **Ngôn ngữ:** C++17
> **Framework:** Qt 6.10.1, OpenCV

---

## 1. Tổng Quan Hệ Thống

PathoCam là hệ thống **Manual Whole Slide Imaging (mWSI)** - một phần mềm quét và ghép ảnh vi mô học tự động/bán tự động. Hệ thống cho phép người dùng thu thập các tile hình ảnh từ kính hiển vi, ghép chúng thành ảnh toàn bộ slide (Whole Slide Image), và xuất ra định dạng chuẩn y tế.

### Các Tính Năng Chính:

- 📷 **Thu thập ảnh thời gian thực** từ camera kính hiển vi
- 🧩 **Ghép ảnh tự động** với thuật toán feature matching
- 🔬 **Điều khiển stage tự động** (GRBL-based DIY stages)
- 📁 **Xuất ảnh OME-TIFF/SVS** - định dạng chuẩn y tế
- 🌐 **IIIF Server** - xem ảnh qua web browser (OpenSeadragon)
- ⚡ **Hiệu chỉnh Flat-field** để cân bằng độ sáng

---

## 2. Cấu Trúc Thư Mục Dự Án

```
PathoCam/
├── CMakeLists.txt              # CMake root configuration
├── README.md                   # Hướng dẫn build & chạy
├── build.bat                   # Script build nhanh
├── build_release.bat           # Script build release
├── setup_env.bat               # Thiết lập môi trường
├── copy_dlls.bat               # Copy DLLs runtime
├── run.bat                     # Chạy ứng dụng
├── package_release.bat         # Đóng gói release
│
├── wsi_core/                   # 🔧 THƯ VIỆN CORE (C++ library)
│   ├── include/                # Header files
│   ├── src/                    # Implementation files
│   ├── test/                   # Unit tests
│   └── iiif_server/            # Python IIIF server
│
├── wsi_gui/                    # 🖥️ ỨNG DỤNG GUI (Qt6)
│   ├── src/                    # GUI source files
│   └── resources/              # Qt resources (.qrc)
│
├── wsi_server/                 # 🌐 IIIF TILE SERVER (C++)
│   ├── include/
│   ├── src/
│   └── web/                    # Web viewer files
│
├── build/                      # Build output (debug)
├── build_release/              # Build output (release)
├── build_tmp/                  # Temporary build
└── out/                        # Output artifacts
```

---

## 3. Kiến Trúc Module

### 3.1 Sơ Đồ Kiến Trúc Tổng Thể

```mermaid
graph TB
    subgraph GUI["wsi_gui (Qt6 Desktop)"]
        MW[MainWindow]
        CP[CameraPreview]
        SC[ScanningCanvas]
        AP[AcquisitionPanel]
        IV[ImageViewer]
        STC[StageControl]
    end

    subgraph CORE["wsi_core (C++ Library)"]
        CA[CameraAcquisition]
        MS[ManualStitcher]
        CANVAS[StitchingCanvas]
        GRBL[GrblStage]
        OME[OmeTiffWriter]
        PP[Preprocess]
        FE[FeatureExtraction]
        REG[Registration]
        BL[Blending]
        ROI[RoiProcessor]
        SCAN[ScanController]
        LMI[LandingMedImporter]
        CLOUD[CloudUpload]
    end

    subgraph SERVER["wsi_server (IIIF)"]
        IIIF[IIIF Tile Server]
        WEB[Web Viewer]
    end

    MW --> CA
    MW --> CANVAS
    MW --> SCAN
    AP --> MS
    SC --> CANVAS
    CP --> CA
    STC --> GRBL

    CA --> PP
    MS --> FE
    MS --> REG
    MS --> CANVAS
    CANVAS --> BL
    CANVAS --> OME
    SCAN --> GRBL
    SCAN --> CA

    OME --> IIIF
    IIIF --> WEB

    style GUI fill:#e1f5fe
    style CORE fill:#fff3e0
    style SERVER fill:#e8f5e9
```

---

## 4. Chi Tiết Module `wsi_core`

Thư viện core chứa tất cả logic xử lý ảnh và điều khiển phần cứng.

### 4.1 Danh Sách Module

| File                        | Mô Tả                                   | Kích Thước |
| --------------------------- | ----------------------------------------- | ------------- |
| `camera_acquisition.cpp`  | Thu thập frame từ camera                | 17.5 KB       |
| `manual_stitcher.cpp`     | Ghép ảnh thời gian thực               | 40.9 KB       |
| `stitching_canvas.cpp`    | Canvas lưu trữ tiles                    | 19.4 KB       |
| `ome_tiff_writer.cpp`     | Xuất file OME-TIFF/SVS                   | 22.7 KB       |
| `grbl_stage.cpp`          | Điều khiển stage GRBL                  | 16.4 KB       |
| `scan_controller.cpp`     | Điều phối quét tự động             | 13.5 KB       |
| `feature_extraction.cpp`  | Trích xuất features (ORB/SIFT)          | 7.5 KB        |
| `registration.cpp`        | Đăng ký ảnh (image registration)      | 9.2 KB        |
| `preprocess.cpp`          | Tiền xử lý (flat-field, white balance) | 10.6 KB       |
| `blending.cpp`            | Pha trộn tiles (multiband blending)      | 2.1 KB        |
| `roi_processor.cpp`       | Xử lý ROI (Region of Interest)          | 10.7 KB       |
| `landingmed_importer.cpp` | Import từ LandingMed scanner             | 12.2 KB       |
| `cloud_upload.cpp`        | Upload lên cloud (AWS S3/HTTP)           | 3.9 KB        |

### 4.2 Dependencies (CMake)

```cmake
# Required
- OpenCV           # Xử lý ảnh
- TIFF             # Đọc/ghi TIFF
- OpenSSL          # Crypto operations
- CURL             # HTTP requests
- nlohmann_json    # JSON parsing

# Optional
- Ceres Solver     # Bundle adjustment (global alignment)
- AWS SDK          # Cloud upload to S3
```

---

### 4.3 Class `CameraAcquisition`

Thu thập frame từ camera sử dụng Windows Media Foundation.

```cpp
namespace wsi {

struct CameraDevice {
    int index;
    std::string name;
    std::string path;      // Device path (\\?\usb#vid_...)
    std::string driver;
};

struct CameraFormat {
    int width, height;
    double fps;
    std::string fourcc;    // "MJPG", "YUY2", "RGB3"
};

struct CameraProperties {
    bool autoExposure;
    double exposure;           // Log2 scale (-6 = 1/64s)
    bool autoWhiteBalance;
    double whiteBalance;       // Color temperature (Kelvin)
    bool autoGain, autoFocus;
    double gain, focus;
    double brightness, contrast, saturation;
};

class CameraAcquisition {
public:
    static std::vector<CameraDevice> enumerateDevices();
    static std::vector<CameraFormat> getAvailableFormats(int deviceIndex);

    bool open(int deviceIndex, const CameraFormat& format);
    bool grabFrame(cv::Mat& frame, int64_t& timestamp);
    bool startCapture(FrameCallback callback);
    void stopCapture();

    bool setExposure(double value, bool autoMode);
    bool setWhiteBalance(double kelvin, bool autoMode);
    CameraFormat getCurrentFormat() const;
    double getActualFps() const;
};

}
```

---

### 4.4 Class `ManualStitcher`

Module ghép ảnh thời gian thực với các tính năng:

- **Blur detection** (Laplacian variance threshold)
- **Movement detection** (optical flow)
- **Feature matching** (ORB descriptors)
- **Loop closure** (drift correction)
- **Global alignment** (bundle adjustment)

```cpp
namespace wsi {

struct ManualStitcherConfig {
    double blurThreshold = 100.0;        // Higher = sharper required
    double minMovement = 30.0;           // Pixels minimum movement
    double maxMovement = 300.0;          // Reject if too fast
    bool enableLoopClosure = true;       // Drift correction
    int globalAlignmentInterval = 20;    // Run every N tiles
    double loopClosureThreshold = 50.0;  // Distance in pixels
    int minLoopClosureMatches = 30;
};

struct StitchResult {
    bool captured;            // Was frame captured?
    bool tooBlurry;           // Rejected due to blur
    bool notEnoughMovement;   // Rejected - not moved enough
    bool tooMuchMovement;     // Rejected - moved too fast
    double blurScore;         // Laplacian variance score
    double movementScore;     // Pixels moved
    int matchCount;           // Feature matches found
    cv::Point2d offset;       // Translation from previous
    bool loopClosed;          // Loop closure detected
    double driftCorrection;   // Drift corrected (pixels)
};

class ManualStitcher {
public:
    ManualStitcher(StitchingCanvas* canvas, const ManualStitcherConfig& config);

    void start();
    void stop();
    bool isRunning();

    // Process frame - returns stitch result
    StitchResult processFrame(const cv::Mat& frame);

    // Force capture current frame regardless of blur/movement
    StitchResult forceCaptureFrame(const cv::Mat& frame);

    // Get current stitched preview
    cv::Mat getCurrentPreview(int maxWidth = 800);

    int getTileCount();
    void setProgressCallback(ProgressCallback cb);
    void setCanvasUpdateCallback(CanvasUpdateCallback cb);
};

}
```

---

### 4.5 Class `StitchingCanvas`

Canvas lưu trữ tiles theo pyramid levels với các tính năng blending nâng cao.

```cpp
namespace wsi {

class StitchingCanvas {
public:
    StitchingCanvas(int tileSize = 256);

    // Insert tile at pyramid level
    void insertTile(int level, const cv::Mat& warpedImg, int offsetX, int offsetY);

    // Get tile (creates empty if not present)
    cv::Mat getTile(int level, int tileX, int tileY);

    // Export level as single image
    cv::Mat exportLevel(int level) const;

    // File I/O (.pcam format)
    bool saveToFile(const std::string& path) const;
    bool loadFromFile(const std::string& path);

    // Blending settings
    void setBlendingEnabled(bool enabled);
    void setBlendWidth(int width);                    // Feather edge width
    void setGainCompensationEnabled(bool enabled);    // Brightness equalization
    void setMultiBandBlendingEnabled(bool enabled);   // Seamless transitions
    void setNumBlendBands(int bands);                 // Pyramid levels (1-6)

    size_t getTileCount() const;
    bool getBounds(int level, int& minX, int& minY, int& maxX, int& maxY) const;
};

}
```

---

### 4.6 Class `GrblStage`

Điều khiển stage DIY sử dụng firmware GRBL (Arduino-based).

```cpp
namespace wsi {

struct StagePosition {
    double x, y, z;    // Position in mm
};

struct StageLimits {
    double minX, maxX;
    double minY, maxY;
    double minZ, maxZ;
};

class GrblStage : public StageInterface {
public:
    GrblStage(const std::string& port, int baudRate = 115200);

    // StageInterface implementation
    bool initialize();
    bool isConnected() const;
    void disconnect();

    bool home();                              // Home all axes
    bool homeXY();                            // Home X and Y only
    bool homeZ();                             // Home Z only

    bool moveTo(double x, double y);          // Absolute move
    bool moveToZ(double z);
    bool moveTo(const StagePosition& pos);

    bool moveBy(double dx, double dy);        // Relative move
    bool moveByZ(double dz);

    StagePosition getPosition() const;
    StageLimits getLimits() const;

    void setSpeed(double speedXY, double speedZ);
    void setStepsPerMm(double stepsX, double stepsY, double stepsZ);
    void setAcceleration(double accelXY, double accelZ);

    bool waitForMove(int timeoutMs = 10000);
    void stop();

    // GRBL-specific
    bool sendCommand(const std::string& cmd, std::string& response);
    bool queryStatus();
    bool isMoving() const;
};

// Factory function
std::unique_ptr<StageInterface> createStage(const std::string& type, const std::string& port);

}
```

---

### 4.7 Class `OmeTiffWriter`

Xuất ảnh sang định dạng chuẩn y tế OME-TIFF và SVS (Aperio).

```cpp
namespace wsi {

struct OmeMetadata {
    std::string imageName = "WSI Image";
    std::string imageDescription;

    // Physical dimensions (micrometers)
    double pixelSizeX = 0.25;   // um per pixel
    double pixelSizeY = 0.25;
    double pixelSizeZ = 1.0;

    // Acquisition info
    std::string instrumentModel = "Manual WSI Scanner";
    std::string objectiveLens = "40x";
    double magnification = 40.0;
    double numericalAperture = 0.95;

    // Channel info
    std::string channelName = "Brightfield";
    std::string illuminationType = "Transmitted";
    std::string acquisitionDate;  // Auto-generated if empty
};

// Write pyramidal tiled OME-TIFF
bool writeOmeTiff(const std::string& outputPath,
                  const StitchingCanvas& canvas,
                  const OmeMetadata& metadata,
                  int levels = 4);

// Write SVS (Aperio-compatible, supported by OpenSlide/QuPath)
bool writeSvs(const std::string& outputPath,
              const StitchingCanvas& canvas,
              const OmeMetadata& metadata,
              int levels = 4,
              int jpegQuality = 85);

// Generate OME-XML metadata
std::string generateOmeXml(const OmeMetadata& metadata,
                           int width, int height, int channels,
                           int bitsPerSample, int pyramidLevels);

}
```

---

## 5. Chi Tiết Module `wsi_gui`

Ứng dụng GUI desktop sử dụng Qt6.

### 5.1 Danh Sách Components

| File                          | Mô Tả                             |
| ----------------------------- | ----------------------------------- |
| `mainwindow.cpp`            | Cửa sổ chính, quản lý layout   |
| `camerapreview.cpp`         | Hiển thị live preview camera      |
| `scanningcanvas.cpp`        | Canvas hiển thị tiles đang ghép |
| `acquisitionpanel.cpp`      | Panel điều khiển thu thập       |
| `stagecontrol.cpp`          | Điều khiển stage thủ công      |
| `calibrationdialog.cpp`     | Dialog hiệu chỉnh flat-field      |
| `exportdialog.cpp`          | Dialog xuất file                   |
| `settingsdialog.cpp`        | Cài đặt ứng dụng               |
| `stage_settings_dialog.cpp` | Cấu hình stage GRBL               |
| `imageviewer.cpp`           | Xem ảnh đã ghép                 |

### 5.2 Qt6 Modules Sử Dụng

```cmake
Qt6::Core
Qt6::Gui
Qt6::Widgets
Qt6::Multimedia
Qt6::MultimediaWidgets
Qt6::OpenGL
Qt6::OpenGLWidgets
Qt6::Concurrent
Qt6::SerialPort    # Optional - for DIY stage
```

### 5.3 Class `MainWindow`

```cpp
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow();

private slots:
    void onNewProject();
    void onOpenProject();
    void onSaveProject();
    void onImportLandingMed();
    void onExport();
    void onSettings();
    void onCalibration();

    void onCameraConnected();
    void onCameraDisconnected();
    void onFrameCaptured();

    void onAcquisitionStarted();
    void onAcquisitionProgress(int current, int total);
    void onAcquisitionCompleted();
    void onAcquisitionError(const QString& error);

    void onPreviewUpdated(const QImage& preview);
    void onLiveFrameUpdated(const QImage& frame, double posX, double posY);
    void onBackgroundUpdated(const QImage& background);

    void onStartScan();
    void onStageSettings();

private:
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

    // Core components
    std::unique_ptr<wsi::CameraAcquisition> camera_;
    std::unique_ptr<wsi::StitchingCanvas> canvas_;
    std::unique_ptr<wsi::ScanController> scanController_;

    // Calibration
    wsi::FlatFieldCalibration calibration_;
    wsi::StageHardwareConfig stageConfig_;
};
```

---

## 6. IIIF Server

Server web để xem ảnh WSI qua browser sử dụng OpenSeadragon.

### 6.1 Python Server (FastAPI/Uvicorn)

```bash
# Chạy server
cd wsi_core/iiif_server
uvicorn server:app --host 127.0.0.1 --port 8000

# Mở browser
http://localhost:8000
```

### 6.2 Files

| File           | Mô Tả                                       |
| -------------- | --------------------------------------------- |
| `server.py`  | FastAPI server phục vụ IIIF tiles (11.9 KB) |
| `index.html` | Web viewer với OpenSeadragon (1.1 KB)        |

---

## 7. Build System

### 7.1 CMake Options

```cmake
BUILD_GUI=ON       # Build Qt6 GUI application
BUILD_SERVER=ON    # Build IIIF tile server
BUILD_TESTS=ON     # Build test harness
```

### 7.2 Build Commands

```batch
# Thiết lập môi trường
.\setup_env.bat

# Build debug
.\build.bat

# Build release
.\build_release.bat

# Chạy ứng dụng
cd build_tmp\Release
wsi_gui.exe
```

### 7.3 Environment Variables

| Variable                 | Mô Tả                       |
| ------------------------ | ----------------------------- |
| `QT6_PATH`             | Đường dẫn Qt 6.10.1       |
| `Qt6_DIR`              | CMake Qt6 config directory    |
| `OPENCV_PATH`          | Đường dẫn OpenCV build    |
| `OpenCV_DIR`           | CMake OpenCV config directory |
| `VCPKG_PATH`           | Đường dẫn vcpkg           |
| `CMAKE_TOOLCHAIN_FILE` | vcpkg CMake toolchain         |
| `VULKAN_SDK`           | (Optional) Vulkan SDK path    |

---

## 8. Workflow Sử Dụng

### 8.1 Quy Trình Quét Bán Tự Động

```mermaid
sequenceDiagram
    participant User
    participant GUI
    participant Camera
    participant Stitcher
    participant Canvas
    participant Writer

    User->>GUI: Mở camera
    GUI->>Camera: open(deviceIndex)
    Camera-->>GUI: Camera ready

    User->>GUI: Bắt đầu quét
    GUI->>Stitcher: start()

    loop Mỗi frame
        Camera->>Stitcher: processFrame(frame)
        Stitcher->>Stitcher: checkBlur()
        Stitcher->>Stitcher: checkMovement()
        Stitcher->>Stitcher: extractFeatures()
        Stitcher->>Stitcher: matchFeatures()
        Stitcher->>Canvas: insertTile(level, tile, offset)
        Stitcher-->>GUI: StitchResult
        GUI->>GUI: updatePreview()
    end

    User->>GUI: Dừng quét
    GUI->>Stitcher: stop()

    User->>GUI: Xuất OME-TIFF
    GUI->>Writer: writeOmeTiff(path, canvas, metadata)
    Writer-->>GUI: Success
```

### 8.2 Quy Trình Quét Tự Động (với Stage)

```mermaid
sequenceDiagram
    participant User
    participant GUI
    participant ScanController
    participant Stage
    participant Camera
    participant Canvas

    User->>GUI: Cấu hình ROI
    User->>GUI: Bắt đầu Auto-Scan

    GUI->>ScanController: startScan(roi)
    ScanController->>Stage: home()
    Stage-->>ScanController: Homed

    loop Mỗi tile trong grid
        ScanController->>Stage: moveTo(x, y)
        Stage-->>ScanController: Position reached
        ScanController->>Camera: grabFrame()
        Camera-->>ScanController: Frame
        ScanController->>Canvas: insertTile()
        ScanController-->>GUI: Progress update
    end

    ScanController-->>GUI: Scan complete
```

---

## 9. Định Dạng File

### 9.1 Project File (.pcam)

Định dạng binary tự định nghĩa để lưu trạng thái canvas:

- Header: magic number, version, tile count
- Tile data: level, position, compressed image data

### 9.2 Output Formats

| Format   | Extension     | Mô Tả                              |
| -------- | ------------- | ------------------------------------ |
| OME-TIFF | `.ome.tiff` | Chuẩn Open Microscopy Environment   |
| SVS      | `.svs`      | Aperio format (BigTIFF + JPEG tiles) |

---

## 10. Hardware Requirements

### 10.1 Camera

- USB camera với resolution ≥ 2MP
- Hỗ trợ MJPEG hoặc YUY2
- Ví dụ: Euromex DC-5000F (5MP USB 3.0)

### 10.2 Stage (Optional)

- GRBL-compatible CNC controller
- Arduino Uno/Nano + GRBL firmware 1.1h
- Stepper motors (NEMA 17 recommended)
- Serial connection (115200 baud)

### 10.3 Minimum PC Specs

- Windows 10/11 64-bit
- Intel Core i5 / AMD Ryzen 5 hoặc cao hơn
- 16 GB RAM (32 GB recommended cho ảnh lớn)
- GPU với OpenGL 3.3+ support
- SSD với ≥ 100 GB free space

---

## 11. License & Credits

- **OpenCV**: BSD License
- **Qt6**: LGPL v3 / Commercial
- **libtiff**: MIT-like License
- **nlohmann/json**: MIT License
- **Ceres Solver**: BSD License
- **OpenSeadragon**: BSD License

---

_Tài liệu này được tạo tự động từ mã nguồn PathoCam._
