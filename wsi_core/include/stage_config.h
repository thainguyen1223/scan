// File: include/stage_config.h
// Stage configuration for DIY motorized microscope stages
#pragma once

#include <string>
#include <nlohmann/json.hpp>
#include <fstream>

namespace wsi {

// Hardware configuration for DIY stage
struct StageHardwareConfig {
    // Motor settings
    int stepsPerRevolution = 200;      // NEMA 17: 200, NEMA 23: 200
    int microsteps = 8;                 // 1, 2, 4, 8, 16, 32
    double leadScrewPitch = 2.0;        // Lead screw pitch in mm (T8 = 2mm)

    // Calculated steps per mm
    double getStepsPerMm() const {
        // steps_per_mm = (steps_per_rev * microsteps) / lead_screw_pitch
        return (stepsPerRevolution * microsteps) / leadScrewPitch;
    }

    // Axis-specific configurations
    struct AxisConfig {
        double stepsPerMm = 800.0;      // Override if different per axis
        double maxSpeed = 2000.0;       // mm/min
        double acceleration = 100.0;    // mm/s^2
        double travel = 100.0;          // Max travel in mm
        bool inverted = false;          // Invert direction
        bool hasEndstop = true;         // Has limit switch
    };

    AxisConfig axisX;
    AxisConfig axisY;
    AxisConfig axisZ;

    // Serial port settings
    std::string serialPort = "COM3";    // Windows: COM3, Linux: /dev/ttyUSB0
    int baudRate = 115200;              // GRBL default

    // Homing settings
    double homingSpeed = 500.0;         // mm/min
    double homingPulloff = 1.0;         // mm to back off after homing

    // Microscope specific
    double safeZHeight = 5.0;           // Safe Z height during XY moves (mm)
    bool raiseZBeforeXYMove = true;     // Raise Z before XY movement
};

// Save/load configuration to JSON
inline void to_json(nlohmann::json& j, const StageHardwareConfig::AxisConfig& a) {
    j = nlohmann::json{
        {"stepsPerMm", a.stepsPerMm},
        {"maxSpeed", a.maxSpeed},
        {"acceleration", a.acceleration},
        {"travel", a.travel},
        {"inverted", a.inverted},
        {"hasEndstop", a.hasEndstop}
    };
}

inline void from_json(const nlohmann::json& j, StageHardwareConfig::AxisConfig& a) {
    if (j.contains("stepsPerMm")) j.at("stepsPerMm").get_to(a.stepsPerMm);
    if (j.contains("maxSpeed")) j.at("maxSpeed").get_to(a.maxSpeed);
    if (j.contains("acceleration")) j.at("acceleration").get_to(a.acceleration);
    if (j.contains("travel")) j.at("travel").get_to(a.travel);
    if (j.contains("inverted")) j.at("inverted").get_to(a.inverted);
    if (j.contains("hasEndstop")) j.at("hasEndstop").get_to(a.hasEndstop);
}

inline void to_json(nlohmann::json& j, const StageHardwareConfig& c) {
    j = nlohmann::json{
        {"stepsPerRevolution", c.stepsPerRevolution},
        {"microsteps", c.microsteps},
        {"leadScrewPitch", c.leadScrewPitch},
        {"axisX", c.axisX},
        {"axisY", c.axisY},
        {"axisZ", c.axisZ},
        {"serialPort", c.serialPort},
        {"baudRate", c.baudRate},
        {"homingSpeed", c.homingSpeed},
        {"homingPulloff", c.homingPulloff},
        {"safeZHeight", c.safeZHeight},
        {"raiseZBeforeXYMove", c.raiseZBeforeXYMove}
    };
}

inline void from_json(const nlohmann::json& j, StageHardwareConfig& c) {
    if (j.contains("stepsPerRevolution")) j.at("stepsPerRevolution").get_to(c.stepsPerRevolution);
    if (j.contains("microsteps")) j.at("microsteps").get_to(c.microsteps);
    if (j.contains("leadScrewPitch")) j.at("leadScrewPitch").get_to(c.leadScrewPitch);
    if (j.contains("axisX")) j.at("axisX").get_to(c.axisX);
    if (j.contains("axisY")) j.at("axisY").get_to(c.axisY);
    if (j.contains("axisZ")) j.at("axisZ").get_to(c.axisZ);
    if (j.contains("serialPort")) j.at("serialPort").get_to(c.serialPort);
    if (j.contains("baudRate")) j.at("baudRate").get_to(c.baudRate);
    if (j.contains("homingSpeed")) j.at("homingSpeed").get_to(c.homingSpeed);
    if (j.contains("homingPulloff")) j.at("homingPulloff").get_to(c.homingPulloff);
    if (j.contains("safeZHeight")) j.at("safeZHeight").get_to(c.safeZHeight);
    if (j.contains("raiseZBeforeXYMove")) j.at("raiseZBeforeXYMove").get_to(c.raiseZBeforeXYMove);
}

// Helper functions
inline bool saveStageConfig(const StageHardwareConfig& config, const std::string& path) {
    try {
        nlohmann::json j = config;
        std::ofstream file(path);
        file << j.dump(2);
        return true;
    } catch (...) {
        return false;
    }
}

inline bool loadStageConfig(StageHardwareConfig& config, const std::string& path) {
    try {
        std::ifstream file(path);
        nlohmann::json j;
        file >> j;
        config = j.get<StageHardwareConfig>();
        return true;
    } catch (...) {
        return false;
    }
}

// Common motor configurations (presets)
namespace StagePresets {

    // NEMA 17 with T8 lead screw (common 3D printer setup)
    inline StageHardwareConfig nema17_T8() {
        StageHardwareConfig config;
        config.stepsPerRevolution = 200;
        config.microsteps = 8;
        config.leadScrewPitch = 2.0;  // T8 = 2mm pitch

        double spm = config.getStepsPerMm();  // 800 steps/mm
        config.axisX.stepsPerMm = spm;
        config.axisY.stepsPerMm = spm;
        config.axisZ.stepsPerMm = spm;

        config.axisX.maxSpeed = 2000;   // mm/min
        config.axisY.maxSpeed = 2000;
        config.axisZ.maxSpeed = 500;    // Slower Z for precision

        config.axisX.travel = 75;       // 75x50mm slide
        config.axisY.travel = 50;
        config.axisZ.travel = 10;       // Focus range

        return config;
    }

    // High precision with 16 microsteps
    inline StageHardwareConfig highPrecision() {
        StageHardwareConfig config = nema17_T8();
        config.microsteps = 16;

        double spm = config.getStepsPerMm();  // 1600 steps/mm
        config.axisX.stepsPerMm = spm;
        config.axisY.stepsPerMm = spm;
        config.axisZ.stepsPerMm = spm * 2;  // Even finer Z for focus

        config.axisX.maxSpeed = 1000;   // Slower for precision
        config.axisY.maxSpeed = 1000;
        config.axisZ.maxSpeed = 200;

        return config;
    }

    // Belt drive (faster but less precise)
    inline StageHardwareConfig beltDrive_GT2() {
        StageHardwareConfig config;
        config.stepsPerRevolution = 200;
        config.microsteps = 16;
        // GT2 belt with 20 tooth pulley: 20 * 2mm = 40mm per revolution
        config.leadScrewPitch = 40.0;

        double spm = (config.stepsPerRevolution * config.microsteps) / config.leadScrewPitch;
        config.axisX.stepsPerMm = spm;  // 80 steps/mm
        config.axisY.stepsPerMm = spm;

        // Z axis still uses lead screw for precision
        config.axisZ.stepsPerMm = 1600;

        config.axisX.maxSpeed = 5000;   // Fast XY
        config.axisY.maxSpeed = 5000;
        config.axisZ.maxSpeed = 200;

        return config;
    }
}

} // namespace wsi
