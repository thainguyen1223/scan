#include "camera_acquisition.h"
#include <chrono>
#include <thread>
#include <atomic>
#include <mutex>
#include <iostream>

#ifdef HAVE_TOUPCAM
#include "toupcam_acquisition.h"
#endif

#ifdef _WIN32
#include <dshow.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "strmiids.lib")

// RAII wrapper for COM initialization to prevent resource leaks
class ComInitializer {
public:
    ComInitializer() : initialized_(false) {
        HRESULT hr = CoInitialize(nullptr);
        initialized_ = SUCCEEDED(hr);
    }
    ~ComInitializer() {
        if (initialized_) {
            CoUninitialize();
        }
    }
    bool isInitialized() const { return initialized_; }
private:
    bool initialized_;
};
#endif

namespace wsi {

// Implementation class (pimpl pattern)
class CameraAcquisition::Impl {
public:
    cv::VideoCapture cap_;
    CameraFormat currentFormat_;
    CameraProperties properties_;
    CameraBackend backend_ = CameraBackend::DirectShow;

    std::atomic<bool> capturing_{false};
    std::thread captureThread_;
    FrameCallback frameCallback_;
    std::mutex mutex_;

    // Statistics
    std::atomic<int> droppedFrames_{0};
    std::chrono::steady_clock::time_point lastFrameTime_;
    double actualFps_ = 0.0;
    int frameCount_ = 0;

    // Current frame for preview
    cv::Mat currentFrame_;
    std::mutex frameMutex_;

#ifdef HAVE_TOUPCAM
    std::unique_ptr<ToupCamAcquisition> toupCam_;
#endif

    ~Impl() {
        stopCapture();
        close();
    }

    void stopCapture() {
        capturing_ = false;
        if (captureThread_.joinable()) {
            captureThread_.join();
        }
    }

    void close() {
        stopCapture();
        if (cap_.isOpened()) {
            cap_.release();
        }
#ifdef HAVE_TOUPCAM
        if (toupCam_) {
            toupCam_->close();
            toupCam_.reset();
        }
#endif
        backend_ = CameraBackend::DirectShow;
    }

    void captureLoop() {
        cv::Mat frame;
        auto startTime = std::chrono::steady_clock::now();
        int localFrameCount = 0;

        while (capturing_) {
            if (cap_.read(frame)) {
                auto now = std::chrono::steady_clock::now();
                auto timestamp = std::chrono::duration_cast<std::chrono::microseconds>(
                    now - startTime).count();

                // Update FPS
                localFrameCount++;
                auto elapsed = std::chrono::duration<double>(now - startTime).count();
                if (elapsed > 0) {
                    actualFps_ = localFrameCount / elapsed;
                }

                if (frameCallback_) {
                    frameCallback_(frame, timestamp);
                }

                lastFrameTime_ = now;
            } else {
                droppedFrames_++;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    }
};

CameraAcquisition::CameraAcquisition() : impl_(std::make_unique<Impl>()) {}

CameraAcquisition::~CameraAcquisition() = default;

std::vector<CameraDevice> CameraAcquisition::enumerateDevices() {
    std::vector<CameraDevice> devices;
    int globalIndex = 0;

#ifdef HAVE_TOUPCAM
    // First, enumerate ToupCam devices (priority)
    auto toupDevices = ToupCamAcquisition::enumerateDevices();
    for (const auto& td : toupDevices) {
        CameraDevice device;
        device.index = globalIndex++;
        device.name = td.name + " [ToupCam]";
        device.path = td.id;
        device.driver = "ToupCam SDK";
        device.backend = CameraBackend::ToupCam;
        device.maxWidth = td.maxWidth;
        device.maxHeight = td.maxHeight;
        device.numResolutions = td.numResolutions;
        device.maxSpeedLevel = td.maxSpeedLevel;
        device.isUSB3 = td.isUSB3;
        device.isUSB3OverUSB2 = td.isUSB3OverUSB2;
        devices.push_back(device);

        std::cout << "Found ToupCam: " << device.name
                  << " (" << device.maxWidth << "x" << device.maxHeight << ")"
                  << " USB" << (td.isUSB3 ? "3.0" : "2.0")
                  << (td.isUSB3OverUSB2 ? " [USB2 PORT!]" : "")
                  << std::endl;
    }
#endif

#ifdef _WIN32
    // Use DirectShow to enumerate devices with RAII COM management
    ComInitializer comInit;
    if (!comInit.isInitialized()) {
        std::cerr << "Failed to initialize COM" << std::endl;
        return devices;
    }

    ICreateDevEnum* devEnum = nullptr;
    IEnumMoniker* enumMoniker = nullptr;

    HRESULT hr = CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_ICreateDevEnum, (void**)&devEnum);

    if (SUCCEEDED(hr)) {
        hr = devEnum->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &enumMoniker, 0);

        if (hr == S_OK && enumMoniker != nullptr) {
            IMoniker* moniker = nullptr;
            int dsIndex = 0;

            while (enumMoniker->Next(1, &moniker, nullptr) == S_OK) {
                IPropertyBag* propBag = nullptr;
                hr = moniker->BindToStorage(nullptr, nullptr, IID_IPropertyBag, (void**)&propBag);

                if (SUCCEEDED(hr)) {
                    CameraDevice device;
                    device.index = globalIndex++;
                    device.driver = "DirectShow";
                    device.backend = CameraBackend::DirectShow;

                    VARIANT varName;
                    VariantInit(&varName);

                    // Get friendly name with proper bounds checking
                    hr = propBag->Read(L"FriendlyName", &varName, nullptr);
                    if (SUCCEEDED(hr) && varName.bstrVal != nullptr) {
                        int len = WideCharToMultiByte(CP_UTF8, 0, varName.bstrVal, -1, nullptr, 0, nullptr, nullptr);
                        if (len > 1) {
                            std::string name(len - 1, 0);
                            WideCharToMultiByte(CP_UTF8, 0, varName.bstrVal, -1, &name[0], len, nullptr, nullptr);
                            device.name = name;
                        }
                        VariantClear(&varName);
                    }

                    // Get device path with proper bounds checking
                    VariantInit(&varName);
                    hr = propBag->Read(L"DevicePath", &varName, nullptr);
                    if (SUCCEEDED(hr) && varName.bstrVal != nullptr) {
                        int len = WideCharToMultiByte(CP_UTF8, 0, varName.bstrVal, -1, nullptr, 0, nullptr, nullptr);
                        if (len > 1) {
                            std::string path(len - 1, 0);
                            WideCharToMultiByte(CP_UTF8, 0, varName.bstrVal, -1, &path[0], len, nullptr, nullptr);
                            device.path = path;
                        }
                        VariantClear(&varName);
                    }

                    // Store DirectShow index for opening
                    device.maxWidth = dsIndex;  // Reuse field to store DS index

                    devices.push_back(device);
                    propBag->Release();
                    dsIndex++;
                }
                moniker->Release();
            }
            enumMoniker->Release();
        }
        devEnum->Release();
    }
    // COM cleanup is automatic via RAII
#else
    // Fallback: probe indices with OpenCV
    for (int i = 0; i < 10; ++i) {
        cv::VideoCapture cap(i);
        if (cap.isOpened()) {
            CameraDevice device;
            device.index = globalIndex++;
            device.name = "Camera " + std::to_string(i);
            device.driver = "OpenCV";
            device.backend = CameraBackend::DirectShow;
            device.maxWidth = i;  // Store OpenCV index
            devices.push_back(device);
            cap.release();
        }
    }
#endif

    return devices;
}

std::vector<CameraFormat> CameraAcquisition::getAvailableFormats(int deviceIndex) {
    std::vector<CameraFormat> formats;

    // Find device info to determine backend
    auto devices = enumerateDevices();
    CameraDevice targetDevice;
    bool found = false;

    for (const auto& dev : devices) {
        if (dev.index == deviceIndex) {
            targetDevice = dev;
            found = true;
            break;
        }
    }

    if (!found) return formats;

#ifdef HAVE_TOUPCAM
    // Get ToupCam resolutions
    if (targetDevice.backend == CameraBackend::ToupCam) {
        // Find the ToupCam index
        int toupIndex = 0;
        for (const auto& dev : devices) {
            if (dev.index == deviceIndex) break;
            if (dev.backend == CameraBackend::ToupCam) toupIndex++;
        }

        auto resolutions = ToupCamAcquisition::getResolutions(toupIndex);
        for (size_t i = 0; i < resolutions.size(); ++i) {
            CameraFormat format;
            format.width = resolutions[i].width;
            format.height = resolutions[i].height;
            format.fps = 30.0;  // ToupCam SDK doesn't expose FPS per resolution
            format.fourcc = "RGB3";
            formats.push_back(format);
        }
        return formats;
    }
#endif

    // DirectShow/OpenCV - Common resolutions to test
    const std::vector<std::pair<int, int>> resolutions = {
        {640, 480}, {800, 600}, {1024, 768}, {1280, 720},
        {1280, 960}, {1920, 1080}, {2048, 1536}, {2592, 1944},
        {3264, 2448}, {4096, 3072}
    };

    const std::vector<double> frameRates = {15.0, 24.0, 30.0, 60.0};
    const std::vector<std::string> codecs = {"MJPG", "YUY2"};

    int dsIndex = targetDevice.maxWidth;  // We stored DS index here

    cv::VideoCapture cap;
#ifdef _WIN32
    cap.open(dsIndex, cv::CAP_DSHOW);
#else
    cap.open(dsIndex);
#endif

    if (!cap.isOpened()) return formats;

    for (const auto& codec : codecs) {
        int fourcc = cv::VideoWriter::fourcc(codec[0], codec[1], codec[2], codec[3]);
        cap.set(cv::CAP_PROP_FOURCC, fourcc);

        for (const auto& res : resolutions) {
            cap.set(cv::CAP_PROP_FRAME_WIDTH, res.first);
            cap.set(cv::CAP_PROP_FRAME_HEIGHT, res.second);

            int actualWidth = static_cast<int>(cap.get(cv::CAP_PROP_FRAME_WIDTH));
            int actualHeight = static_cast<int>(cap.get(cv::CAP_PROP_FRAME_HEIGHT));

            if (actualWidth == res.first && actualHeight == res.second) {
                for (double fps : frameRates) {
                    cap.set(cv::CAP_PROP_FPS, fps);
                    double actualFps = cap.get(cv::CAP_PROP_FPS);

                    if (std::abs(actualFps - fps) < 1.0) {
                        CameraFormat format;
                        format.width = actualWidth;
                        format.height = actualHeight;
                        format.fps = actualFps;
                        format.fourcc = codec;

                        // Avoid duplicates
                        bool exists = false;
                        for (const auto& f : formats) {
                            if (f.width == format.width && f.height == format.height &&
                                f.fourcc == format.fourcc && std::abs(f.fps - format.fps) < 1.0) {
                                exists = true;
                                break;
                            }
                        }
                        if (!exists) {
                            formats.push_back(format);
                        }
                    }
                }
            }
        }
    }

    cap.release();
    return formats;
}

bool CameraAcquisition::open(int deviceIndex) {
    impl_->close();

    // Find device info to determine backend
    auto devices = enumerateDevices();
    CameraDevice targetDevice;
    bool found = false;

    for (const auto& dev : devices) {
        if (dev.index == deviceIndex) {
            targetDevice = dev;
            found = true;
            break;
        }
    }

    if (!found) {
        std::cerr << "Device index " << deviceIndex << " not found" << std::endl;
        return false;
    }

#ifdef HAVE_TOUPCAM
    // Use ToupCam SDK for ToupCam devices
    if (targetDevice.backend == CameraBackend::ToupCam) {
        impl_->toupCam_ = std::make_unique<ToupCamAcquisition>();

        // Find the ToupCam index (ToupCam devices come first in our list)
        int toupIndex = 0;
        for (const auto& dev : devices) {
            if (dev.index == deviceIndex) break;
            if (dev.backend == CameraBackend::ToupCam) toupIndex++;
        }

        bool success = impl_->toupCam_->open(toupIndex);

        if (success) {
            impl_->backend_ = CameraBackend::ToupCam;

            // Get current format from ToupCam
            auto res = impl_->toupCam_->getCurrentResolution();
            impl_->currentFormat_.width = res.width;
            impl_->currentFormat_.height = res.height;
            impl_->currentFormat_.fps = 30.0;  // ToupCam doesn't report FPS directly
            impl_->currentFormat_.fourcc = "RGB3";

            std::cout << "ToupCam opened: " << impl_->currentFormat_.width << "x"
                      << impl_->currentFormat_.height << std::endl;
        }

        return success;
    }
#endif

    // Use DirectShow/OpenCV for standard cameras
    int dsIndex = targetDevice.maxWidth;  // We stored DS index here

#ifdef _WIN32
    bool success = impl_->cap_.open(dsIndex, cv::CAP_DSHOW);
#else
    bool success = impl_->cap_.open(dsIndex);
#endif

    if (success) {
        impl_->backend_ = CameraBackend::DirectShow;

        // Get current format
        impl_->currentFormat_.width = static_cast<int>(impl_->cap_.get(cv::CAP_PROP_FRAME_WIDTH));
        impl_->currentFormat_.height = static_cast<int>(impl_->cap_.get(cv::CAP_PROP_FRAME_HEIGHT));
        impl_->currentFormat_.fps = impl_->cap_.get(cv::CAP_PROP_FPS);

        // Get properties
        impl_->properties_.exposure = impl_->cap_.get(cv::CAP_PROP_EXPOSURE);
        impl_->properties_.autoExposure = impl_->cap_.get(cv::CAP_PROP_AUTO_EXPOSURE) > 0;
        impl_->properties_.brightness = impl_->cap_.get(cv::CAP_PROP_BRIGHTNESS);
        impl_->properties_.contrast = impl_->cap_.get(cv::CAP_PROP_CONTRAST);
        impl_->properties_.saturation = impl_->cap_.get(cv::CAP_PROP_SATURATION);
        impl_->properties_.gain = impl_->cap_.get(cv::CAP_PROP_GAIN);

        std::cout << "Camera opened: " << impl_->currentFormat_.width << "x"
                  << impl_->currentFormat_.height << " @ "
                  << impl_->currentFormat_.fps << " fps" << std::endl;
    }

    return success;
}

bool CameraAcquisition::open(int deviceIndex, const CameraFormat& format) {
    if (!open(deviceIndex)) return false;
    return setFormat(format);
}

bool CameraAcquisition::open(const std::string& devicePath) {
    // For now, try to find device by path and open by index
    auto devices = enumerateDevices();
    for (const auto& dev : devices) {
        if (dev.path == devicePath) {
            return open(dev.index);
        }
    }
    return false;
}

bool CameraAcquisition::isOpen() const {
#ifdef HAVE_TOUPCAM
    if (impl_->backend_ == CameraBackend::ToupCam && impl_->toupCam_) {
        return impl_->toupCam_->isOpen();
    }
#endif
    return impl_->cap_.isOpened();
}

bool CameraAcquisition::grabFrame(cv::Mat& frame) {
#ifdef HAVE_TOUPCAM
    if (impl_->backend_ == CameraBackend::ToupCam && impl_->toupCam_) {
        // Use very short timeout (1ms) - grabFrame returns immediately if frame available
        // This prevents blocking the UI thread during preview
        bool success = impl_->toupCam_->grabFrame(frame, 1);

        if (success && !frame.empty()) {
            // Store current frame for preview access
            {
                std::lock_guard<std::mutex> lock(impl_->frameMutex_);
                impl_->currentFrame_ = frame.clone();
            }

            // Update timing statistics
            auto now = std::chrono::steady_clock::now();
            if (impl_->frameCount_ > 0) {
                auto elapsed = std::chrono::duration<double>(now - impl_->lastFrameTime_).count();
                // Only update FPS if elapsed time is reasonable (5ms to 1s)
                // This prevents crazy FPS values from timing glitches
                if (elapsed > 0.005 && elapsed < 1.0) {
                    double instantFps = 1.0 / elapsed;
                    // Clamp instantFps to reasonable range (1-200 FPS)
                    if (instantFps > 200.0) instantFps = 200.0;
                    if (instantFps < 1.0) instantFps = 1.0;
                    impl_->actualFps_ = 0.9 * impl_->actualFps_ + 0.1 * instantFps;
                }
            }
            impl_->lastFrameTime_ = now;
            impl_->frameCount_++;
        }

        return success;
    }
#endif

    if (!impl_->cap_.isOpened()) return false;

    bool success = impl_->cap_.read(frame);

    if (success) {
        // Store current frame for preview access
        {
            std::lock_guard<std::mutex> lock(impl_->frameMutex_);
            impl_->currentFrame_ = frame.clone();
        }

        // Update timing statistics
        auto now = std::chrono::steady_clock::now();
        if (impl_->frameCount_ > 0) {
            auto elapsed = std::chrono::duration<double>(now - impl_->lastFrameTime_).count();
            // Only update FPS if elapsed time is reasonable (5ms to 1s)
            // This prevents crazy FPS values from timing glitches
            if (elapsed > 0.005 && elapsed < 1.0) {
                double instantFps = 1.0 / elapsed;
                // Clamp instantFps to reasonable range (1-200 FPS)
                if (instantFps > 200.0) instantFps = 200.0;
                if (instantFps < 1.0) instantFps = 1.0;
                impl_->actualFps_ = 0.9 * impl_->actualFps_ + 0.1 * instantFps;
            }
        }
        impl_->lastFrameTime_ = now;
        impl_->frameCount_++;
    } else {
        impl_->droppedFrames_++;
    }

    return success;
}

bool CameraAcquisition::grabFrame(cv::Mat& frame, int64_t& timestamp) {
    bool success = grabFrame(frame);
    if (success) {
        timestamp = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    return success;
}

bool CameraAcquisition::startCapture(FrameCallback callback) {
    if (!impl_->cap_.isOpened()) return false;
    if (impl_->capturing_) return false;

    // Ensure any previous thread is properly cleaned up
    if (impl_->captureThread_.joinable()) {
        impl_->captureThread_.join();
    }

    impl_->frameCallback_ = callback;
    impl_->capturing_ = true;
    impl_->captureThread_ = std::thread(&Impl::captureLoop, impl_.get());

    return true;
}

void CameraAcquisition::stopCapture() {
    impl_->stopCapture();
}

bool CameraAcquisition::isCapturing() const {
    return impl_->capturing_;
}

CameraProperties CameraAcquisition::getProperties() const {
    return impl_->properties_;
}

bool CameraAcquisition::setProperties(const CameraProperties& props) {
    if (!impl_->cap_.isOpened()) return false;

    bool success = true;

    success &= setExposure(props.exposure, props.autoExposure);
    success &= setWhiteBalance(props.whiteBalance, props.autoWhiteBalance);
    success &= setGain(props.gain, props.autoGain);
    success &= setFocus(props.focus, props.autoFocus);

    impl_->cap_.set(cv::CAP_PROP_BRIGHTNESS, props.brightness);
    impl_->cap_.set(cv::CAP_PROP_CONTRAST, props.contrast);
    impl_->cap_.set(cv::CAP_PROP_SATURATION, props.saturation);

    impl_->properties_ = props;
    return success;
}

bool CameraAcquisition::setExposure(double value, bool autoMode) {
    if (!impl_->cap_.isOpened()) return false;

    if (autoMode) {
        impl_->cap_.set(cv::CAP_PROP_AUTO_EXPOSURE, 1);  // Enable auto exposure
    } else {
        impl_->cap_.set(cv::CAP_PROP_AUTO_EXPOSURE, 0);  // Disable auto exposure
        impl_->cap_.set(cv::CAP_PROP_EXPOSURE, value);
    }

    impl_->properties_.autoExposure = autoMode;
    impl_->properties_.exposure = value;
    return true;
}

bool CameraAcquisition::setWhiteBalance(double kelvin, bool autoMode) {
    if (!impl_->cap_.isOpened()) return false;

    if (autoMode) {
        impl_->cap_.set(cv::CAP_PROP_AUTO_WB, 1);
    } else {
        impl_->cap_.set(cv::CAP_PROP_AUTO_WB, 0);
        impl_->cap_.set(cv::CAP_PROP_WB_TEMPERATURE, kelvin);
    }

    impl_->properties_.autoWhiteBalance = autoMode;
    impl_->properties_.whiteBalance = kelvin;
    return true;
}

bool CameraAcquisition::triggerAutoWhiteBalance() {
#ifdef HAVE_TOUPCAM
    if (impl_->backend_ == CameraBackend::ToupCam && impl_->toupCam_) {
        return impl_->toupCam_->setAutoWhiteBalance();
    }
#endif
    // DirectShow fallback: momentarily enable auto WB then leave it on
    if (impl_->cap_.isOpened()) {
        impl_->cap_.set(cv::CAP_PROP_AUTO_WB, 1);
        impl_->properties_.autoWhiteBalance = true;
        return true;
    }
    return false;
}

bool CameraAcquisition::setGain(double value, bool autoMode) {
    if (!impl_->cap_.isOpened()) return false;

    // Note: Not all cameras support auto gain control via OpenCV
    impl_->cap_.set(cv::CAP_PROP_GAIN, value);

    impl_->properties_.autoGain = autoMode;
    impl_->properties_.gain = value;
    return true;
}

bool CameraAcquisition::setFocus(double value, bool autoMode) {
    if (!impl_->cap_.isOpened()) return false;

    if (autoMode) {
        impl_->cap_.set(cv::CAP_PROP_AUTOFOCUS, 1);
    } else {
        impl_->cap_.set(cv::CAP_PROP_AUTOFOCUS, 0);
        impl_->cap_.set(cv::CAP_PROP_FOCUS, value);
    }

    impl_->properties_.autoFocus = autoMode;
    impl_->properties_.focus = value;
    return true;
}

CameraFormat CameraAcquisition::getCurrentFormat() const {
    return impl_->currentFormat_;
}

bool CameraAcquisition::setFormat(const CameraFormat& format) {
    if (!impl_->cap_.isOpened()) return false;

    // Set fourcc if specified
    if (!format.fourcc.empty() && format.fourcc.length() >= 4) {
        int fourcc = cv::VideoWriter::fourcc(
            format.fourcc[0], format.fourcc[1],
            format.fourcc[2], format.fourcc[3]);
        impl_->cap_.set(cv::CAP_PROP_FOURCC, fourcc);
    }

    // Set resolution
    impl_->cap_.set(cv::CAP_PROP_FRAME_WIDTH, format.width);
    impl_->cap_.set(cv::CAP_PROP_FRAME_HEIGHT, format.height);

    // Set frame rate
    if (format.fps > 0) {
        impl_->cap_.set(cv::CAP_PROP_FPS, format.fps);
    }

    // Verify settings were applied
    int actualWidth = static_cast<int>(impl_->cap_.get(cv::CAP_PROP_FRAME_WIDTH));
    int actualHeight = static_cast<int>(impl_->cap_.get(cv::CAP_PROP_FRAME_HEIGHT));
    double actualFps = impl_->cap_.get(cv::CAP_PROP_FPS);

    impl_->currentFormat_.width = actualWidth;
    impl_->currentFormat_.height = actualHeight;
    impl_->currentFormat_.fps = actualFps;
    impl_->currentFormat_.fourcc = format.fourcc;

    bool success = (actualWidth == format.width && actualHeight == format.height);

    if (success) {
        std::cout << "Camera format set: " << actualWidth << "x" << actualHeight
                  << " @ " << actualFps << " fps" << std::endl;
    } else {
        std::cerr << "Failed to set camera format. Got: " << actualWidth << "x"
                  << actualHeight << " instead of " << format.width << "x"
                  << format.height << std::endl;
    }

    return success;
}

bool CameraAcquisition::setResolutionIndex(int resolutionIndex) {
#ifdef HAVE_TOUPCAM
    if (impl_->backend_ == CameraBackend::ToupCam && impl_->toupCam_) {
        bool success = impl_->toupCam_->setResolution(static_cast<unsigned int>(resolutionIndex));
        if (success) {
            auto res = impl_->toupCam_->getCurrentResolution();
            impl_->currentFormat_.width = res.width;
            impl_->currentFormat_.height = res.height;
            std::cout << "ToupCam resolution changed to: " << res.width << "x" << res.height << std::endl;
        }
        return success;
    }
#endif
    // For DirectShow cameras, this is handled by setFormat
    return false;
}

double CameraAcquisition::getActualFps() const {
#ifdef HAVE_TOUPCAM
    if (impl_->backend_ == CameraBackend::ToupCam && impl_->toupCam_) {
        return impl_->toupCam_->getActualFps();
    }
#endif
    return impl_->actualFps_;
}

int CameraAcquisition::getDroppedFrames() const {
    return impl_->droppedFrames_;
}

void CameraAcquisition::close() {
    impl_->close();
}

cv::Mat CameraAcquisition::getCurrentFrame() {
    std::lock_guard<std::mutex> lock(impl_->frameMutex_);
    return impl_->currentFrame_.clone();
}

void CameraAcquisition::flushFrames() {
#ifdef HAVE_TOUPCAM
    if (impl_->backend_ == CameraBackend::ToupCam && impl_->toupCam_) {
        impl_->toupCam_->flushFrames();
    }
#endif
    // For DirectShow, just clear the current frame
    {
        std::lock_guard<std::mutex> lock(impl_->frameMutex_);
        impl_->currentFrame_ = cv::Mat();
    }
}

uint64_t CameraAcquisition::getFrameCount() const {
#ifdef HAVE_TOUPCAM
    if (impl_->backend_ == CameraBackend::ToupCam && impl_->toupCam_) {
        return impl_->toupCam_->getFrameCount();
    }
#endif
    return 0;  // DirectShow: grabFrame blocks internally, no dedup needed
}

} // namespace wsi
