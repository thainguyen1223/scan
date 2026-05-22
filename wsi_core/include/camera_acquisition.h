#pragma once

#include <opencv2/opencv.hpp>
#include <string>
#include <vector>
#include <functional>
#include <memory>

namespace wsi {

// Camera backend type
enum class CameraBackend {
    DirectShow,    // Standard UVC cameras via DirectShow/OpenCV
    ToupCam        // ToupTek cameras via native SDK
};

// Camera device information
struct CameraDevice {
    int index;
    std::string name;
    std::string path;      // Device path (Windows: \\?\usb#vid_...) or ToupCam ID
    std::string driver;    // Backend driver name
    CameraBackend backend = CameraBackend::DirectShow;

    // ToupCam-specific info
    int maxWidth = 0;
    int maxHeight = 0;
    int numResolutions = 0;
    int maxSpeedLevel = 0;   // Speed levels for FPS control
    bool isUSB3 = false;     // True if USB 3.0 camera
    bool isUSB3OverUSB2 = false;  // USB 3.0 camera on USB 2.0 port (performance warning)
};

// Camera resolution/format
struct CameraFormat {
    int width;
    int height;
    double fps;
    std::string fourcc;    // e.g., "MJPG", "YUY2", "RGB3"
};

// Camera properties for exposure/white balance control
struct CameraProperties {
    // Exposure control
    bool autoExposure = true;
    double exposure = -6.0;        // Log2 scale (e.g., -6 = 1/64s)
    double exposureMin = -13.0;
    double exposureMax = 0.0;

    // White balance control
    bool autoWhiteBalance = true;
    double whiteBalance = 5500.0;  // Color temperature in Kelvin
    double whiteBalanceMin = 2800.0;
    double whiteBalanceMax = 6500.0;

    // Gain control
    bool autoGain = true;
    double gain = 0.0;
    double gainMin = 0.0;
    double gainMax = 255.0;

    // Focus control (if supported)
    bool autoFocus = true;
    double focus = 0.0;
    double focusMin = 0.0;
    double focusMax = 255.0;

    // Brightness/contrast
    double brightness = 128.0;
    double contrast = 128.0;
    double saturation = 128.0;
};

// Frame callback type
using FrameCallback = std::function<void(const cv::Mat& frame, int64_t timestamp)>;

// Camera acquisition class with Media Foundation support
class CameraAcquisition {
public:
    CameraAcquisition();
    ~CameraAcquisition();

    // Enumerate available camera devices
    static std::vector<CameraDevice> enumerateDevices();

    // Get available formats for a device
    static std::vector<CameraFormat> getAvailableFormats(int deviceIndex);

    // Open camera by index with optional format
    bool open(int deviceIndex = 0);
    bool open(int deviceIndex, const CameraFormat& format);
    bool open(const std::string& devicePath);

    // Check if camera is open
    bool isOpen() const;

    // Close the camera
    void close();

    // Grab the next frame (blocking)
    bool grabFrame(cv::Mat& frame);

    // Grab frame with timestamp
    bool grabFrame(cv::Mat& frame, int64_t& timestamp);

    // Start continuous capture with callback
    bool startCapture(FrameCallback callback);
    void stopCapture();
    bool isCapturing() const;

    // Get/Set camera properties
    CameraProperties getProperties() const;
    bool setProperties(const CameraProperties& props);

    // Individual property setters
    bool setExposure(double value, bool autoMode = false);
    bool setWhiteBalance(double kelvin, bool autoMode = false);
    bool setGain(double value, bool autoMode = false);
    bool setFocus(double value, bool autoMode = false);

    // One-shot auto white balance: uses ToupCam hardware AWB if available,
    // falls back to DirectShow CAP_PROP_AUTO_WB toggle
    bool triggerAutoWhiteBalance();

    // Get current format
    CameraFormat getCurrentFormat() const;

    // Set format (may require reopen)
    bool setFormat(const CameraFormat& format);

    // Set resolution by index (for ToupCam - 0=highest, 1=medium, etc.)
    bool setResolutionIndex(int resolutionIndex);

    // Get frame rate statistics
    double getActualFps() const;
    int getDroppedFrames() const;

    // Flush pending frames (useful before starting a scan to get fresh frames)
    void flushFrames();

    // Monotonically increasing counter: increments once per new frame from camera.
    // Returns 0 for non-ToupCam backends (no dedup needed — DirectShow blocks on new frames).
    uint64_t getFrameCount() const;

    // Retrieve the most recent frame (used for preview)
    cv::Mat getCurrentFrame();

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace wsi
