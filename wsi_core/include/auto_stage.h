// File: include/auto_stage.h
#pragma once
#include <string>
#include <utility>
#include <functional>
#include <chrono>
#include <thread>

namespace wsi {

// Stage position structure
struct StagePosition {
    double x = 0.0;  // mm
    double y = 0.0;  // mm
    double z = 0.0;  // mm (focus)
};

// Stage limits structure
struct StageLimits {
    double minX = 0.0, maxX = 100.0;  // mm
    double minY = 0.0, maxY = 100.0;  // mm
    double minZ = 0.0, maxZ = 10.0;   // mm
};

// Abstract interface for motorized stage
class StageInterface {
public:
    virtual ~StageInterface() = default;

    // Initialization and connection
    virtual bool initialize() = 0;
    virtual bool isConnected() const = 0;
    virtual void disconnect() = 0;

    // Homing
    virtual bool home() = 0;
    virtual bool homeXY() = 0;  // Home only XY
    virtual bool homeZ() = 0;   // Home only Z (focus)

    // Movement - absolute coordinates (mm)
    virtual bool moveTo(double x, double y) = 0;
    virtual bool moveToZ(double z) = 0;
    virtual bool moveTo(const StagePosition& pos) = 0;

    // Movement - relative coordinates (mm)
    virtual bool moveBy(double dx, double dy) = 0;
    virtual bool moveByZ(double dz) = 0;

    // Position query
    virtual StagePosition getPosition() const = 0;
    virtual StageLimits getLimits() const = 0;

    // Speed control
    virtual void setSpeed(double speedXY, double speedZ = 0) = 0;
    virtual double getSpeedXY() const = 0;
    virtual double getSpeedZ() const = 0;

    // Wait for movement to complete
    virtual bool waitForMove(int timeoutMs = 10000) = 0;

    // Emergency stop
    virtual void stop() = 0;

    // Get stage info
    virtual std::string getInfo() const = 0;
};

// Mock implementation for testing without hardware
class MockStage : public StageInterface {
public:
    MockStage() : connected_(false), speedXY_(10.0), speedZ_(2.0) {
        limits_.minX = 0; limits_.maxX = 150;
        limits_.minY = 0; limits_.maxY = 100;
        limits_.minZ = 0; limits_.maxZ = 10;
    }

    bool initialize() override {
        connected_ = true;
        return true;
    }

    bool isConnected() const override { return connected_; }

    void disconnect() override {
        connected_ = false;
    }

    bool home() override {
        if (!connected_) return false;
        pos_ = {0, 0, 0};
        return true;
    }

    bool homeXY() override {
        if (!connected_) return false;
        pos_.x = 0;
        pos_.y = 0;
        return true;
    }

    bool homeZ() override {
        if (!connected_) return false;
        pos_.z = 0;
        return true;
    }

    bool moveTo(double x, double y) override {
        if (!connected_) return false;
        // Clamp to limits
        pos_.x = std::max(limits_.minX, std::min(limits_.maxX, x));
        pos_.y = std::max(limits_.minY, std::min(limits_.maxY, y));
        // Simulate movement delay
        simulateMovement();
        return true;
    }

    bool moveToZ(double z) override {
        if (!connected_) return false;
        pos_.z = std::max(limits_.minZ, std::min(limits_.maxZ, z));
        return true;
    }

    bool moveTo(const StagePosition& pos) override {
        if (!moveTo(pos.x, pos.y)) return false;
        return moveToZ(pos.z);
    }

    bool moveBy(double dx, double dy) override {
        return moveTo(pos_.x + dx, pos_.y + dy);
    }

    bool moveByZ(double dz) override {
        return moveToZ(pos_.z + dz);
    }

    StagePosition getPosition() const override { return pos_; }
    StageLimits getLimits() const override { return limits_; }

    void setSpeed(double speedXY, double speedZ = 0) override {
        speedXY_ = speedXY;
        if (speedZ > 0) speedZ_ = speedZ;
    }

    double getSpeedXY() const override { return speedXY_; }
    double getSpeedZ() const override { return speedZ_; }

    bool waitForMove(int timeoutMs = 10000) override {
        (void)timeoutMs;
        return true;  // Mock stage moves instantly
    }

    void stop() override {
        // No-op for mock
    }

    std::string getInfo() const override {
        return "MockStage (Simulation)";
    }

private:
    void simulateMovement() {
        // Simulate a small delay for realistic behavior in testing
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    StagePosition pos_;
    StageLimits limits_;
    bool connected_;
    double speedXY_;
    double speedZ_;
};

// Serial port stage (placeholder for real hardware implementation)
class SerialStage : public StageInterface {
public:
    SerialStage(const std::string& port, int baudRate = 115200)
        : port_(port), baudRate_(baudRate), connected_(false) {}

    bool initialize() override {
        // TODO: Implement serial port connection
        // Open serial port, send initialization commands
        connected_ = false;  // Will be true when implemented
        return connected_;
    }

    bool isConnected() const override { return connected_; }
    void disconnect() override { connected_ = false; }

    bool home() override { return false; }  // TODO: Implement
    bool homeXY() override { return false; }
    bool homeZ() override { return false; }

    bool moveTo(double x, double y) override {
        (void)x; (void)y;
        return false;  // TODO: Implement
    }

    bool moveToZ(double z) override {
        (void)z;
        return false;
    }

    bool moveTo(const StagePosition& pos) override {
        return moveTo(pos.x, pos.y) && moveToZ(pos.z);
    }

    bool moveBy(double dx, double dy) override {
        auto pos = getPosition();
        return moveTo(pos.x + dx, pos.y + dy);
    }

    bool moveByZ(double dz) override {
        return moveToZ(getPosition().z + dz);
    }

    StagePosition getPosition() const override { return pos_; }
    StageLimits getLimits() const override { return limits_; }

    void setSpeed(double speedXY, double speedZ = 0) override {
        speedXY_ = speedXY;
        if (speedZ > 0) speedZ_ = speedZ;
    }

    double getSpeedXY() const override { return speedXY_; }
    double getSpeedZ() const override { return speedZ_; }

    bool waitForMove(int timeoutMs = 10000) override {
        (void)timeoutMs;
        return true;
    }

    void stop() override {}

    std::string getInfo() const override {
        return "SerialStage on " + port_;
    }

private:
    std::string port_;
    int baudRate_;
    bool connected_;
    StagePosition pos_;
    StageLimits limits_;
    double speedXY_ = 10.0;
    double speedZ_ = 2.0;
};

} // namespace wsi
