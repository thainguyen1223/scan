#pragma once

#include <QDialog>
#include <QLineEdit>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QComboBox>
#include <QCheckBox>
#include <QGroupBox>
#include <QPushButton>
#include <QLabel>
#include <QTabWidget>
#include <stage_config.h>

class StageSettingsDialog : public QDialog {
    Q_OBJECT

public:
    explicit StageSettingsDialog(QWidget* parent = nullptr);

    void setConfig(const wsi::StageHardwareConfig& config);
    wsi::StageHardwareConfig getConfig() const;

private slots:
    void onPresetChanged(int index);
    void onTestConnection();
    void onSaveConfig();
    void onLoadConfig();
    void updateCalculatedValues();

private:
    void setupUI();
    void createConnectionTab();
    void createMotorTab();
    void createAxisTab(const QString& name, QWidget* tab);
    void createCalibrationTab();

    QTabWidget* tabWidget_;

    // Connection settings
    QComboBox* portCombo_;
    QComboBox* baudRateCombo_;
    QPushButton* testConnectionBtn_;
    QLabel* connectionStatus_;

    // Motor settings
    QComboBox* presetCombo_;
    QSpinBox* stepsPerRevSpin_;
    QComboBox* microstepCombo_;
    QDoubleSpinBox* leadScrewPitchSpin_;
    QLabel* calculatedStepsPerMmLabel_;

    // Axis-specific settings (X, Y, Z)
    struct AxisWidgets {
        QDoubleSpinBox* stepsPerMm;
        QDoubleSpinBox* maxSpeed;
        QDoubleSpinBox* acceleration;
        QDoubleSpinBox* travel;
        QCheckBox* inverted;
        QCheckBox* hasEndstop;
    };
    AxisWidgets axisX_, axisY_, axisZ_;

    // Homing settings
    QDoubleSpinBox* homingSpeedSpin_;
    QDoubleSpinBox* homingPulloffSpin_;

    // Safety settings
    QDoubleSpinBox* safeZHeightSpin_;
    QCheckBox* raiseZBeforeXYCheck_;

    // Calibration
    QPushButton* homeAllBtn_;
    QPushButton* homeXYBtn_;
    QPushButton* homeZBtn_;
    QDoubleSpinBox* jogDistanceSpin_;
    QPushButton* jogXPlusBtn_;
    QPushButton* jogXMinusBtn_;
    QPushButton* jogYPlusBtn_;
    QPushButton* jogYMinusBtn_;
    QPushButton* jogZPlusBtn_;
    QPushButton* jogZMinusBtn_;
    QLabel* positionLabel_;
};
