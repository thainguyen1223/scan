#ifdef HAVE_TOUPCAM

#include "toupcam_acquisition.h"
#include <toupcam.h>
#include <chrono>
#include <thread>
#include <iostream>
#include <codecvt>
#include <locale>
#include <condition_variable>

namespace wsi {

// Helper function to convert wchar_t to std::string (Windows)
#ifdef _WIN32
static std::string wcharToString(const wchar_t* wstr) {
    if (!wstr) return "";
    int len = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 0) return "";
    std::string str(len - 1, 0);
    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, &str[0], len, nullptr, nullptr);
    return str;
}

static std::wstring stringToWchar(const std::string& str) {
    if (str.empty()) return L"";
    int len = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, nullptr, 0);
    if (len <= 0) return L"";
    std::wstring wstr(len - 1, 0);
    MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, &wstr[0], len);
    return wstr;
}
#endif

// Implementation class
class ToupCamAcquisition::Impl {
public:
    HToupcam handle_ = nullptr;
    ToupCamFrameCallback frameCallback_;
    std::atomic<bool> capturing_{false};
    std::atomic<bool> frameReady_{false};
    std::mutex frameMutex_;
    std::condition_variable frameCV_;  // For efficient waiting
    cv::Mat currentFrame_;

    // Statistics
    std::chrono::steady_clock::time_point lastFrameTime_;
    double actualFps_ = 0.0;
    int frameCount_ = 0;

    // Current resolution
    unsigned int currentWidth_ = 0;
    unsigned int currentHeight_ = 0;

    // Double buffering for smoother capture
    std::vector<unsigned char> buffer_;
    std::vector<unsigned char> backBuffer_;

    ~Impl() {
        close();
    }

    void close() {
        if (handle_) {
            Toupcam_Stop(handle_);
            Toupcam_Close(handle_);
            handle_ = nullptr;
        }
        capturing_ = false;
        frameReady_ = false;
    }

    // Event callback - called by ToupCam SDK
    static void __stdcall eventCallback(unsigned nEvent, void* ctx) {
        Impl* self = static_cast<Impl*>(ctx);
        if (!self || !self->handle_) return;

        switch (nEvent) {
            case TOUPCAM_EVENT_IMAGE:
                self->onImageReady();
                break;
            case TOUPCAM_EVENT_ERROR:
                std::cerr << "ToupCam: Error event received" << std::endl;
                break;
            case TOUPCAM_EVENT_DISCONNECTED:
                std::cerr << "ToupCam: Camera disconnected" << std::endl;
                self->capturing_ = false;
                break;
            case TOUPCAM_EVENT_NOFRAMETIMEOUT:
                std::cerr << "ToupCam: No frame timeout" << std::endl;
                break;
            default:
                break;
        }
    }

    void onImageReady() {
        if (!handle_) return;

        // Get current resolution
        int width = 0, height = 0;
        if (FAILED(Toupcam_get_Size(handle_, &width, &height))) {
            return;
        }

        // Ensure buffer is large enough for RGB24
        size_t bufferSize = static_cast<size_t>(width) * height * 3;
        if (buffer_.size() < bufferSize) {
            buffer_.resize(bufferSize);
        }

        // Pull the image directly into buffer
        ToupcamFrameInfoV3 info = {0};
        HRESULT hr = Toupcam_PullImageV3(handle_, buffer_.data(), 0, 24, 0, &info);

        if (SUCCEEDED(hr)) {
            // Update FPS statistics (outside lock for minimal blocking)
            auto now = std::chrono::steady_clock::now();
            if (frameCount_ > 0) {
                auto elapsed = std::chrono::duration<double>(now - lastFrameTime_).count();
                if (elapsed > 0) {
                    double instantFps = 1.0 / elapsed;
                    actualFps_ = 0.9 * actualFps_ + 0.1 * instantFps;
                }
            }
            lastFrameTime_ = now;
            frameCount_++;

            // Store frame for synchronous access - minimize lock time
            {
                std::lock_guard<std::mutex> lock(frameMutex_);
                // Create Mat header pointing to buffer data (no copy)
                cv::Mat frame(height, width, CV_8UC3, buffer_.data());
                // Only clone when storing for later access
                currentFrame_ = frame.clone();
                currentWidth_ = width;
                currentHeight_ = height;
                frameReady_ = true;
            }
            // Notify waiting threads
            frameCV_.notify_one();

            // Call callback if set (outside lock)
            if (frameCallback_) {
                cv::Mat frame(height, width, CV_8UC3, buffer_.data());
                int64_t timestamp = static_cast<int64_t>(info.timestamp);
                frameCallback_(frame, timestamp);
            }
        }
    }
};

ToupCamAcquisition::ToupCamAcquisition() : impl_(std::make_unique<Impl>()) {}

ToupCamAcquisition::~ToupCamAcquisition() = default;

std::vector<ToupCamDevice> ToupCamAcquisition::enumerateDevices() {
    std::vector<ToupCamDevice> devices;

    ToupcamDeviceV2 arr[TOUPCAM_MAX];
    unsigned count = Toupcam_EnumV2(arr);

    for (unsigned i = 0; i < count; ++i) {
        ToupCamDevice device;
        device.index = static_cast<int>(i);

#ifdef _WIN32
        device.name = wcharToString(arr[i].displayname);
        device.id = wcharToString(arr[i].id);
#else
        device.name = arr[i].displayname;
        device.id = arr[i].id;
#endif

        if (arr[i].model) {
            device.maxWidth = arr[i].model->res[0].width;
            device.maxHeight = arr[i].model->res[0].height;
            device.numResolutions = arr[i].model->preview;
            device.numStillResolutions = arr[i].model->still;
            device.maxSpeedLevel = arr[i].model->maxspeed;
            device.flags = arr[i].model->flag;
            device.isUSB3 = (arr[i].model->flag & TOUPCAM_FLAG_USB30) != 0;
            device.isUSB3OverUSB2 = (arr[i].model->flag & TOUPCAM_FLAG_USB30_OVER_USB20) != 0;

            // Brief info only (detailed info available on request)
            std::cout << "ToupCam: " << device.name
                      << " (" << device.maxWidth << "x" << device.maxHeight << ")"
                      << " USB" << (device.isUSB3 ? "3.0" : "2.0")
                      << (device.isUSB3OverUSB2 ? " [USB2 PORT!]" : "")
                      << " Speed:" << device.maxSpeedLevel
                      << " Res:" << device.numResolutions << std::endl;
        } else {
            device.maxWidth = 0;
            device.maxHeight = 0;
            device.numResolutions = 0;
            device.numStillResolutions = 0;
            device.maxSpeedLevel = 0;
            device.flags = 0;
            device.isUSB3 = false;
            device.isUSB3OverUSB2 = false;
        }

        devices.push_back(device);
    }

    return devices;
}

std::vector<ToupCamResolution> ToupCamAcquisition::getResolutions(int deviceIndex) {
    std::vector<ToupCamResolution> resolutions;

    ToupcamDeviceV2 arr[TOUPCAM_MAX];
    unsigned count = Toupcam_EnumV2(arr);

    if (deviceIndex >= 0 && deviceIndex < static_cast<int>(count)) {
        if (arr[deviceIndex].model) {
            for (unsigned i = 0; i < arr[deviceIndex].model->preview; ++i) {
                ToupCamResolution res;
                res.width = arr[deviceIndex].model->res[i].width;
                res.height = arr[deviceIndex].model->res[i].height;
                resolutions.push_back(res);
            }
        }
    }

    return resolutions;
}

bool ToupCamAcquisition::open(int deviceIndex) {
    impl_->close();

    impl_->handle_ = Toupcam_OpenByIndex(deviceIndex);

    if (!impl_->handle_) {
        std::cerr << "ToupCam: Failed to open camera at index " << deviceIndex << std::endl;
        return false;
    }

    // Get initial resolution
    int width = 0, height = 0;
    Toupcam_get_Size(impl_->handle_, &width, &height);
    impl_->currentWidth_ = width;
    impl_->currentHeight_ = height;

    // Get and set maximum speed for best FPS
    int maxSpeed = Toupcam_get_MaxSpeed(impl_->handle_);
    if (maxSpeed > 0) {
        Toupcam_put_Speed(impl_->handle_, static_cast<unsigned short>(maxSpeed));
        std::cout << "ToupCam: Set speed level to maximum (" << maxSpeed << ")" << std::endl;
    }

    // === Performance optimizations for all ToupTek cameras ===

    // Enable multi-threaded image processing (0x16)
    Toupcam_put_Option(impl_->handle_, 0x16, 1);  // TOUPCAM_OPTION_MULTITHREAD
    std::cout << "ToupCam: Multi-threaded processing enabled" << std::endl;

    // Adaptive demosaic strategy based on resolution:
    //   <= 5MP (2592x1944): use BILINEAR (fastest) for higher FPS
    //   > 5MP: use VNG (good quality + speed balance)
    // 0=BILINEAR (fastest), 1=VNG, 2=PPG, 3=AHD (sharp), 4=EA (best, slowest)
    int totalPixels = width * height;
    if (totalPixels <= 5100000) {  // ~5MP or less
        Toupcam_put_Option(impl_->handle_, 0x12, 0);  // BILINEAR for speed
        std::cout << "ToupCam: Using BILINEAR demosaic (speed priority for " << width << "x" << height << ")" << std::endl;
    } else {
        Toupcam_put_Option(impl_->handle_, 0x12, 1);  // VNG for quality
        std::cout << "ToupCam: Using VNG demosaic (quality+speed for " << width << "x" << height << ")" << std::endl;
    }

    // Use 8-bit mode for faster transfer (less data)
    Toupcam_put_Option(impl_->handle_, 0x06, 0);  // TOUPCAM_OPTION_BITDEPTH = 8-bit
    std::cout << "ToupCam: Using 8-bit mode for faster transfer" << std::endl;

    // Reduce backend buffer queue for lower latency (default is 3)
    // TOUPCAM_OPTION_BACKEND_DEQUE_LENGTH = 0x41
    Toupcam_put_Option(impl_->handle_, 0x41, 2);  // Minimum buffer for low latency
    std::cout << "ToupCam: Backend buffer reduced for low latency" << std::endl;

    // === Disable sharpness / noise-reduction in SDK (we do our own) ===
    // TOUPCAM_OPTION_SHARPENING = 0x18 (0 = off)
    Toupcam_put_Option(impl_->handle_, 0x18, 0);
    // TOUPCAM_OPTION_DENOISE = 0x15 (0 = off)
    Toupcam_put_Option(impl_->handle_, 0x15, 0);
    std::cout << "ToupCam: SDK sharpening/denoise disabled (pipeline handles it)" << std::endl;

    // === Auto-exposure limits ===
    // Allow exposure up to 50ms (20 FPS floor) for cameras with less light.
    // This is more forgiving than 30ms for setups with dimmer illumination.
    // Max gain 200 to limit noise (lower than before for cleaner images).
    unsigned maxExpoTime = 50000;   // 50ms in microseconds → 20 FPS floor
    unsigned short maxGain = 200;   // Lower gain = less noise = sharper image
    Toupcam_put_MaxAutoExpoTimeAGain(impl_->handle_, maxExpoTime, maxGain);
    std::cout << "ToupCam: Auto-exposure limit " << maxExpoTime/1000 << "ms, max gain " << maxGain << std::endl;

    // Also ensure auto-exposure is enabled (it usually is by default)
    Toupcam_put_AutoExpoEnable(impl_->handle_, 1);

    // Get current speed
    unsigned short currentSpeed = 0;
    Toupcam_get_Speed(impl_->handle_, &currentSpeed);

    // Log current exposure settings
    unsigned currentExpo = 0;
    Toupcam_get_ExpoTime(impl_->handle_, &currentExpo);
    std::cout << "ToupCam: Current exposure time: " << currentExpo/1000.0 << "ms" << std::endl;

    std::cout << "ToupCam: Opened camera at " << width << "x" << height << std::endl;
    std::cout << "ToupCam: Speed level: " << currentSpeed << "/" << maxSpeed << std::endl;

    // Start pull mode with callback
    HRESULT hr = Toupcam_StartPullModeWithCallback(impl_->handle_,
                                                    &Impl::eventCallback,
                                                    impl_.get());

    if (FAILED(hr)) {
        std::cerr << "ToupCam: Failed to start pull mode, hr=" << hr << std::endl;
        impl_->close();
        return false;
    }

    impl_->capturing_ = true;
    return true;
}

bool ToupCamAcquisition::open(const std::string& deviceId) {
    impl_->close();

#ifdef _WIN32
    std::wstring wid = stringToWchar(deviceId);
    impl_->handle_ = Toupcam_Open(wid.c_str());
#else
    impl_->handle_ = Toupcam_Open(deviceId.c_str());
#endif

    if (!impl_->handle_) {
        std::cerr << "ToupCam: Failed to open camera with ID " << deviceId << std::endl;
        return false;
    }

    // Get initial resolution
    int width = 0, height = 0;
    Toupcam_get_Size(impl_->handle_, &width, &height);
    impl_->currentWidth_ = width;
    impl_->currentHeight_ = height;

    // Start pull mode with callback
    HRESULT hr = Toupcam_StartPullModeWithCallback(impl_->handle_,
                                                    &Impl::eventCallback,
                                                    impl_.get());

    if (FAILED(hr)) {
        std::cerr << "ToupCam: Failed to start pull mode" << std::endl;
        impl_->close();
        return false;
    }

    impl_->capturing_ = true;
    return true;
}

bool ToupCamAcquisition::isOpen() const {
    return impl_->handle_ != nullptr;
}

void ToupCamAcquisition::close() {
    impl_->close();
}

bool ToupCamAcquisition::setResolution(unsigned int resolutionIndex) {
    if (!impl_->handle_) return false;

    HRESULT hr = Toupcam_Stop(impl_->handle_);
    if (FAILED(hr)) return false;

    hr = Toupcam_put_eSize(impl_->handle_, resolutionIndex);
    if (FAILED(hr)) {
        // Restart with current resolution
        Toupcam_StartPullModeWithCallback(impl_->handle_, &Impl::eventCallback, impl_.get());
        return false;
    }

    // Update resolution info
    int width = 0, height = 0;
    Toupcam_get_Size(impl_->handle_, &width, &height);
    impl_->currentWidth_ = width;
    impl_->currentHeight_ = height;

    std::cout << "ToupCam: Resolution changed to " << width << "x" << height << std::endl;

    // Restart
    hr = Toupcam_StartPullModeWithCallback(impl_->handle_, &Impl::eventCallback, impl_.get());
    return SUCCEEDED(hr);
}

ToupCamResolution ToupCamAcquisition::getCurrentResolution() const {
    ToupCamResolution res;
    res.width = impl_->currentWidth_;
    res.height = impl_->currentHeight_;
    return res;
}

int ToupCamAcquisition::getResolutionCount() const {
    if (!impl_->handle_) return 0;
    return Toupcam_get_ResolutionNumber(impl_->handle_);
}

bool ToupCamAcquisition::grabFrame(cv::Mat& frame, int timeoutMs) {
    if (!impl_->handle_) return false;

    // NON-BLOCKING: Always return latest frame if available
    // This enables smooth preview at high polling rates without blocking UI
    {
        std::lock_guard<std::mutex> lock(impl_->frameMutex_);
        if (!impl_->currentFrame_.empty()) {
            frame = impl_->currentFrame_.clone();
            // Don't reset frameReady_ - allow multiple reads of same frame
            // The SDK will keep updating currentFrame_ asynchronously
            return true;
        }
    }

    // Only wait if no frame available yet (first frame after connect)
    if (timeoutMs > 0) {
        std::unique_lock<std::mutex> lock(impl_->frameMutex_);
        bool gotFrame = impl_->frameCV_.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this]() {
            return !impl_->currentFrame_.empty();
        });

        if (gotFrame && !impl_->currentFrame_.empty()) {
            frame = impl_->currentFrame_.clone();
            return true;
        }
    }

    return false;
}

bool ToupCamAcquisition::startCapture(ToupCamFrameCallback callback) {
    if (!impl_->handle_) return false;
    impl_->frameCallback_ = callback;
    return true;
}

void ToupCamAcquisition::stopCapture() {
    impl_->frameCallback_ = nullptr;
}

bool ToupCamAcquisition::isCapturing() const {
    return impl_->capturing_;
}

bool ToupCamAcquisition::setAutoExposure(bool enable) {
    if (!impl_->handle_) return false;
    return SUCCEEDED(Toupcam_put_AutoExpoEnable(impl_->handle_, enable ? 1 : 0));
}

bool ToupCamAcquisition::getAutoExposure() const {
    if (!impl_->handle_) return false;
    int mode = 0;
    Toupcam_get_AutoExpoEnable(impl_->handle_, &mode);
    return mode != 0;
}

bool ToupCamAcquisition::setExposureTime(unsigned int microseconds) {
    if (!impl_->handle_) return false;
    return SUCCEEDED(Toupcam_put_ExpoTime(impl_->handle_, microseconds));
}

unsigned int ToupCamAcquisition::getExposureTime() const {
    if (!impl_->handle_) return 0;
    unsigned int time = 0;
    Toupcam_get_ExpoTime(impl_->handle_, &time);
    return time;
}

bool ToupCamAcquisition::setGain(unsigned short gain) {
    if (!impl_->handle_) return false;
    return SUCCEEDED(Toupcam_put_ExpoAGain(impl_->handle_, gain));
}

unsigned short ToupCamAcquisition::getGain() const {
    if (!impl_->handle_) return 0;
    unsigned short gain = 0;
    Toupcam_get_ExpoAGain(impl_->handle_, &gain);
    return gain;
}

bool ToupCamAcquisition::setAutoWhiteBalance() {
    if (!impl_->handle_) return false;
    return SUCCEEDED(Toupcam_AwbOnce(impl_->handle_, nullptr, nullptr));
}

bool ToupCamAcquisition::setWhiteBalance(int temp, int tint) {
    if (!impl_->handle_) return false;
    return SUCCEEDED(Toupcam_put_TempTint(impl_->handle_, temp, tint));
}

double ToupCamAcquisition::getActualFps() const {
    return impl_->actualFps_;
}

bool ToupCamAcquisition::setSpeedLevel(unsigned short level) {
    if (!impl_->handle_) return false;
    HRESULT hr = Toupcam_put_Speed(impl_->handle_, level);
    if (SUCCEEDED(hr)) {
        std::cout << "ToupCam: Speed level set to " << level << std::endl;
    }
    return SUCCEEDED(hr);
}

unsigned short ToupCamAcquisition::getSpeedLevel() const {
    if (!impl_->handle_) return 0;
    unsigned short speed = 0;
    Toupcam_get_Speed(impl_->handle_, &speed);
    return speed;
}

unsigned short ToupCamAcquisition::getMaxSpeedLevel() const {
    if (!impl_->handle_) return 0;
    HRESULT hr = Toupcam_get_MaxSpeed(impl_->handle_);
    if (SUCCEEDED(hr)) {
        return static_cast<unsigned short>(hr);
    }
    return 0;
}

std::string ToupCamAcquisition::getCameraInfoString() const {
    if (!impl_->handle_) return "Camera not connected";

    std::string info;

    // Get resolution info
    int width = 0, height = 0;
    Toupcam_get_Size(impl_->handle_, &width, &height);

    // Get speed info
    unsigned short speed = 0;
    Toupcam_get_Speed(impl_->handle_, &speed);
    int maxSpeed = Toupcam_get_MaxSpeed(impl_->handle_);

    // Get frame rate info
    unsigned nFrame = 0, nTime = 0, nTotalFrame = 0;
    Toupcam_get_FrameRate(impl_->handle_, &nFrame, &nTime, &nTotalFrame);

    double realFps = (nTime > 0) ? (nFrame * 1000.0 / nTime) : 0.0;

    info = "Resolution: " + std::to_string(width) + "x" + std::to_string(height) + "\n";
    info += "Speed Level: " + std::to_string(speed) + "/" + std::to_string(maxSpeed) + "\n";
    info += "SDK FPS: " + std::to_string(realFps) + "\n";
    info += "Measured FPS: " + std::to_string(impl_->actualFps_) + "\n";

    return info;
}

void ToupCamAcquisition::flushFrames() {
    if (!impl_->handle_) return;

    // Flush both hardware DDR and software buffers
    // TOUPCAM_OPTION_FLUSH = 0x3d, value 3 = both flush
    HRESULT hr = Toupcam_put_Option(impl_->handle_, 0x3d, 3);
    if (SUCCEEDED(hr)) {
        std::cout << "ToupCam: Flushed " << hr << " pending frames" << std::endl;
    }

    // Also clear our internal frame ready flag
    {
        std::lock_guard<std::mutex> lock(impl_->frameMutex_);
        impl_->frameReady_ = false;
    }
}

} // namespace wsi

#endif // HAVE_TOUPCAM
