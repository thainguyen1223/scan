#pragma once

#include <QWidget>
#include <QPushButton>
#include <QDoubleSpinBox>
#include <QLabel>

class StageControl : public QWidget {
    Q_OBJECT

public:
    explicit StageControl(QWidget* parent = nullptr);

    double getX() const { return currentX_; }
    double getY() const { return currentY_; }
    void setPosition(double x, double y);

signals:
    void positionChanged(double x, double y);
    void moveRequested(double dx, double dy);

private slots:
    void onMoveUp();
    void onMoveDown();
    void onMoveLeft();
    void onMoveRight();
    void onGoTo();
    void onSetOrigin();

private:
    void setupUI();
    void updatePositionDisplay();

    // UI elements
    QPushButton* upBtn_;
    QPushButton* downBtn_;
    QPushButton* leftBtn_;
    QPushButton* rightBtn_;
    QDoubleSpinBox* stepSize_;
    QDoubleSpinBox* gotoX_;
    QDoubleSpinBox* gotoY_;
    QLabel* positionLabel_;

    // State
    double currentX_ = 0.0;
    double currentY_ = 0.0;
};
