# Hướng Dẫn Xây Dựng và Chạy Dự Án ABT Scanner

> 📚 **Xem chi tiết về thư viện và dependencies**: Tham khảo file [DEPENDENCIES.md](DEPENDENCIES.md) để biết danh sách đầy đủ các thư viện cần thiết và hướng dẫn cài đặt chi tiết.

## 1. Chuẩn bị môi trường

1. **Cài đặt Visual Studio 2022** (Community hoặc Professional) với **Desktop development with C++**.
2. **Cài đặt Qt 6.10.1** và đặt biến môi trường:
   ```bat
   set QT6_PATH=C:\Qt\6.10.1\msvc2022_64
   set Qt6_DIR=%QT6_PATH%\lib\cmake\Qt6
   ```
3. **Cài đặt OpenCV** (đã biên dịch cho MSVC). Giả sử bạn đã giải nén vào `C:\Users\Admin\Downloads\opencv\build` và thêm vào PATH:
   ```bat
   set OPENCV_PATH=C:\Users\Admin\Downloads\opencv\build
   set OpenCV_DIR=%OPENCV_PATH%\x64\vc16
   set PATH=%OPENCV_PATH%\x64\vc16\bin;%PATH%
   ```
4. **Cài đặt vcpkg** và thiết lập toolchain cho CMake:
   ```bat
   set VCPKG_PATH=C:\Users\Admin\Downloads\vcpkg
   set CMAKE_TOOLCHAIN_FILE=%VCPKG_PATH%\scripts\buildsystems\vcpkg.cmake
   ```
5. **(Tùy chọn) Cài đặt Vulkan SDK** nếu muốn dùng tính năng Vulkan. Sau khi cài đặt, thêm biến `VULKAN_SDK` và thư mục `Bin` vào PATH.
6. **(Tùy chọn) Cài đặt CUDA Toolkit** nếu muốn sử dụng OpenCV với CUDA. Nếu không có, hãy tắt CUDA trong CMake (`-DOPENCV_ENABLE_CUDA=OFF`).

## 2. Khởi động môi trường dự án

Mở **PowerShell** (hoặc Command Prompt) và di chuyển tới thư mục gốc của dự án:

```bat
cd F:\Backup\DELL\ABT\PathoCam
```

Chạy script thiết lập môi trường:

```bat
.\setup_env.bat
```

Script này sẽ thiết lập các biến môi trường trên và chuẩn bị CMake.

## 3. Xây dựng dự án

### 3.1. Build nhanh (sử dụng thư mục tạm `build_tmp`)

```bat
.\build.bat
```

- Script sẽ tạo thư mục `build_tmp`, chạy CMake và biên dịch các thành phần.
- Khi thành công, các file thực thi sẽ nằm trong `build_tmp\Release` (ví dụ `wsi_gui.exe`, `wsi_server.exe`).

### 3.2. Build bản phát hành (thư mục `build`)

Nếu muốn tạo thư mục `build` truyền thống:

```bat
.\build_release.bat
```

**Lưu ý:** Trước khi chạy, phải chắc chắn rằng:

- `OpenCV_DIR` trỏ tới thư mục chứa `OpenCVConfig.cmake`.
- Nếu CMake báo không tìm thấy OpenCV, thêm vào `CMAKE_PREFIX_PATH`:
  ```bat
  set CMAKE_PREFIX_PATH=%OpenCV_DIR%;%CMAKE_PREFIX_PATH%
  ```
- Đảm bảo Vulkan SDK và/hoặc CUDA đã được cấu hình (hoặc tắt chúng bằng các flag CMake như trên).

## 4. Chạy ứng dụng

### 4.1. GUI Desktop

```bat
cd build_tmp\Release   :: hoặc cd build\Release nếu dùng build_release.bat
wsi_gui.exe
```

Giao diện sẽ hiển thị, cho phép bạn quét, ghép ảnh và lưu OME‑TIFF.

### 4.2. Máy chủ IIIF (web viewer)

```bat
cd build_tmp\Release   :: hoặc cd build\Release nếu dùng build_release.bat
wsi_server.exe
```

Hoặc chỉ định thư mục ảnh:

```bat
wsi_server.exe -d D:\path\to\images
```

Server sẽ tự quét thư mục `wsi_core\test` nếu không chỉ định file. Mở trình duyệt và truy cập:

```
http://localhost:8080
```

Xem ảnh qua giao diện **OpenSeadragon** tích hợp sẵn.

## 5. Kiểm tra nhanh

Sau khi biên dịch thành công, chạy **test harness** để xác nhận pipeline:

```bat
cd build_tmp\Release
test_harness.exe
```

Nếu xuất hiện thông báo `Test harness completed successfully`, các thành phần đã hoạt động.

## 6. Xử lý lỗi thường gặp

- **OpenCV không tìm thấy**: Đảm bảo `OpenCV_DIR` và `CMAKE_PREFIX_PATH` đúng, hoặc chạy `vcpkg install opencv[core]:x64-windows` và để CMake tự phát hiện.
- **Vulkan SDK missing**: Cài đặt Vulkan SDK và thêm `VULKAN_SDK` vào PATH.
- **CUDA not found**: Thêm flag `-DOPENCV_ENABLE_CUDA=OFF` khi chạy CMake.
- **Visual Studio compiler not in PATH**: Mở **Developer Command Prompt for VS 2022** hoặc chạy `vcvarsall.bat` trước khi thực hiện `build.bat`.

---

**Tóm tắt**: Thiết lập môi trường, chạy `setup_env.bat`, biên dịch với `build.bat` (hoặc `build_release.bat`), sau đó chạy GUI (`wsi_gui.exe`) và server IIIF (`uvicorn`).
