// File: include/grbl_stage.h
// GRBL-based stage controller for DIY motorized microscope stages
#pragma once

#include "auto_stage.h"
#include <string>
#include <mutex>
#include <atomic>

#ifdef _WIN32
#include <windows.h>
#else
#include <termios.h>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace wsi {

// GRBL stage controller
// Compatible with GRBL firmware (commonly used in CNC machines)
// Tested with Arduino + GRBL 1.1h
class GrblStage : public StageInterface {
public:
    // Constructor with serial port settings
    // port: COM port (e.g., "COM3" on Windows, "/dev/ttyUSB0" on Linux)
    // baudRate: typically 115200 for GRBL
    GrblStage(const std::string& port, int baudRate = 115200);
    ~GrblStage();

    // StageInterface implementation
    bool initialize() override;
    bool isConnected() const override { return connected_; }
    void disconnect() override;

    bool home() override;
    bool homeXY() override;
    bool homeZ() override;

    bool moveTo(double x, double y) override;
    bool moveToZ(double z) override;
    bool moveTo(const StagePosition& pos) override;

    bool moveBy(double dx, double dy) override;
    bool moveByZ(double dz) override;

    StagePosition getPosition() const override;
    StageLimits getLimits() const override { return limits_; }

    void setSpeed(double speedXY, double speedZ = 0) override;
    double getSpeedXY() const override { return feedRateXY_; }
    double getSpeedZ() const override { return feedRateZ_; }

    bool waitForMove(int timeoutMs = 10000) override;
    void stop() override;

    std::string getInfo() const override;

    // GRBL-specific methods

    // Set steps per mm (for calibration)
    void setStepsPerMm(double stepsX, double stepsY, double stepsZ);

    // Set acceleration (mm/s^2)
    void setAcceleration(double accelXY, double accelZ);

    // Set stage limits (travel range in mm)
    void setLimits(const StageLimits& limits) { limits_ = limits; }

    // Send raw GRBL command (for debugging/advanced use)
    bool sendCommand(const std::string& cmd, std::string& response);

    // Get GRBL status (position, state)
    bool queryStatus();

    // Check if stage is currently moving
    bool isMoving() const { return moving_; }

    // Get last error message
    std::string getLastError() const { return lastError_; }

private:
    // Serial port operations
    bool openPort();
    void closePort();
    bool writeSerial(const std::string& data);
    bool readSerial(std::string& data, int timeoutMs = 1000);
    bool readLine(std::string& line, int timeoutMs = 1000);

    // GRBL communication
    bool sendGCode(const std::string& gcode);
    bool waitForOk(int timeoutMs = 5000);
    bool parseStatusResponse(const std::string& response);

    // Serial port settings
    std::string portName_;
    int baudRate_;

#ifdef _WIN32
    HANDLE serialHandle_ = INVALID_HANDLE_VALUE;
#else
    int serialFd_ = -1;
#endif

    // State
    std::atomic<bool> connected_{false};
    std::atomic<bool> moving_{false};
    mutable std::mutex mutex_;

    // Position tracking
    StagePosition currentPos_;
    StagePosition targetPos_;

    // Configuration
    StageLimits limits_;
    double feedRateXY_ = 1000.0;  // mm/min (GRBL uses mm/min)
    double feedRateZ_ = 500.0;
    double stepsPerMmX_ = 800.0;  // Default for 200 step motor, 8 microstep, 2mm pitch
    double stepsPerMmY_ = 800.0;
    double stepsPerMmZ_ = 800.0;

    // Error handling
    std::string lastError_;
};

// Factory function to create appropriate stage based on configuration
std::unique_ptr<StageInterface> createStage(const std::string& type, const std::string& port);

} // namespace wsi
