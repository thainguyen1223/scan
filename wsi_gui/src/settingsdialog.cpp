#include "settingsdialog.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QTabWidget>
#include <QGroupBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QSpinBox>
#include <QPushButton>
#include <QSettings>

SettingsDialog::SettingsDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle("Settings");
    setMinimumSize(500, 400);
    setupUI();
    loadSettings();
}

void SettingsDialog::setupUI() {
    auto* layout = new QVBoxLayout(this);

    auto* tabs = new QTabWidget();

    // Camera tab
    auto* cameraTab = new QWidget();
    auto* cameraLayout = new QVBoxLayout(cameraTab);
    auto* cameraGroup = new QGroupBox("Default Camera Settings");
    auto* cameraForm = new QFormLayout(cameraGroup);
    cameraForm->addRow("Default Resolution:", new QLineEdit("1920x1080"));
    cameraForm->addRow("Default FPS:", new QSpinBox());
    cameraLayout->addWidget(cameraGroup);
    cameraLayout->addStretch();
    tabs->addTab(cameraTab, "Camera");

    // Cloud tab
    auto* cloudTab = new QWidget();
    auto* cloudLayout = new QVBoxLayout(cloudTab);
    auto* s3Group = new QGroupBox("AWS S3 Settings");
    auto* s3Form = new QFormLayout(s3Group);
    s3Form->addRow("Bucket:", new QLineEdit());
    s3Form->addRow("Region:", new QLineEdit("us-east-1"));
    s3Form->addRow("Access Key:", new QLineEdit());
    s3Form->addRow("Secret Key:", new QLineEdit());
    cloudLayout->addWidget(s3Group);
    cloudLayout->addStretch();
    tabs->addTab(cloudTab, "Cloud");

    // Processing tab
    auto* procTab = new QWidget();
    auto* procLayout = new QVBoxLayout(procTab);
    auto* procGroup = new QGroupBox("Processing Settings");
    auto* procForm = new QFormLayout(procGroup);
    auto* overlap = new QSpinBox();
    overlap->setRange(5, 50);
    overlap->setValue(20);
    procForm->addRow("Default Overlap (%):", overlap);
    procLayout->addWidget(procGroup);
    procLayout->addStretch();
    tabs->addTab(procTab, "Processing");

    layout->addWidget(tabs);

    // Buttons
    auto* btnRow = new QHBoxLayout();
    auto* cancelBtn = new QPushButton("Cancel");
    auto* okBtn = new QPushButton("OK");
    okBtn->setDefault(true);
    btnRow->addStretch();
    btnRow->addWidget(cancelBtn);
    btnRow->addWidget(okBtn);
    layout->addLayout(btnRow);

    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
    connect(okBtn, &QPushButton::clicked, [this]() {
        saveSettings();
        accept();
    });
}

void SettingsDialog::loadSettings() {
    QSettings settings("ABT Scanner", "WSI Scanner");
    // Load settings...
}

void SettingsDialog::saveSettings() {
    QSettings settings("ABT Scanner", "WSI Scanner");
    // Save settings...
}
