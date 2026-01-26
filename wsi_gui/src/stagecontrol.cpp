#include "stagecontrol.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QGroupBox>

StageControl::StageControl(QWidget* parent) : QWidget(parent) {
    setupUI();
}

void StageControl::setupUI() {
    auto* layout = new QVBoxLayout(this);

    // Manual control
    auto* manualGroup = new QGroupBox("Manual Control");
    auto* manualLayout = new QVBoxLayout(manualGroup);

    // Direction buttons
    auto* dirGrid = new QGridLayout();
    upBtn_ = new QPushButton("Up");
    downBtn_ = new QPushButton("Down");
    leftBtn_ = new QPushButton("Left");
    rightBtn_ = new QPushButton("Right");

    dirGrid->addWidget(upBtn_, 0, 1);
    dirGrid->addWidget(leftBtn_, 1, 0);
    dirGrid->addWidget(rightBtn_, 1, 2);
    dirGrid->addWidget(downBtn_, 2, 1);
    manualLayout->addLayout(dirGrid);

    // Step size
    auto* stepRow = new QHBoxLayout();
    stepRow->addWidget(new QLabel("Step (mm):"));
    stepSize_ = new QDoubleSpinBox();
    stepSize_->setRange(0.01, 10.0);
    stepSize_->setValue(1.0);
    stepSize_->setDecimals(2);
    stepRow->addWidget(stepSize_);
    manualLayout->addLayout(stepRow);

    layout->addWidget(manualGroup);

    // Go To position
    auto* gotoGroup = new QGroupBox("Go To Position");
    auto* gotoLayout = new QVBoxLayout(gotoGroup);

    auto* xRow = new QHBoxLayout();
    xRow->addWidget(new QLabel("X (mm):"));
    gotoX_ = new QDoubleSpinBox();
    gotoX_->setRange(-100, 100);
    xRow->addWidget(gotoX_);
    gotoLayout->addLayout(xRow);

    auto* yRow = new QHBoxLayout();
    yRow->addWidget(new QLabel("Y (mm):"));
    gotoY_ = new QDoubleSpinBox();
    gotoY_->setRange(-100, 100);
    yRow->addWidget(gotoY_);
    gotoLayout->addLayout(yRow);

    auto* gotoBtn = new QPushButton("Go");
    gotoLayout->addWidget(gotoBtn);

    layout->addWidget(gotoGroup);

    // Current position
    auto* posGroup = new QGroupBox("Current Position");
    auto* posLayout = new QVBoxLayout(posGroup);
    positionLabel_ = new QLabel("X: 0.00 mm, Y: 0.00 mm");
    posLayout->addWidget(positionLabel_);

    auto* originBtn = new QPushButton("Set Origin");
    posLayout->addWidget(originBtn);

    layout->addWidget(posGroup);

    layout->addStretch();

    // Connections
    connect(upBtn_, &QPushButton::clicked, this, &StageControl::onMoveUp);
    connect(downBtn_, &QPushButton::clicked, this, &StageControl::onMoveDown);
    connect(leftBtn_, &QPushButton::clicked, this, &StageControl::onMoveLeft);
    connect(rightBtn_, &QPushButton::clicked, this, &StageControl::onMoveRight);
    connect(gotoBtn, &QPushButton::clicked, this, &StageControl::onGoTo);
    connect(originBtn, &QPushButton::clicked, this, &StageControl::onSetOrigin);
}

void StageControl::setPosition(double x, double y) {
    currentX_ = x;
    currentY_ = y;
    updatePositionDisplay();
}

void StageControl::updatePositionDisplay() {
    positionLabel_->setText(QString("X: %1 mm, Y: %2 mm")
        .arg(currentX_, 0, 'f', 2)
        .arg(currentY_, 0, 'f', 2));
}

void StageControl::onMoveUp() {
    double step = stepSize_->value();
    currentY_ += step;
    updatePositionDisplay();
    emit moveRequested(0, step);
    emit positionChanged(currentX_, currentY_);
}

void StageControl::onMoveDown() {
    double step = stepSize_->value();
    currentY_ -= step;
    updatePositionDisplay();
    emit moveRequested(0, -step);
    emit positionChanged(currentX_, currentY_);
}

void StageControl::onMoveLeft() {
    double step = stepSize_->value();
    currentX_ -= step;
    updatePositionDisplay();
    emit moveRequested(-step, 0);
    emit positionChanged(currentX_, currentY_);
}

void StageControl::onMoveRight() {
    double step = stepSize_->value();
    currentX_ += step;
    updatePositionDisplay();
    emit moveRequested(step, 0);
    emit positionChanged(currentX_, currentY_);
}

void StageControl::onGoTo() {
    currentX_ = gotoX_->value();
    currentY_ = gotoY_->value();
    updatePositionDisplay();
    emit positionChanged(currentX_, currentY_);
}

void StageControl::onSetOrigin() {
    currentX_ = 0;
    currentY_ = 0;
    updatePositionDisplay();
    emit positionChanged(currentX_, currentY_);
}
