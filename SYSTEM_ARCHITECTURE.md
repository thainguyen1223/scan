# ABT Scanner - Mô Tả Chi Tiết Kiến Trúc Hệ Thống

> **Version:** 2.0.0
> **Ngày cập nhật:** 2026-03-10
> **Ngôn ngữ:** C++17
> **Framework:** Qt 6.10.1, OpenCV, ToupCam SDK

---

## 1. Tổng Quan Hệ Thống

ABT Scanner là hệ thống **Manual Whole Slide Imaging (mWSI)** - một phần mềm quét và ghép ảnh vi mô học tự động/bán tự động. Hệ thống cho phép người dùng thu thập các tile hình ảnh từ kính hiển vi, ghép chúng thành ảnh toàn bộ slide (Whole Slide Image), và xuất ra định dạng chuẩn y tế.

### Mục Tiêu:
- **FREE alternative** cho các hệ thống quét slide thương mại như Promicra PRO-SCAN
- Hỗ trợ camera từ nhiều hãng khác nhau (ToupCam, CMEX, DirectShow cameras)
- Quét mượt mà với **Follow Camera Mode** như ToupView

### Các Tính Năng Chính:

- 📷 **Thu thập ảnh thời gian thực** từ camera kính hiển vi
- 🎥 **ToupCam SDK Integration** - Hỗ trợ native camera ToupTek với FPS cao
- 🧩 **Ghép ảnh tự động** với thuật toán feature matching (ORB)
- 🔄 **Loop Closure Detection** - Khớp ảnh khi quay lại vùng đã quét
- 📍 **Follow Camera Mode** - Canvas theo camera như ToupView
- 🔬 **Điều khiển stage tự động** (GRBL-based DIY stages)
- 📁 **Xuất ảnh OME-TIFF/SVS** - định dạng chuẩn y tế
- 🌐 **IIIF Server** - xem ảnh qua web browser (OpenSeadragon)
- ⚡ **Auto-downscaling** cho camera high-res (9MP+)

---

## 2. Cấu Trúc Thư Mục Dự Án

```
ABTScanner/
├── CMakeLists.txt              # CMake root configuration
├── README.md                   # Hướng dẫn build & chạy
├── SYSTEM_ARCHITECTURE.md      # File này - tài liệu kiến trúc
├── DEPENDENCIES.md             # Danh sách dependencies
├── build.bat                   # Script build nhanh
├── build_release.bat           # Script build release
├── setup_env.bat               # Thiết lập môi trường
├── copy_dlls.bat               # Copy DLLs runtime
├── package_release.bat         # Đóng gói release
│
├── libs/                       # 📚 EXTERNAL LIBRARIES
│   └── toupcam/                # ToupCam SDK
│       ├── include/            # toupcam.h header
│       └── lib/                # toupcam.lib, toupcam.dll
│
├── wsi_core/                   # 🔧 THƯ VIỆN CORE (C++ library)
│   ├── include/                # Header files
│   │   ├── camera_acquisition.h
│   │   ├── toupcam_acquisition.h   # NEW: ToupCam native support
│   │   ├── manual_stitcher.h
│   │   ├── stitching_canvas.h
│   │   └── ...
│   ├── src/                    # Implementation files
│   │   ├── camera_acquisition.cpp
│   │   ├── toupcam_acquisition.cpp # NEW: ToupCam SDK wrapper
│   │   ├── manual_stitcher.cpp
│   │   └── ...
│   └── iiif_server/            # Python IIIF server
│
├── wsi_gui/                    # 🖥️ ỨNG DỤNG GUI (Qt6)
│   ├── src/                    # GUI source files
│   │   ├── mainwindow.cpp
│   │   ├── camerapreview.cpp   # Camera selection & preview
│   │   ├── scanningcanvas.cpp  # Canvas với Follow Mode
│   │   ├── acquisitionpanel.cpp
│   │   └── ...
│   └── resources/              # Qt resources (.qrc)
│
├── wsi_server/                 # 🌐 IIIF TILE SERVER (C++)
│   ├── include/
│   ├── src/
│   └── web/                    # Web viewer files
│
├── build/                      # Build output (debug)
├── build_release/              # Build output (release)
└── build_tmp/                  # Temporary build
```

---

## 3. Kiến Trúc Module

### 3.1 Sơ Đồ Kiến Trúc Tổng Thể

```mermaid
graph TB
    subgraph GUI["wsi_gui (Qt6 Desktop)"]
        MW[MainWindow]
        CP[CameraPreview]
        SC[ScanningCanvas<br/>+ Follow Mode]
        AP[AcquisitionPanel]
        IV[ImageViewer]
        STC[StageControl]
    end

    subgraph CORE["wsi_core (C++ Library)"]
        CA[CameraAcquisition]
        TCA[ToupCamAcquisition<br/>NEW: Native SDK]
        MS[ManualStitcher<br/>+ Loop Closure]
        CANVAS[StitchingCanvas]
        GRBL[GrblStage]
        OME[OmeTiffWriter]
        PP[Preprocess]
        FE[FeatureExtraction]
        REG[Registration]
        BL[Blending]
    end

    subgraph SDK["External SDKs"]
        TSDK[ToupCam SDK]
        DS[DirectShow/WMF]
    end

    MW --> CA
    MW --> CANVAS
    AP --> MS
    SC --> CANVAS
    CP --> CA
    STC --> GRBL

    CA --> TCA
    CA --> DS
    TCA --> TSDK

    MS --> FE
    MS --> REG
    MS --> CANVAS
    CANVAS --> BL
    CANVAS --> OME

    style GUI fill:#e1f5fe
    style CORE fill:#fff3e0
    style SDK fill:#fce4ec
```

---

## 4. Chi Tiết Module `wsi_core`

### 4.1 Camera Acquisition Architecture

```
┌─────────────────────────────────────────────────────────────┐
│                    CameraAcquisition                         │
│  (Unified interface for all camera types)                   │
├─────────────────────────────────────────────────────────────┤
│  - enumerateDevices()                                       │
│  - open(deviceIndex)                                        │
│  - grabFrame(frame)                                         │
│  - setResolutionIndex(index)                                │
│  - flushFrames()           ← NEW: Clear pending frames      │
│  - getActualFps()                                           │
└──────────────┬────────────────────────┬─────────────────────┘
               │                        │
    ┌──────────▼──────────┐  ┌──────────▼──────────┐
    │  ToupCamAcquisition │  │  DirectShow/WMF     │
    │  (Native SDK)       │  │  (OpenCV backend)   │
    ├─────────────────────┤  ├─────────────────────┤
    │ - USB 3.0 support   │  │ - Standard UVC      │
    │ - Hardware speed    │  │ - Webcams           │
    │ - Low latency       │  │ - MJPEG/YUY2        │
    │ - Multi-resolution  │  │                     │
    └─────────────────────┘  └─────────────────────┘
```

### 4.2 ToupCam SDK Integration (NEW)

```cpp
// File: wsi_core/include/toupcam_acquisition.h

namespace wsi {

struct ToupCamDevice {
    int index;
    std::string name;
    std::string id;
    unsigned int maxWidth, maxHeight;
    int numResolutions;
    int maxSpeedLevel;
    bool isUSB3;           // True if USB 3.0 camera
    bool isUSB3OverUSB2;   // USB 3.0 camera on USB 2.0 port (warning!)
};

class ToupCamAcquisition {
public:
    static std::vector<ToupCamDevice> enumerateDevices();
    static std::vector<ToupCamResolution> getResolutions(int deviceIndex);

    bool open(int deviceIndex);
    bool setResolution(unsigned int resolutionIndex);
    bool grabFrame(cv::Mat& frame, int timeoutMs = 100);

    void flushFrames();           // Clear pending frames
    double getActualFps() const;

    // Speed control
    bool setSpeedLevel(unsigned short level);
    unsigned short getMaxSpeedLevel() const;
};

}
```

#### ToupCam SDK Optimizations Applied:

```cpp
// Trong toupcam_acquisition.cpp::open()

// 1. Maximum speed level
Toupcam_put_Speed(handle, maxSpeed);

// 2. Multi-threaded processing
Toupcam_put_Option(handle, TOUPCAM_OPTION_MULTITHREAD, 1);

// 3. Fast demosaic (BILINEAR instead of EA)
Toupcam_put_Option(handle, TOUPCAM_OPTION_DEMOSAIC, 0);  // 0=BILINEAR

// 4. 8-bit mode for faster transfer
Toupcam_put_Option(handle, TOUPCAM_OPTION_BITDEPTH, 0);

// 5. Reduced backend buffer for low latency
Toupcam_put_Option(handle, TOUPCAM_OPTION_BACKEND_DEQUE_LENGTH, 2);
```

### 4.3 ManualStitcher với Loop Closure (Improved)

```cpp
// File: wsi_core/include/manual_stitcher.h

struct ManualStitcherConfig {
    // Basic settings
    double blurThreshold = 100.0;
    double minMovement = 30.0;
    double maxMovement = 300.0;
    int minMatchCount = 20;

    // High-res camera optimization (NEW)
    int maxProcessingWidth = 1920;    // Downscale for feature detection
    int maxProcessingHeight = 1080;
    bool autoDownscaleForProcessing = true;

    // Loop closure (IMPROVED)
    bool enableGlobalAlignment = true;
    double loopClosureThreshold = 500.0;     // Increased from 50 → 500
    int minLoopClosureMatches = 20;          // Reduced from 30 → 20
    bool aggressiveRelocalization = true;    // NEW: Search ALL keyframes
};
```

#### Loop Closure Flow:

```
┌─────────────────────────────────────────────────────────────┐
│                    Frame Processing                          │
└─────────────────────────────────────────────────────────────┘
                            │
                            ▼
            ┌───────────────────────────┐
            │  Extract ORB features     │
            │  (downscaled to 1920x1080)│
            └───────────────────────────┘
                            │
                            ▼
            ┌───────────────────────────┐
            │  Match with previous frame│
            │  → Calculate translation  │
            └───────────────────────────┘
                            │
                            ▼
            ┌───────────────────────────┐
            │  detectLoopClosure()      │
            │  Search ALL keyframes     │  ← aggressiveRelocalization
            │  if inliers > threshold   │
            │  → Store constraint       │
            └───────────────────────────┘
                            │
                            ▼
            ┌───────────────────────────┐
            │  runGlobalAlignment()     │
            │  Every 20 tiles           │
            │  → Adjust all positions   │
            └───────────────────────────┘
                            │
                            ▼
            ┌───────────────────────────┐
            │  Insert into canvas       │
            │  (full resolution)        │
            └───────────────────────────┘
```

---

## 5. Chi Tiết Module `wsi_gui`

### 5.1 ScanningCanvas với Follow Mode (NEW)

```cpp
// File: wsi_gui/src/scanningcanvas.h

class ScanningCanvas : public QWidget {
    Q_OBJECT

public:
    // Follow camera mode - like ToupView
    void setFollowCamera(bool follow);
    bool isFollowingCamera() const;

public slots:
    void toggleFollowCamera();  // Press 'F' to toggle

private:
    bool followCamera_ = true;   // Default ON
    double followZoom_ = 1.0;    // Fixed zoom when following
};
```

#### Follow Mode Behavior:

| Trạng thái | Behavior |
|------------|----------|
| Follow ON | Canvas tự động pan theo live frame, zoom cố định ~60% cửa sổ |
| Follow OFF | User tự do pan/zoom để xem lại vùng đã quét |
| Kéo chuột | Tự động TẮT follow mode |
| Zoom (scroll) | Tự động TẮT follow mode |
| Nhấn 'F' | Toggle ON/OFF |

#### Keyboard Shortcuts:

| Key | Action |
|-----|--------|
| **F** | Toggle Follow Camera mode |
| **+** / **=** | Zoom in |
| **-** | Zoom out |
| **Home** | Fit to window |
| **0** | Reset view |

### 5.2 CameraPreview với ToupCam Support

```cpp
// File: wsi_gui/src/camerapreview.cpp

void CameraPreview::updateResolutionList() {
#ifdef HAVE_TOUPCAM
    if (targetDevice->backend == CameraBackend::ToupCam) {
        // Load native ToupCam resolutions
        auto resolutions = ToupCamAcquisition::getResolutions(toupIndex);

        // Example output:
        //   [0] 4096x2160  (17 fps)
        //   [1] 2048x1080  (60 fps) ← Auto-selected
        //   [2] 1024x540   (120 fps)

        // Auto-select index 1 for better FPS
        if (resolutions.size() > 1) {
            resolutionCombo_->setCurrentIndex(1);
        }
    }
#endif
}
```

---

## 6. Camera Support Matrix

### 6.1 Supported Cameras

| Camera | SDK | Resolution | Max FPS | Notes |
|--------|-----|------------|---------|-------|
| ToupCam E3ISPM09000KPA | ToupCam SDK | 4096×2160 | 34 fps | **Recommended** |
| ToupCam E3ISPM09000KPB | ToupCam SDK | 3008×3000 | 40 fps | Square sensor |
| CMEX DC-5000F | DirectShow | 2592×1944 | 15 fps | USB 2.0 |
| Generic UVC | DirectShow | Varies | Varies | Any USB camera |

### 6.2 Performance Comparison

| Scenario | CMEX 5MP (USB 2.0) | ToupCam 9MP @ 4K | ToupCam 9MP @ 2K |
|----------|-------------------|------------------|------------------|
| Resolution | 2592×1944 | 4096×2160 | 2048×1080 |
| FPS | ~15 fps | ~17 fps | ~60 fps |
| Data rate | ~15 MB/frame | ~26 MB/frame | ~6.6 MB/frame |
| Scan speed | Slow | Very slow | **Fast** |

**Recommendation:** Sử dụng resolution 2K (index 1) cho ToupCam 9MP để đạt 60fps khi quét.

---

## 7. Workflow Sử Dụng

### 7.1 Quy Trình Quét Thủ Công

```mermaid
sequenceDiagram
    participant User
    participant GUI
    participant Camera
    participant Stitcher
    participant Canvas

    User->>GUI: 1. Click "Refresh" to detect cameras
    GUI->>Camera: enumerateDevices()
    Camera-->>GUI: Device list (ToupCam, DirectShow)

    User->>GUI: 2. Select camera & resolution
    Note right of GUI: Auto-select 2K for ToupCam

    User->>GUI: 3. Click "Connect"
    GUI->>Camera: open(deviceIndex)
    GUI->>Camera: setResolutionIndex(1)  # 2K
    Camera-->>GUI: Connected: 2048x1080 [ToupCam]

    User->>GUI: 4. Click "Start Scanning"
    GUI->>Stitcher: configureForScanning()
    GUI->>Camera: flushFrames()  # Clear buffer
    GUI->>Canvas: setFollowCamera(true)

    loop Mỗi frame (60fps)
        Camera->>Stitcher: processFrame(frame)
        Stitcher->>Stitcher: Blur check, Movement check
        Stitcher->>Stitcher: Feature matching

        alt Quay lại vùng đã quét
            Stitcher->>Stitcher: detectLoopClosure()
            Stitcher->>Stitcher: runGlobalAlignment()
        end

        Stitcher->>Canvas: insertTile()
        Stitcher-->>GUI: StitchResult

        GUI->>Canvas: setLiveFrame(frame, position)
        Note right of Canvas: Follow mode: auto-pan
    end

    User->>GUI: 5. Click "Stop"
    User->>GUI: 6. Export OME-TIFF
```

### 7.2 Follow Camera Mode Flow

```
┌─────────────────────────────────────────────────────────────┐
│                    setLiveFrame() called                     │
└─────────────────────────────────────────────────────────────┘
                            │
                            ▼
            ┌───────────────────────────┐
            │  followCamera_ == true ?  │
            └───────────────────────────┘
                   │           │
                 Yes          No
                   │           │
                   ▼           ▼
    ┌──────────────────────┐   ┌──────────────────────┐
    │  Auto-pan canvas to  │   │  Keep current view   │
    │  center live frame   │   │  (user controls)     │
    │                      │   │                      │
    │  zoom_ = 60% window  │   │  User can pan/zoom   │
    │  pan_ = -frameCenter │   │  to see scanned area │
    └──────────────────────┘   └──────────────────────┘
                   │           │
                   ▼           ▼
            ┌───────────────────────────┐
            │  scheduleUpdate()         │
            │  (throttled 60fps)        │
            └───────────────────────────┘
```

---

## 8. Build Instructions

### 8.1 Prerequisites

```batch
# Required
- Visual Studio 2022 (Desktop development with C++)
- Qt 6.10.1 (MSVC 2022 64-bit)
- OpenCV 4.x
- vcpkg (for dependencies)

# Optional
- ToupCam SDK (libs/toupcam/)
- Vulkan SDK
- CUDA Toolkit
```

### 8.2 ToupCam SDK Setup

```batch
# 1. Download SDK from ToupTek website
# 2. Extract to libs/toupcam/
#    Structure:
#    libs/toupcam/
#    ├── include/
#    │   └── toupcam.h
#    └── lib/
#        ├── toupcam.lib
#        └── toupcam.dll

# CMake will auto-detect and enable HAVE_TOUPCAM
```

### 8.3 Build Commands

```batch
# Setup environment
.\setup_env.bat

# Build
.\build.bat

# Run
cd build_tmp\Release
wsi_gui.exe
```

### 8.4 CMake Configuration

```cmake
# wsi_core/CMakeLists.txt

# ToupCam SDK detection
set(TOUPCAM_SDK_DIR "${CMAKE_SOURCE_DIR}/libs/toupcam")
if(EXISTS "${TOUPCAM_SDK_DIR}/include/toupcam.h")
    set(TOUPCAM_FOUND TRUE)
    target_compile_definitions(wsi_core PUBLIC HAVE_TOUPCAM)
    target_include_directories(wsi_core PUBLIC "${TOUPCAM_SDK_DIR}/include")
    target_link_libraries(wsi_core PUBLIC "${TOUPCAM_SDK_DIR}/lib/toupcam.lib")
endif()
```

---

## 9. Configuration Reference

### 9.1 ManualStitcherConfig

| Parameter | Default | Description |
|-----------|---------|-------------|
| `blurThreshold` | 100.0 | Higher = sharper required |
| `minMovement` | 30.0 | Minimum pixels to move |
| `maxMovement` | 300.0 | Maximum pixels (reject if too fast) |
| `minMatchCount` | 20 | Minimum feature matches |
| `maxProcessingWidth` | 1920 | Downscale target for feature detection |
| `maxProcessingHeight` | 1080 | Downscale target |
| `autoDownscaleForProcessing` | true | Auto-downscale high-res frames |
| `enableGlobalAlignment` | true | Enable loop closure |
| `loopClosureThreshold` | 500.0 | Search radius for loop closure |
| `minLoopClosureMatches` | 20 | Minimum matches for loop closure |
| `aggressiveRelocalization` | true | Search ALL keyframes |

### 9.2 ToupCam SDK Options

| Option | Value | Description |
|--------|-------|-------------|
| `TOUPCAM_OPTION_MULTITHREAD` | 1 | Enable multi-threaded processing |
| `TOUPCAM_OPTION_DEMOSAIC` | 0 | BILINEAR (fastest) |
| `TOUPCAM_OPTION_BITDEPTH` | 0 | 8-bit mode |
| `TOUPCAM_OPTION_BACKEND_DEQUE_LENGTH` | 2 | Low latency buffer |
| `TOUPCAM_OPTION_FLUSH` | 3 | Flush hardware + software buffers |

---

## 10. Troubleshooting

### 10.1 Camera Issues

| Problem | Solution |
|---------|----------|
| ToupCam not detected | Check libs/toupcam/ SDK files |
| Low FPS with ToupCam | Select resolution index 1 (2K) |
| FPS stuck at ~17 | Camera at 4K, switch to 2K |
| USB 2.0 warning | Connect to USB 3.0 port (blue) |
| Resolution dropdown wrong | Rebuild after CMakeLists fix |

### 10.2 Stitching Issues

| Problem | Solution |
|---------|----------|
| Images don't align | Move camera slower |
| Loop closure not working | Move back to scanned area slowly |
| Lag during scanning | Use 2K resolution |
| Preview freezing | Check camera connection |

### 10.3 Console Debug Output

```
# Expected output when connecting ToupCam:
ToupCam: E3ISPM09000KPA (4096x2160) USB3.0 Speed:2 Res:3
ToupCam device detected, loading native resolutions...
Found 3 resolutions for ToupCam:
  [0] 4096x2160
  [1] 2048x1080
  [2] 1024x540
Auto-selected resolution index 1 for better FPS

# When connecting:
Connecting to device 0 with resolution index 1
ToupCam: Set speed level to maximum (2)
ToupCam: Multi-threaded processing enabled
ToupCam: Using BILINEAR demosaic (fastest)
ToupCam: Using 8-bit mode for faster transfer
ToupCam: Backend buffer reduced for low latency
ToupCam: Opened camera at 4096x2160
ToupCam: Resolution changed to 2048x1080
Resolution change succeeded
Camera connected: 2048x1080

# When starting scan:
=== Scanning Configuration ===
  - Flushed pending frames for fresh start
Current resolution: 2048x1080
  - Exposure set to fast mode (~1ms)
  - Frame processing: downscale to 1920x1080 for feature detection

# When loop closure detected:
Loop closure detected! Matched keyframe 5 with 45 inliers
```

---

## 11. References

### 11.1 SDKs & Libraries

| Library | URL | License |
|---------|-----|---------|
| ToupCam SDK | https://www.touptek.com/ | Proprietary (free) |
| OpenCV | https://opencv.org/ | BSD |
| Qt 6 | https://www.qt.io/ | LGPL v3 |
| nlohmann/json | https://github.com/nlohmann/json | MIT |
| Ceres Solver | http://ceres-solver.org/ | BSD |

### 11.2 Related Projects

| Project | Description |
|---------|-------------|
| Promicra PRO-SCAN | Commercial manual WSI scanner |
| ToupView | ToupTek's viewer software |
| OpenSlide | WSI reading library |
| QuPath | Digital pathology software |

### 11.3 Standards

| Standard | Description |
|----------|-------------|
| OME-TIFF | Open Microscopy Environment TIFF |
| SVS | Aperio slide format |
| IIIF | International Image Interoperability Framework |

---

## 12. Version History

| Version | Date | Changes |
|---------|------|---------|
| 1.0.0 | 2026-01-12 | Initial release |
| 1.1.0 | 2026-02-03 | ToupCam SDK, Follow Mode, Loop Closure improvements |

---

_Document generated from ABT Scanner source code._
_Last updated: 2026-03-10_
