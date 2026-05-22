#pragma once
#include <QWidget>
#include <opencv2/opencv.hpp>
#include <vector>

class HistogramWidget : public QWidget {
    Q_OBJECT
public:
    explicit HistogramWidget(QWidget* parent = nullptr);
    void updateFrame(const cv::Mat& bgrFrame);
    QSize sizeHint() const override { return QSize(320, 72); }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::vector<float> histR_, histG_, histB_;
    float histMax_ = 1.0f;
};
