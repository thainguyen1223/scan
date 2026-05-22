#pragma once

#ifdef HAVE_TOUPCAM

#include <opencv2/opencv.hpp>
#include <string>
#include <vector>
#include <functional>
#include <memory>
#include <atomic>
#include <mutex>

namespace wsi {

// ToupCam device information
struct ToupCamDevice {
    int index;
    std::string name;
    std::string id;
    unsigned int maxWidth;
    unsigned int maxHeight;
    int numResolutions;
    int numStillResolutions;  // Still image resolutions (may differ from preview)
    int maxSpeedLevel;        // Maximum speed level for FPS control
    bool isUSB3;              // True if USB 3.0 camera
    bool isUSB3OverUSB2;      // USB 3.0 camera connected to USB 2.0 port
    unsigned long long flags; // Camera flags
};

// ToupCam resolution
struct ToupCamResolution {
    unsigned int width;
    unsigned int height;
};

// Frame callback type
using ToupCamFrameCallback = std::function<void(const cv::Mat& frame, int64_t timestamp)>;

// ToupCam acquisition class - native SDK wrapper
class ToupCamAcquisition {
public:
    ToupCamAcquisition();
    ~ToupCamAcquisition();

    // Enumerate available ToupCam devices
    static std::vector<ToupCamDevice> enumerateDevices();

    // Get available resolutions for a device
    static std::vector<ToupCamResolution> getResolutions(int deviceIndex);

    // Open camera by index
    bool open(int deviceIndex = 0);

    // Open camera by ID string
    bool open(const std::string& deviceId);

    // Check if camera is open
    bool isOpen() const;

    // Close the camera
    void close();

    // Set resolution by index (0 = highest, etc.)
    bool setResolution(unsigned int resolutionIndex);

    // Get current resolution
    ToupCamResolution getCurrentResolution() const;

    // Get number of available resolutions
    int getResolutionCount() const;

    // Grab the next frame (blocking with timeout)
    bool grabFrame(cv::Mat& frame, int timeoutMs = 1000);

    // Start continuous capture with callback
    bool startCapture(ToupCamFrameCallback callback);
    void stopCapture();
    bool isCapturing() const;

    // Exposure control
    bool setAutoExposure(bool enable);
    bool getAutoExposure() const;
    bool setExposureTime(unsigned int microseconds);
    unsigned int getExposureTime() const;

    // Gain control
    bool setGain(unsigned short gain);
    unsigned short getGain() const;

    // White balance
    bool setAutoWhiteBalance();
    bool setWhiteBalance(int temp, int tint);

    // Speed level control (higher = faster FPS, lower quality)
    bool setSpeedLevel(unsigned short level);
    unsigned short getSpeedLevel() const;
    unsigned short getMaxSpeedLevel() const;

    // Get actual FPS
    double getActualFps() const;

    // Flush pending frames (call before starting scan to get fresh frames)
    void flushFrames();

    // Returns a monotonically increasing counter — increments once per new frame delivered
    // by the SDK. Used by the pipeline to detect truly new frames and avoid processing duplicates.
    uint64_t getFrameCount() const;

    // Get camera info string for diagnostics
    std::string getCameraInfoString() const;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace wsi

#endif // HAVE_TOUPCAM
