# Danh Sách Thư Viện và Dependencies - ABT Scanner

Tài liệu này liệt kê tất cả các thư viện, công cụ và dependencies cần thiết để build và chạy dự án ABT Scanner.

## 📋 Mục Lục

- [Yêu Cầu Hệ Thống](#yêu-cầu-hệ-thống)
- [Công Cụ Build](#công-cụ-build)
- [Thư Viện C++ Chính](#thư-viện-c-chính)
- [Thư Viện Python (IIIF Server)](#thư-viện-python-iiif-server)
- [Thư Viện Tùy Chọn](#thư-viện-tùy-chọn)
- [Hướng Dẫn Cài Đặt](#hướng-dẫn-cài-đặt)

---

## 🖥️ Yêu Cầu Hệ Thống

| Thành Phần        | Phiên Bản | Bắt Buộc | Ghi Chú                                                 |
| ----------------- | --------- | -------- | ------------------------------------------------------- |
| **Windows**       | 10/11     | ✅       | Hệ điều hành                                            |
| **Visual Studio** | 2022      | ✅       | Community/Professional với Desktop development with C++ |
| **CMake**         | 3.16+     | ✅       | Build system                                            |
| **Git**           | Latest    | ✅       | Version control                                         |

---

## 🔧 Công Cụ Build

### 1. Visual Studio 2022

- **Phiên bản**: Community, Professional, hoặc Enterprise
- **Workload cần thiết**: Desktop development with C++
- **Download**: https://visualstudio.microsoft.com/downloads/

### 2. CMake

- **Phiên bản tối thiểu**: 3.16
- **Phiên bản khuyến nghị**: 3.25+
- **Download**: https://cmake.org/download/

### 3. vcpkg (Package Manager)

- **Repository**: https://github.com/microsoft/vcpkg
- **Cài đặt**:
  ```bat
  git clone https://github.com/microsoft/vcpkg.git C:\Users\Admin\Downloads\vcpkg
  cd C:\Users\Admin\Downloads\vcpkg
  .\bootstrap-vcpkg.bat
  ```
- **Thiết lập biến môi trường**:
  ```bat
  set VCPKG_PATH=C:\Users\Admin\Downloads\vcpkg
  set CMAKE_TOOLCHAIN_FILE=%VCPKG_PATH%\scripts\buildsystems\vcpkg.cmake
  ```

---

## 📚 Thư Viện C++ Chính

### 1. Qt 6.10.1 ⭐ (BẮT BUỘC)

- **Mục đích**: GUI framework cho ứng dụng desktop
- **Phiên bản**: 6.10.1
- **Compiler**: MSVC 2022 64-bit
- **Download**: https://www.qt.io/download
- **Modules cần thiết**:
  - Qt6Core
  - Qt6Gui
  - Qt6Widgets
  - Qt6OpenGL
  - Qt6OpenGLWidgets
- **Biến môi trường**:
  ```bat
  set QT6_PATH=F:\Data\Qt\6.10.1\msvc2022_64
  set Qt6_DIR=%QT6_PATH%\lib\cmake\Qt6
  set PATH=%QT6_PATH%\bin;%PATH%
  ```

### 2. OpenCV ⭐ (BẮT BUỘC)

- **Mục đích**: Computer vision, xử lý ảnh, camera capture
- **Phiên bản khuyến nghị**: 4.8.0+
- **Build**: Pre-built cho MSVC hoặc build từ source
- **Download**: https://opencv.org/releases/

#### Cài đặt qua vcpkg (Khuyến nghị):

```bat
vcpkg install opencv[core,highgui,imgproc,videoio]:x64-windows
```

#### Hoặc download pre-built:

- **Download**: https://github.com/opencv/opencv/releases
- **Giải nén vào**: `C:\Users\Admin\Downloads\opencv\build`
- **Biến môi trường**:
  ```bat  
  set OPENCV_PATH=C:\Users\Admin\Downloads\opencv\build
  set OpenCV_DIR=%OPENCV_PATH%\x64\vc16
  set PATH=%OPENCV_PATH%\x64\vc16\bin;%PATH%
  ```

#### Modules OpenCV được sử dụng:

- `core` - Core functionality
- `imgproc` - Image processing
- `highgui` - High-level GUI
- `videoio` - Video I/O
- `imgcodecs` - Image codecs (JPEG, PNG, TIFF)

### 3. libtiff ⭐ (BẮT BUỘC)

- **Mục đích**: Đọc/ghi file TIFF và OME-TIFF
- **Cài đặt qua vcpkg**:
  ```bat
  vcpkg install tiff:x64-windows
  ```

### 4. nlohmann-json ⭐ (BẮT BUỘC)

- **Mục đích**: Parse và generate JSON (cho IIIF manifest)
- **Repository**: https://github.com/nlohmann/json
- **Cài đặt qua vcpkg**:
  ```bat
  vcpkg install nlohmann-json:x64-windows
  ```

### 5. libcurl (Tùy chọn)

- **Mục đích**: HTTP client cho IIIF server communication
- **Cài đặt qua vcpkg**:
  ```bat
  vcpkg install curl:x64-windows
  ```

---

## 🐍 Thư Viện Python (IIIF Server)

### Python Runtime

- **Phiên bản**: Python 3.8+
- **Download**: https://www.python.org/downloads/

### Dependencies Python

Tạo file `requirements.txt` trong thư mục `wsi_core/iiif_server/`:

```txt
# Web Framework
fastapi>=0.104.0
uvicorn[standard]>=0.24.0

# Image Processing
Pillow>=10.0.0
numpy>=1.24.0   

# TIFF Support
tifffile>=2023.7.0

# Optional: Performance
python-multipart>=0.0.6
aiofiles>=23.2.0
```

### Cài đặt Python dependencies:

```bat
cd wsi_core\iiif_server
pip install -r requirements.txt
```

---

## 🔌 Thư Viện Tùy Chọn

### 1. Vulkan SDK (Tùy chọn)

- **Mục đích**: GPU acceleration cho rendering
- **Download**: https://vulkan.lunarg.com/
- **Ghi chú**: Hiện tại đã DISABLE trong CMake, không bắt buộc
- **Biến môi trường** (nếu cần):
  ```bat
  set VULKAN_SDK=C:\VulkanSDK\1.3.xxx.x
  set PATH=%VULKAN_SDK%\Bin;%PATH%
  ```

### 2. CUDA Toolkit (Tùy chọn)

- **Mục đích**: GPU acceleration cho OpenCV operations
- **Phiên bản**: 11.x hoặc 12.x
- **Download**: https://developer.nvidia.com/cuda-downloads
- **Ghi chú**: Hiện tại đã DISABLE trong CMake (`OpenCV_CUDA OFF`)
- **Yêu cầu**: NVIDIA GPU với compute capability 3.5+

---

## 📦 Hướng Dẫn Cài Đặt

### Bước 1: Cài đặt Visual Studio 2022

1. Download Visual Studio 2022 Community
2. Chọn workload: **Desktop development with C++**
3. Cài đặt

### Bước 2: Cài đặt Qt 6.10.1

1. Download Qt Online Installer
2. Chọn phiên bản: **Qt 6.10.1 → MSVC 2022 64-bit**
3. Thiết lập biến môi trường (xem phần Qt ở trên)

### Bước 3: Cài đặt vcpkg

```bat
git clone https://github.com/microsoft/vcpkg.git C:\Users\Admin\Downloads\vcpkg
cd C:\Users\Admin\Downloads\vcpkg
.\bootstrap-vcpkg.bat
```

### Bước 4: Cài đặt OpenCV và các thư viện C++

```bat
# Cài đặt qua vcpkg
vcpkg install opencv[core,highgui,imgproc,videoio]:x64-windows
vcpkg install tiff:x64-windows
vcpkg install nlohmann-json:x64-windows
vcpkg install curl:x64-windows

# Hoặc download OpenCV pre-built và thiết lập biến môi trường
```

### Bước 5: Cài đặt Python và dependencies

```bat
# Cài đặt Python 3.8+
# Sau đó cài đặt packages
pip install fastapi uvicorn[standard] Pillow numpy tifffile
```

### Bước 6: Thiết lập biến môi trường

Chạy script tự động:

```bat
cd F:\Backup\DELL\ABT\PathoCam
.\setup_env.bat
```

Hoặc thiết lập thủ công:

```bat
# Qt
set QT6_PATH=F:\Data\Qt\6.10.1\msvc2022_64
set Qt6_DIR=%QT6_PATH%\lib\cmake\Qt6
set PATH=%QT6_PATH%\bin;%PATH%

# OpenCV
set OPENCV_PATH=C:\Users\Admin\Downloads\opencv\build
set OpenCV_DIR=%OPENCV_PATH%\x64\vc16
set PATH=%OPENCV_PATH%\x64\vc16\bin;%PATH%

# vcpkg
set VCPKG_PATH=C:\Users\Admin\Downloads\vcpkg
set CMAKE_TOOLCHAIN_FILE=%VCPKG_PATH%\scripts\buildsystems\vcpkg.cmake
```

### Bước 7: Build dự án

```bat
# Build nhanh
.\build.bat

# Hoặc build release
.\build_release.bat
```

---

## ✅ Kiểm Tra Dependencies

### Kiểm tra Qt

```bat
qmake --version
```

Kết quả mong đợi: `QMake version 3.1` và `Using Qt version 6.10.1`

### Kiểm tra OpenCV

Tạo file test `test_opencv.cpp`:

```cpp
#include <opencv2/opencv.hpp>
#include <iostream>

int main() {
    std::cout << "OpenCV version: " << CV_VERSION << std::endl;
    return 0;
}
```

### Kiểm tra Python

```bat
python --version
pip list | findstr "fastapi uvicorn Pillow"
```

---

## 🐛 Xử Lý Lỗi Thường Gặp

### Lỗi: "Qt6 not found"

**Giải pháp**:

```bat
set Qt6_DIR=F:\Data\Qt\6.10.1\msvc2022_64\lib\cmake\Qt6
```

### Lỗi: "OpenCV not found"

**Giải pháp**:

```bat
set OpenCV_DIR=C:\Users\Admin\Downloads\opencv\build\x64\vc16
set CMAKE_PREFIX_PATH=%OpenCV_DIR%;%CMAKE_PREFIX_PATH%
```

### Lỗi: "Missing DLL files"

**Giải pháp**: Chạy script copy DLLs

```bat
.\copy_dlls.bat
```

### Lỗi: "CUDA not found" (nếu bật CUDA)

**Giải pháp**: Disable CUDA trong CMake

```bat
cmake -DOPENCV_ENABLE_CUDA=OFF ..
```

---

## 📝 Ghi Chú

- **Tất cả đường dẫn** trong tài liệu này có thể thay đổi tùy theo cài đặt của bạn
- **vcpkg** là cách khuyến nghị để cài đặt các thư viện C++
- **Vulkan và CUDA** hiện tại đã được disable, không cần cài đặt trừ khi bạn muốn enable lại
- Xem thêm chi tiết trong file `README.md` để biết cách build và chạy dự án

---

## 📞 Hỗ Trợ

Nếu gặp vấn đề khi cài đặt dependencies, vui lòng:

1. Kiểm tra lại các biến môi trường
2. Đảm bảo phiên bản các thư viện tương thích
3. Xem log lỗi chi tiết từ CMake
4. Tham khảo file `README.md` và `SYSTEM_ARCHITECTURE.md`

---

**Cập nhật lần cuối**: 2026-01-26
**Phiên bản dự án**: ABT Scanner v2.0.0
