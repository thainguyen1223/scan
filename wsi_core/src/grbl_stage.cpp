// File: src/grbl_stage.cpp
// GRBL-based stage controller implementation
#include "grbl_stage.h"
#include <iostream>
#include <sstream>
#include <thread>
#include <chrono>
#include <cstring>
#include <regex>

namespace wsi {

GrblStage::GrblStage(const std::string& port, int baudRate)
    : portName_(port), baudRate_(baudRate) {
    // Set default limits (adjust based on your stage)
    limits_.minX = 0;
    limits_.maxX = 100;  // 100mm travel
    limits_.minY = 0;
    limits_.maxY = 100;
    limits_.minZ = 0;
    limits_.maxZ = 10;   // 10mm Z travel for focus
}

GrblStage::~GrblStage() {
    disconnect();
}

bool GrblStage::initialize() {
    if (!openPort()) {
        lastError_ = "Failed to open serial port: " + portName_;
        return false;
    }

    // Wait for GRBL to boot (it sends a welcome message)
    std::this_thread::sleep_for(std::chrono::milliseconds(2000));

    // Clear any startup messages
    std::string response;
    readSerial(response, 500);

    // Send soft reset
    writeSerial("\x18");  // Ctrl-X
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    readSerial(response, 500);

    // Check connection by querying status
    if (!queryStatus()) {
        lastError_ = "GRBL not responding";
        closePort();
        return false;
    }

    connected_ = true;
    std::cout << "[GrblStage] Connected to " << portName_ << std::endl;
    return true;
}

void GrblStage::disconnect() {
    if (connected_) {
        stop();
        closePort();
        connected_ = false;
    }
}

bool GrblStage::home() {
    if (!connected_) return false;

    std::lock_guard<std::mutex> lock(mutex_);
    moving_ = true;

    // GRBL homing command
    if (!sendGCode("$H")) {
        moving_ = false;
        return false;
    }

    // Wait for homing to complete
    if (!waitForOk(60000)) {  // 60 second timeout for homing
        moving_ = false;
        lastError_ = "Homing timeout";
        return false;
    }

    // After homing, set position to 0,0,0
    currentPos_ = {0, 0, 0};
    moving_ = false;
    return true;
}

bool GrblStage::homeXY() {
    // GRBL doesn't support individual axis homing by default
    // Use full home and then move Z back
    double savedZ = currentPos_.z;
    if (!home()) return false;
    return moveToZ(savedZ);
}

bool GrblStage::homeZ() {
    // Move Z to 0 (top position)
    return moveToZ(0);
}

bool GrblStage::moveTo(double x, double y) {
    if (!connected_) return false;

    // Clamp to limits
    x = (std::max)(limits_.minX, (std::min)(limits_.maxX, x));
    y = (std::max)(limits_.minY, (std::min)(limits_.maxY, y));

    std::lock_guard<std::mutex> lock(mutex_);
    moving_ = true;
    targetPos_.x = x;
    targetPos_.y = y;

    // G1 = linear move with feed rate
    std::ostringstream cmd;
    cmd << "G1 X" << x << " Y" << y << " F" << feedRateXY_;

    if (!sendGCode(cmd.str())) {
        moving_ = false;
        return false;
    }

    return true;
}

bool GrblStage::moveToZ(double z) {
    if (!connected_) return false;

    z = (std::max)(limits_.minZ, (std::min)(limits_.maxZ, z));

    std::lock_guard<std::mutex> lock(mutex_);
    moving_ = true;
    targetPos_.z = z;

    std::ostringstream cmd;
    cmd << "G1 Z" << z << " F" << feedRateZ_;

    if (!sendGCode(cmd.str())) {
        moving_ = false;
        return false;
    }

    return true;
}

bool GrblStage::moveTo(const StagePosition& pos) {
    if (!connected_) return false;

    double x = (std::max)(limits_.minX, (std::min)(limits_.maxX, pos.x));
    double y = (std::max)(limits_.minY, (std::min)(limits_.maxY, pos.y));
    double z = (std::max)(limits_.minZ, (std::min)(limits_.maxZ, pos.z));

    std::lock_guard<std::mutex> lock(mutex_);
    moving_ = true;
    targetPos_ = {x, y, z};

    std::ostringstream cmd;
    cmd << "G1 X" << x << " Y" << y << " Z" << z << " F" << feedRateXY_;

    if (!sendGCode(cmd.str())) {
        moving_ = false;
        return false;
    }

    return true;
}

bool GrblStage::moveBy(double dx, double dy) {
    StagePosition pos = getPosition();
    return moveTo(pos.x + dx, pos.y + dy);
}

bool GrblStage::moveByZ(double dz) {
    StagePosition pos = getPosition();
    return moveToZ(pos.z + dz);
}

StagePosition GrblStage::getPosition() const {
    // Query current position from GRBL
    const_cast<GrblStage*>(this)->queryStatus();
    return currentPos_;
}

void GrblStage::setSpeed(double speedXY, double speedZ) {
    feedRateXY_ = speedXY;
    if (speedZ > 0) {
        feedRateZ_ = speedZ;
    }
}

bool GrblStage::waitForMove(int timeoutMs) {
    auto startTime = std::chrono::steady_clock::now();

    while (moving_) {
        queryStatus();

        // Check if we've reached target position (within tolerance)
        double dx = std::abs(currentPos_.x - targetPos_.x);
        double dy = std::abs(currentPos_.y - targetPos_.y);
        double dz = std::abs(currentPos_.z - targetPos_.z);

        if (dx < 0.01 && dy < 0.01 && dz < 0.01) {
            moving_ = false;
            return true;
        }

        // Check timeout
        auto elapsed = std::chrono::steady_clock::now() - startTime;
        if (std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() > timeoutMs) {
            lastError_ = "Move timeout";
            return false;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    return true;
}

void GrblStage::stop() {
    if (!connected_) return;

    // Send feed hold (pause)
    writeSerial("!");

    // Then send soft reset to clear queue
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    writeSerial("\x18");

    moving_ = false;
}

std::string GrblStage::getInfo() const {
    std::ostringstream info;
    info << "GRBL Stage Controller\n"
         << "Port: " << portName_ << " @ " << baudRate_ << " baud\n"
         << "Connected: " << (connected_ ? "Yes" : "No") << "\n"
         << "Position: X=" << currentPos_.x << " Y=" << currentPos_.y
         << " Z=" << currentPos_.z << " mm\n"
         << "Feed Rate XY: " << feedRateXY_ << " mm/min\n"
         << "Feed Rate Z: " << feedRateZ_ << " mm/min\n"
         << "Steps/mm: X=" << stepsPerMmX_ << " Y=" << stepsPerMmY_
         << " Z=" << stepsPerMmZ_;
    return info.str();
}

void GrblStage::setStepsPerMm(double stepsX, double stepsY, double stepsZ) {
    stepsPerMmX_ = stepsX;
    stepsPerMmY_ = stepsY;
    stepsPerMmZ_ = stepsZ;

    if (connected_) {
        // Update GRBL settings
        std::ostringstream cmd;
        cmd << "$100=" << stepsX;  // X steps/mm
        sendGCode(cmd.str());
        waitForOk();

        cmd.str("");
        cmd << "$101=" << stepsY;  // Y steps/mm
        sendGCode(cmd.str());
        waitForOk();

        cmd.str("");
        cmd << "$102=" << stepsZ;  // Z steps/mm
        sendGCode(cmd.str());
        waitForOk();
    }
}

void GrblStage::setAcceleration(double accelXY, double accelZ) {
    if (connected_) {
        std::ostringstream cmd;
        cmd << "$120=" << accelXY;  // X acceleration
        sendGCode(cmd.str());
        waitForOk();

        cmd.str("");
        cmd << "$121=" << accelXY;  // Y acceleration
        sendGCode(cmd.str());
        waitForOk();

        cmd.str("");
        cmd << "$122=" << accelZ;   // Z acceleration
        sendGCode(cmd.str());
        waitForOk();
    }
}

bool GrblStage::sendCommand(const std::string& cmd, std::string& response) {
    if (!connected_) return false;

    std::lock_guard<std::mutex> lock(mutex_);

    if (!writeSerial(cmd + "\n")) {
        return false;
    }

    return readLine(response, 2000);
}

bool GrblStage::queryStatus() {
    if (!connected_) return false;

    // Send status query command
    writeSerial("?");

    std::string response;
    if (!readLine(response, 500)) {
        return false;
    }

    return parseStatusResponse(response);
}

// Private methods

bool GrblStage::openPort() {
#ifdef _WIN32
    // Windows serial port
    std::string portPath = "\\\\.\\" + portName_;
    serialHandle_ = CreateFileA(
        portPath.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        0,
        nullptr
    );

    if (serialHandle_ == INVALID_HANDLE_VALUE) {
        return false;
    }

    // Configure serial port
    DCB dcbSerialParams = {0};
    dcbSerialParams.DCBlength = sizeof(dcbSerialParams);

    if (!GetCommState(serialHandle_, &dcbSerialParams)) {
        CloseHandle(serialHandle_);
        serialHandle_ = INVALID_HANDLE_VALUE;
        return false;
    }

    dcbSerialParams.BaudRate = baudRate_;
    dcbSerialParams.ByteSize = 8;
    dcbSerialParams.StopBits = ONESTOPBIT;
    dcbSerialParams.Parity = NOPARITY;

    if (!SetCommState(serialHandle_, &dcbSerialParams)) {
        CloseHandle(serialHandle_);
        serialHandle_ = INVALID_HANDLE_VALUE;
        return false;
    }

    // Set timeouts
    COMMTIMEOUTS timeouts = {0};
    timeouts.ReadIntervalTimeout = 50;
    timeouts.ReadTotalTimeoutConstant = 50;
    timeouts.ReadTotalTimeoutMultiplier = 10;
    timeouts.WriteTotalTimeoutConstant = 50;
    timeouts.WriteTotalTimeoutMultiplier = 10;

    SetCommTimeouts(serialHandle_, &timeouts);

    return true;

#else
    // Linux/Unix serial port
    serialFd_ = open(portName_.c_str(), O_RDWR | O_NOCTTY | O_SYNC);
    if (serialFd_ < 0) {
        return false;
    }

    struct termios tty;
    memset(&tty, 0, sizeof(tty));

    if (tcgetattr(serialFd_, &tty) != 0) {
        close(serialFd_);
        serialFd_ = -1;
        return false;
    }

    // Set baud rate
    speed_t speed;
    switch (baudRate_) {
        case 9600: speed = B9600; break;
        case 19200: speed = B19200; break;
        case 38400: speed = B38400; break;
        case 57600: speed = B57600; break;
        case 115200: speed = B115200; break;
        default: speed = B115200;
    }
    cfsetospeed(&tty, speed);
    cfsetispeed(&tty, speed);

    tty.c_cflag = (tty.c_cflag & ~CSIZE) | CS8;  // 8-bit chars
    tty.c_iflag &= ~IGNBRK;
    tty.c_lflag = 0;
    tty.c_oflag = 0;
    tty.c_cc[VMIN] = 0;
    tty.c_cc[VTIME] = 5;

    tty.c_iflag &= ~(IXON | IXOFF | IXANY);
    tty.c_cflag |= (CLOCAL | CREAD);
    tty.c_cflag &= ~(PARENB | PARODD);
    tty.c_cflag &= ~CSTOPB;
    tty.c_cflag &= ~CRTSCTS;

    if (tcsetattr(serialFd_, TCSANOW, &tty) != 0) {
        close(serialFd_);
        serialFd_ = -1;
        return false;
    }

    return true;
#endif
}

void GrblStage::closePort() {
#ifdef _WIN32
    if (serialHandle_ != INVALID_HANDLE_VALUE) {
        CloseHandle(serialHandle_);
        serialHandle_ = INVALID_HANDLE_VALUE;
    }
#else
    if (serialFd_ >= 0) {
        close(serialFd_);
        serialFd_ = -1;
    }
#endif
}

bool GrblStage::writeSerial(const std::string& data) {
#ifdef _WIN32
    if (serialHandle_ == INVALID_HANDLE_VALUE) return false;

    DWORD bytesWritten;
    return WriteFile(serialHandle_, data.c_str(),
                     static_cast<DWORD>(data.length()), &bytesWritten, nullptr)
           && bytesWritten == data.length();
#else
    if (serialFd_ < 0) return false;

    ssize_t written = write(serialFd_, data.c_str(), data.length());
    return written == static_cast<ssize_t>(data.length());
#endif
}

bool GrblStage::readSerial(std::string& data, int timeoutMs) {
    data.clear();
    auto startTime = std::chrono::steady_clock::now();

#ifdef _WIN32
    if (serialHandle_ == INVALID_HANDLE_VALUE) return false;

    char buffer[256];
    DWORD bytesRead;

    while (true) {
        if (ReadFile(serialHandle_, buffer, sizeof(buffer) - 1, &bytesRead, nullptr)) {
            if (bytesRead > 0) {
                buffer[bytesRead] = '\0';
                data += buffer;
            }
        }

        auto elapsed = std::chrono::steady_clock::now() - startTime;
        if (std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() > timeoutMs) {
            break;
        }

        if (bytesRead == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
#else
    if (serialFd_ < 0) return false;

    char buffer[256];

    while (true) {
        ssize_t bytesRead = read(serialFd_, buffer, sizeof(buffer) - 1);
        if (bytesRead > 0) {
            buffer[bytesRead] = '\0';
            data += buffer;
        }

        auto elapsed = std::chrono::steady_clock::now() - startTime;
        if (std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() > timeoutMs) {
            break;
        }

        if (bytesRead <= 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
#endif

    return !data.empty();
}

bool GrblStage::readLine(std::string& line, int timeoutMs) {
    line.clear();
    auto startTime = std::chrono::steady_clock::now();

    while (true) {
#ifdef _WIN32
        if (serialHandle_ == INVALID_HANDLE_VALUE) return false;

        char c;
        DWORD bytesRead;
        if (ReadFile(serialHandle_, &c, 1, &bytesRead, nullptr) && bytesRead == 1) {
            if (c == '\n') {
                return true;
            } else if (c != '\r') {
                line += c;
            }
        }
#else
        if (serialFd_ < 0) return false;

        char c;
        if (read(serialFd_, &c, 1) == 1) {
            if (c == '\n') {
                return true;
            } else if (c != '\r') {
                line += c;
            }
        }
#endif

        auto elapsed = std::chrono::steady_clock::now() - startTime;
        if (std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() > timeoutMs) {
            return !line.empty();
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

bool GrblStage::sendGCode(const std::string& gcode) {
    return writeSerial(gcode + "\n");
}

bool GrblStage::waitForOk(int timeoutMs) {
    auto startTime = std::chrono::steady_clock::now();

    while (true) {
        std::string line;
        if (readLine(line, 100)) {
            if (line == "ok") {
                return true;
            } else if (line.find("error") != std::string::npos) {
                lastError_ = line;
                return false;
            }
        }

        auto elapsed = std::chrono::steady_clock::now() - startTime;
        if (std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() > timeoutMs) {
            lastError_ = "Timeout waiting for ok";
            return false;
        }
    }
}

bool GrblStage::parseStatusResponse(const std::string& response) {
    // GRBL status format: <Idle|MPos:0.000,0.000,0.000|...>
    // or <Run|MPos:10.000,20.000,5.000|...>

    std::regex posRegex(R"(MPos:(-?[\d.]+),(-?[\d.]+),(-?[\d.]+))");
    std::smatch match;

    if (std::regex_search(response, match, posRegex) && match.size() >= 4) {
        currentPos_.x = std::stod(match[1].str());
        currentPos_.y = std::stod(match[2].str());
        currentPos_.z = std::stod(match[3].str());
    }

    // Check state
    if (response.find("<Idle") != std::string::npos) {
        moving_ = false;
    } else if (response.find("<Run") != std::string::npos ||
               response.find("<Jog") != std::string::npos ||
               response.find("<Home") != std::string::npos) {
        moving_ = true;
    }

    return true;
}

// Factory function implementation
std::unique_ptr<StageInterface> createStage(const std::string& type, const std::string& port) {
    if (type == "mock" || type == "test") {
        return std::make_unique<MockStage>();
    } else if (type == "grbl" || type == "GRBL") {
        return std::make_unique<GrblStage>(port);
    }
    // Add more stage types here as needed
    return nullptr;
}

} // namespace wsi
