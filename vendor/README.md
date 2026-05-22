# Vendor - Runtime DLLs Bundle

Thư mục này chứa tất cả các runtime DLLs cần thiết để chạy ABT Scanner. Người dùng mới không cần cài đặt Qt, OpenCV hay vcpkg.

## 📁 Cấu trúc thư mục

```
vendor/
├── qt6/
│   ├── bin/                  # Qt6 runtime DLLs
│   │   ├── Qt6Core.dll
│   │   ├── Qt6Gui.dll
│   │   ├── Qt6Widgets.dll
│   │   └── ...
│   └── plugins/              # Qt6 plugins
│       ├── platforms/        # Platform plugins (qwindows.dll)
│       ├── styles/           # Style plugins
│       ├── multimedia/       # Multimedia plugins
│       └── imageformats/     # Image format plugins
├── opencv/
│   └── bin/
│       └── opencv_world4120.dll
└── vcpkg/
    └── bin/                  # vcpkg runtime DLLs
        ├── tiff.dll
        ├── zlib1.dll
        ├── jpeg62.dll
        ├── liblzma.dll
        ├── libcurl.dll
        ├── libssl-3-x64.dll
        └── libcrypto-3-x64.dll
```

## 🚀 Sử dụng

### Cho người dùng mới (chỉ cần chạy ứng dụng)

1. Thư mục `vendor/` đã có sẵn tất cả DLLs cần thiết
2. Chạy `copy_dlls.bat` để copy DLLs vào thư mục build
3. Chạy ứng dụng: `build_release\wsi_gui\Release\wsi_gui.exe`

### Cho developer (cập nhật vendor folder)

Nếu bạn cần cập nhật các DLLs (ví dụ: nâng cấp Qt hoặc OpenCV):

1. Cài đặt Qt6, OpenCV, vcpkg trên máy của bạn
2. Chỉnh sửa đường dẫn trong `bundle_vendor.bat`:
   ```bat
   set QT_BIN=C:\Newfolder\congty\6.10.3\msvc2022_64\bin
   set OPENCV_BIN=C:\Newfolder\congty\opencv\build\x64\vc16\bin
   set VCPKG_BIN=C:\Newfolder\congty\vcpkg\installed\x64-windows\bin
   ```
3. Chạy `bundle_vendor.bat` để cập nhật vendor folder

## 📦 Các thư viện đã bundle

| Thư viện | Phiên bản | Mô tả |
|----------|-----------|-------|
| Qt6 | 6.10.2 | GUI framework |
| OpenCV | 4.12.0 | Computer vision, xử lý ảnh |
| libtiff | 4.7.1 | Đọc/ghi file TIFF |
| zlib | 1.3.1 | Compression |
| libjpeg | 6.2 | Đọc/ghi file JPEG |
| liblzma | - | XZ compression |
| libcurl | - | HTTP client |
| OpenSSL | 3.x | SSL/TLS |

## ⚠️ Lưu ý

- ToupCam SDK đã được bundle trong `libs/toupcam/`
- Thư mục này chỉ chứa runtime DLLs (để chạy ứng dụng)
- Để **build** dự án, bạn vẫn cần cài đặt Qt6, OpenCV, vcpkg (xem DEPENDENCIES.md)

## 📏 Kích thước

- Vendor folder: ~106 MB
- ToupCam SDK: ~29 MB
- **Tổng cộng**: ~135 MB
