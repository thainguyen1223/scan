#include "stage_settings_dialog.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QGridLayout>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QMessageBox>
#include <QSerialPortInfo>
#include <grbl_stage.h>

StageSettingsDialog::StageSettingsDialog(QWidget* parent)
    : QDialog(parent) {
    setWindowTitle("DIY Stage Settings");
    setMinimumSize(500, 600);
    setupUI();
}

void StageSettingsDialog::setupUI() {
    auto* mainLayout = new QVBoxLayout(this);

    tabWidget_ = new QTabWidget;
    mainLayout->addWidget(tabWidget_);

    // Create tabs
    auto* connectionTab = new QWidget;
    auto* motorTab = new QWidget;
    auto* axisXTab = new QWidget;
    auto* axisYTab = new QWidget;
    auto* axisZTab = new QWidget;
    auto* calibrationTab = new QWidget;

    tabWidget_->addTab(connectionTab, "Connection");
    tabWidget_->addTab(motorTab, "Motors");
    tabWidget_->addTab(axisXTab, "Axis X");
    tabWidget_->addTab(axisYTab, "Axis Y");
    tabWidget_->addTab(axisZTab, "Axis Z");
    tabWidget_->addTab(calibrationTab, "Calibration");

    createConnectionTab();
    createMotorTab();
    createAxisTab("X", axisXTab);
    createAxisTab("Y", axisYTab);
    createAxisTab("Z", axisZTab);
    createCalibrationTab();

    // Dialog buttons
    auto* buttonBox = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel |
        QDialogButtonBox::Save | QDialogButtonBox::Open);

    connect(buttonBox, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttonBox->button(QDialogButtonBox::Save), &QPushButton::clicked,
            this, &StageSettingsDialog::onSaveConfig);
    connect(buttonBox->button(QDialogButtonBox::Open), &QPushButton::clicked,
            this, &StageSettingsDialog::onLoadConfig);

    mainLayout->addWidget(buttonBox);
}

void StageSettingsDialog::createConnectionTab() {
    auto* tab = tabWidget_->widget(0);
    auto* layout = new QFormLayout(tab);

    // Serial port selection
    portCombo_ = new QComboBox;
    portCombo_->setEditable(true);

    // Populate with available ports
    for (const auto& info : QSerialPortInfo::availablePorts()) {
        portCombo_->addItem(info.portName() + " - " + info.description(),
                           info.portName());
    }

    layout->addRow("Serial Port:", portCombo_);

    // Baud rate
    baudRateCombo_ = new QComboBox;
    baudRateCombo_->addItem("115200", 115200);
    baudRateCombo_->addItem("57600", 57600);
    baudRateCombo_->addItem("38400", 38400);
    baudRateCombo_->addItem("19200", 19200);
    baudRateCombo_->addItem("9600", 9600);
    layout->addRow("Baud Rate:", baudRateCombo_);

    // Test connection button
    auto* testLayout = new QHBoxLayout;
    testConnectionBtn_ = new QPushButton("Test Connection");
    connectionStatus_ = new QLabel("Not connected");
    connectionStatus_->setStyleSheet("color: gray;");
    testLayout->addWidget(testConnectionBtn_);
    testLayout->addWidget(connectionStatus_);
    testLayout->addStretch();
    layout->addRow("", testLayout);

    connect(testConnectionBtn_, &QPushButton::clicked,
            this, &StageSettingsDialog::onTestConnection);

    // Info text
    auto* infoLabel = new QLabel(
        "<b>GRBL Connection Setup:</b><br>"
        "1. Connect Arduino to USB<br>"
        "2. Select the correct COM port<br>"
        "3. Set baud rate to 115200 (GRBL default)<br>"
        "4. Click 'Test Connection' to verify<br><br>"
        "<i>Note: Make sure GRBL firmware is flashed on Arduino</i>"
    );
    infoLabel->setWordWrap(true);
    layout->addRow(infoLabel);
}

void StageSettingsDialog::createMotorTab() {
    auto* tab = tabWidget_->widget(1);
    auto* layout = new QFormLayout(tab);

    // Preset selection
    presetCombo_ = new QComboBox;
    presetCombo_->addItem("Custom", 0);
    presetCombo_->addItem("NEMA 17 + T8 Lead Screw (Recommended)", 1);
    presetCombo_->addItem("High Precision (16 microstep)", 2);
    presetCombo_->addItem("Belt Drive (GT2)", 3);
    layout->addRow("Preset:", presetCombo_);

    connect(presetCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &StageSettingsDialog::onPresetChanged);

    // Steps per revolution
    stepsPerRevSpin_ = new QSpinBox;
    stepsPerRevSpin_->setRange(1, 10000);
    stepsPerRevSpin_->setValue(200);
    layout->addRow("Steps/Revolution:", stepsPerRevSpin_);

    // Microsteps
    microstepCombo_ = new QComboBox;
    microstepCombo_->addItem("1 (Full step)", 1);
    microstepCombo_->addItem("2 (Half step)", 2);
    microstepCombo_->addItem("4 (Quarter step)", 4);
    microstepCombo_->addItem("8 (1/8 step)", 8);
    microstepCombo_->addItem("16 (1/16 step)", 16);
    microstepCombo_->addItem("32 (1/32 step)", 32);
    microstepCombo_->setCurrentIndex(3);  // Default 8
    layout->addRow("Microstepping:", microstepCombo_);

    // Lead screw pitch
    leadScrewPitchSpin_ = new QDoubleSpinBox;
    leadScrewPitchSpin_->setRange(0.1, 100.0);
    leadScrewPitchSpin_->setValue(2.0);
    leadScrewPitchSpin_->setSuffix(" mm");
    leadScrewPitchSpin_->setDecimals(2);
    layout->addRow("Lead Screw Pitch:", leadScrewPitchSpin_);

    // Calculated steps per mm
    calculatedStepsPerMmLabel_ = new QLabel("800 steps/mm");
    calculatedStepsPerMmLabel_->setStyleSheet("font-weight: bold; color: blue;");
    layout->addRow("Calculated Steps/mm:", calculatedStepsPerMmLabel_);

    // Connect signals for recalculation
    connect(stepsPerRevSpin_, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &StageSettingsDialog::updateCalculatedValues);
    connect(microstepCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &StageSettingsDialog::updateCalculatedValues);
    connect(leadScrewPitchSpin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
            this, &StageSettingsDialog::updateCalculatedValues);

    // Homing settings
    layout->addRow(new QLabel("<b>Homing Settings</b>"));

    homingSpeedSpin_ = new QDoubleSpinBox;
    homingSpeedSpin_->setRange(10, 5000);
    homingSpeedSpin_->setValue(500);
    homingSpeedSpin_->setSuffix(" mm/min");
    layout->addRow("Homing Speed:", homingSpeedSpin_);

    homingPulloffSpin_ = new QDoubleSpinBox;
    homingPulloffSpin_->setRange(0.1, 10.0);
    homingPulloffSpin_->setValue(1.0);
    homingPulloffSpin_->setSuffix(" mm");
    layout->addRow("Homing Pulloff:", homingPulloffSpin_);

    // Safety settings
    layout->addRow(new QLabel("<b>Safety Settings</b>"));

    safeZHeightSpin_ = new QDoubleSpinBox;
    safeZHeightSpin_->setRange(0, 50);
    safeZHeightSpin_->setValue(5.0);
    safeZHeightSpin_->setSuffix(" mm");
    layout->addRow("Safe Z Height:", safeZHeightSpin_);

    raiseZBeforeXYCheck_ = new QCheckBox("Raise Z before XY moves");
    raiseZBeforeXYCheck_->setChecked(true);
    layout->addRow("", raiseZBeforeXYCheck_);
}

void StageSettingsDialog::createAxisTab(const QString& name, QWidget* tab) {
    auto* layout = new QFormLayout(tab);

    AxisWidgets* widgets;
    if (name == "X") widgets = &axisX_;
    else if (name == "Y") widgets = &axisY_;
    else widgets = &axisZ_;

    // Steps per mm override
    widgets->stepsPerMm = new QDoubleSpinBox;
    widgets->stepsPerMm->setRange(1, 100000);
    widgets->stepsPerMm->setValue(800);
    widgets->stepsPerMm->setDecimals(1);
    layout->addRow("Steps/mm:", widgets->stepsPerMm);

    // Max speed
    widgets->maxSpeed = new QDoubleSpinBox;
    widgets->maxSpeed->setRange(10, 10000);
    widgets->maxSpeed->setValue(name == "Z" ? 500 : 2000);
    widgets->maxSpeed->setSuffix(" mm/min");
    layout->addRow("Max Speed:", widgets->maxSpeed);

    // Acceleration
    widgets->acceleration = new QDoubleSpinBox;
    widgets->acceleration->setRange(1, 1000);
    widgets->acceleration->setValue(name == "Z" ? 50 : 100);
    widgets->acceleration->setSuffix(" mm/s^2");
    layout->addRow("Acceleration:", widgets->acceleration);

    // Travel
    widgets->travel = new QDoubleSpinBox;
    widgets->travel->setRange(1, 500);
    if (name == "X") widgets->travel->setValue(75);
    else if (name == "Y") widgets->travel->setValue(50);
    else widgets->travel->setValue(10);
    widgets->travel->setSuffix(" mm");
    layout->addRow("Max Travel:", widgets->travel);

    // Inverted
    widgets->inverted = new QCheckBox("Invert axis direction");
    layout->addRow("", widgets->inverted);

    // Has endstop
    widgets->hasEndstop = new QCheckBox("Has limit switch");
    widgets->hasEndstop->setChecked(true);
    layout->addRow("", widgets->hasEndstop);

    // Info for Z axis
    if (name == "Z") {
        auto* infoLabel = new QLabel(
            "<i>Z axis is used for focus control.<br>"
            "Use slower speeds for precise focusing.</i>"
        );
        infoLabel->setWordWrap(true);
        layout->addRow(infoLabel);
    }
}

void StageSettingsDialog::createCalibrationTab() {
    auto* tab = tabWidget_->widget(5);
    auto* layout = new QVBoxLayout(tab);

    // Homing group
    auto* homeGroup = new QGroupBox("Homing");
    auto* homeLayout = new QHBoxLayout(homeGroup);

    homeAllBtn_ = new QPushButton("Home All");
    homeXYBtn_ = new QPushButton("Home XY");
    homeZBtn_ = new QPushButton("Home Z");
    homeLayout->addWidget(homeAllBtn_);
    homeLayout->addWidget(homeXYBtn_);
    homeLayout->addWidget(homeZBtn_);
    layout->addWidget(homeGroup);

    // Jog group
    auto* jogGroup = new QGroupBox("Jog Control");
    auto* jogLayout = new QGridLayout(jogGroup);

    jogDistanceSpin_ = new QDoubleSpinBox;
    jogDistanceSpin_->setRange(0.01, 50);
    jogDistanceSpin_->setValue(1.0);
    jogDistanceSpin_->setSuffix(" mm");
    jogLayout->addWidget(new QLabel("Step Size:"), 0, 0);
    jogLayout->addWidget(jogDistanceSpin_, 0, 1, 1, 2);

    // XY jog buttons in cross pattern
    jogYPlusBtn_ = new QPushButton("Y+");
    jogYMinusBtn_ = new QPushButton("Y-");
    jogXPlusBtn_ = new QPushButton("X+");
    jogXMinusBtn_ = new QPushButton("X-");

    jogLayout->addWidget(jogYPlusBtn_, 1, 1);
    jogLayout->addWidget(jogXMinusBtn_, 2, 0);
    jogLayout->addWidget(jogXPlusBtn_, 2, 2);
    jogLayout->addWidget(jogYMinusBtn_, 3, 1);

    // Z jog buttons
    jogZPlusBtn_ = new QPushButton("Z+");
    jogZMinusBtn_ = new QPushButton("Z-");
    jogLayout->addWidget(jogZPlusBtn_, 1, 4);
    jogLayout->addWidget(jogZMinusBtn_, 3, 4);
    jogLayout->addWidget(new QLabel("Focus"), 2, 4);

    layout->addWidget(jogGroup);

    // Position display
    auto* posGroup = new QGroupBox("Current Position");
    auto* posLayout = new QVBoxLayout(posGroup);
    positionLabel_ = new QLabel("X: 0.000  Y: 0.000  Z: 0.000 mm");
    positionLabel_->setStyleSheet("font-family: monospace; font-size: 14px;");
    posLayout->addWidget(positionLabel_);
    layout->addWidget(posGroup);

    layout->addStretch();
}

void StageSettingsDialog::onPresetChanged(int index) {
    wsi::StageHardwareConfig config;

    switch (index) {
        case 1:
            config = wsi::StagePresets::nema17_T8();
            break;
        case 2:
            config = wsi::StagePresets::highPrecision();
            break;
        case 3:
            config = wsi::StagePresets::beltDrive_GT2();
            break;
        default:
            return;  // Custom - don't change
    }

    setConfig(config);
}

void StageSettingsDialog::onTestConnection() {
    QString port = portCombo_->currentData().toString();
    if (port.isEmpty()) {
        port = portCombo_->currentText().split(" ").first();
    }

    int baudRate = baudRateCombo_->currentData().toInt();

    connectionStatus_->setText("Connecting...");
    connectionStatus_->setStyleSheet("color: orange;");
    testConnectionBtn_->setEnabled(false);

    // Try to connect
    wsi::GrblStage stage(port.toStdString(), baudRate);
    if (stage.initialize()) {
        connectionStatus_->setText("Connected! " + QString::fromStdString(stage.getInfo()));
        connectionStatus_->setStyleSheet("color: green;");
        stage.disconnect();
    } else {
        connectionStatus_->setText("Failed: " + QString::fromStdString(stage.getLastError()));
        connectionStatus_->setStyleSheet("color: red;");
    }

    testConnectionBtn_->setEnabled(true);
}

void StageSettingsDialog::onSaveConfig() {
    QString path = QFileDialog::getSaveFileName(this,
        "Save Stage Configuration", "", "JSON Files (*.json)");

    if (!path.isEmpty()) {
        auto config = getConfig();
        if (wsi::saveStageConfig(config, path.toStdString())) {
            QMessageBox::information(this, "Saved",
                "Stage configuration saved successfully.");
        } else {
            QMessageBox::warning(this, "Error",
                "Failed to save configuration.");
        }
    }
}

void StageSettingsDialog::onLoadConfig() {
    QString path = QFileDialog::getOpenFileName(this,
        "Load Stage Configuration", "", "JSON Files (*.json)");

    if (!path.isEmpty()) {
        wsi::StageHardwareConfig config;
        if (wsi::loadStageConfig(config, path.toStdString())) {
            setConfig(config);
            presetCombo_->setCurrentIndex(0);  // Set to custom
        } else {
            QMessageBox::warning(this, "Error",
                "Failed to load configuration.");
        }
    }
}

void StageSettingsDialog::updateCalculatedValues() {
    int stepsPerRev = stepsPerRevSpin_->value();
    int microsteps = microstepCombo_->currentData().toInt();
    double pitch = leadScrewPitchSpin_->value();

    double stepsPerMm = (stepsPerRev * microsteps) / pitch;
    calculatedStepsPerMmLabel_->setText(QString::number(stepsPerMm, 'f', 1) + " steps/mm");
}

void StageSettingsDialog::setConfig(const wsi::StageHardwareConfig& config) {
    // Connection
    portCombo_->setCurrentText(QString::fromStdString(config.serialPort));
    int baudIdx = baudRateCombo_->findData(config.baudRate);
    if (baudIdx >= 0) baudRateCombo_->setCurrentIndex(baudIdx);

    // Motor settings
    stepsPerRevSpin_->setValue(config.stepsPerRevolution);
    int msIdx = microstepCombo_->findData(config.microsteps);
    if (msIdx >= 0) microstepCombo_->setCurrentIndex(msIdx);
    leadScrewPitchSpin_->setValue(config.leadScrewPitch);

    // Axis X
    axisX_.stepsPerMm->setValue(config.axisX.stepsPerMm);
    axisX_.maxSpeed->setValue(config.axisX.maxSpeed);
    axisX_.acceleration->setValue(config.axisX.acceleration);
    axisX_.travel->setValue(config.axisX.travel);
    axisX_.inverted->setChecked(config.axisX.inverted);
    axisX_.hasEndstop->setChecked(config.axisX.hasEndstop);

    // Axis Y
    axisY_.stepsPerMm->setValue(config.axisY.stepsPerMm);
    axisY_.maxSpeed->setValue(config.axisY.maxSpeed);
    axisY_.acceleration->setValue(config.axisY.acceleration);
    axisY_.travel->setValue(config.axisY.travel);
    axisY_.inverted->setChecked(config.axisY.inverted);
    axisY_.hasEndstop->setChecked(config.axisY.hasEndstop);

    // Axis Z
    axisZ_.stepsPerMm->setValue(config.axisZ.stepsPerMm);
    axisZ_.maxSpeed->setValue(config.axisZ.maxSpeed);
    axisZ_.acceleration->setValue(config.axisZ.acceleration);
    axisZ_.travel->setValue(config.axisZ.travel);
    axisZ_.inverted->setChecked(config.axisZ.inverted);
    axisZ_.hasEndstop->setChecked(config.axisZ.hasEndstop);

    // Homing
    homingSpeedSpin_->setValue(config.homingSpeed);
    homingPulloffSpin_->setValue(config.homingPulloff);

    // Safety
    safeZHeightSpin_->setValue(config.safeZHeight);
    raiseZBeforeXYCheck_->setChecked(config.raiseZBeforeXYMove);

    updateCalculatedValues();
}

wsi::StageHardwareConfig StageSettingsDialog::getConfig() const {
    wsi::StageHardwareConfig config;

    // Connection
    QString port = portCombo_->currentData().toString();
    if (port.isEmpty()) {
        port = portCombo_->currentText().split(" ").first();
    }
    config.serialPort = port.toStdString();
    config.baudRate = baudRateCombo_->currentData().toInt();

    // Motor settings
    config.stepsPerRevolution = stepsPerRevSpin_->value();
    config.microsteps = microstepCombo_->currentData().toInt();
    config.leadScrewPitch = leadScrewPitchSpin_->value();

    // Axis X
    config.axisX.stepsPerMm = axisX_.stepsPerMm->value();
    config.axisX.maxSpeed = axisX_.maxSpeed->value();
    config.axisX.acceleration = axisX_.acceleration->value();
    config.axisX.travel = axisX_.travel->value();
    config.axisX.inverted = axisX_.inverted->isChecked();
    config.axisX.hasEndstop = axisX_.hasEndstop->isChecked();

    // Axis Y
    config.axisY.stepsPerMm = axisY_.stepsPerMm->value();
    config.axisY.maxSpeed = axisY_.maxSpeed->value();
    config.axisY.acceleration = axisY_.acceleration->value();
    config.axisY.travel = axisY_.travel->value();
    config.axisY.inverted = axisY_.inverted->isChecked();
    config.axisY.hasEndstop = axisY_.hasEndstop->isChecked();

    // Axis Z
    config.axisZ.stepsPerMm = axisZ_.stepsPerMm->value();
    config.axisZ.maxSpeed = axisZ_.maxSpeed->value();
    config.axisZ.acceleration = axisZ_.acceleration->value();
    config.axisZ.travel = axisZ_.travel->value();
    config.axisZ.inverted = axisZ_.inverted->isChecked();
    config.axisZ.hasEndstop = axisZ_.hasEndstop->isChecked();

    // Homing
    config.homingSpeed = homingSpeedSpin_->value();
    config.homingPulloff = homingPulloffSpin_->value();

    // Safety
    config.safeZHeight = safeZHeightSpin_->value();
    config.raiseZBeforeXYMove = raiseZBeforeXYCheck_->isChecked();

    return config;
}
