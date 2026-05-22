#include "histogram_widget.h"
#include <QPainter>
#include <QPainterPath>
#include <algorithm>

HistogramWidget::HistogramWidget(QWidget* parent) : QWidget(parent) {
    setMinimumHeight(60);
    setMaximumHeight(80);
    setStyleSheet("background-color: #0d1117;");
}

void HistogramWidget::updateFrame(const cv::Mat& bgrFrame) {
    if (bgrFrame.empty()) return;

    std::vector<cv::Mat> ch;
    cv::split(bgrFrame, ch);  // ch[0]=B, ch[1]=G, ch[2]=R

    const int N = 256;
    float range[] = {0.0f, 256.0f};
    const float* hr = {range};

    cv::Mat hR, hG, hB;
    cv::calcHist(&ch[2], 1, nullptr, cv::Mat(), hR, 1, &N, &hr);
    cv::calcHist(&ch[1], 1, nullptr, cv::Mat(), hG, 1, &N, &hr);
    cv::calcHist(&ch[0], 1, nullptr, cv::Mat(), hB, 1, &N, &hr);

    // Zero bin 0 so dark background spike doesn't dominate
    hR.at<float>(0) = 0;
    hG.at<float>(0) = 0;
    hB.at<float>(0) = 0;

    double maxR, maxG, maxB;
    cv::minMaxLoc(hR, nullptr, &maxR);
    cv::minMaxLoc(hG, nullptr, &maxG);
    cv::minMaxLoc(hB, nullptr, &maxB);
    histMax_ = std::max({(float)maxR, (float)maxG, (float)maxB, 1.0f});

    histR_.resize(N); histG_.resize(N); histB_.resize(N);
    for (int i = 0; i < N; ++i) {
        histR_[i] = hR.at<float>(i);
        histG_[i] = hG.at<float>(i);
        histB_[i] = hB.at<float>(i);
    }

    update();
}

void HistogramWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(13, 17, 23));

    if (histR_.empty()) {
        p.setPen(QColor(60, 60, 60));
        p.drawText(rect(), Qt::AlignCenter, "No frame");
        return;
    }

    const int W = width();
    const int H = height() - 2;
    const int N = 256;

    auto drawChannel = [&](const std::vector<float>& hist, QColor color) {
        QPainterPath path;
        path.moveTo(0, H);
        for (int i = 0; i < N; ++i) {
            float x = (float)i / (N - 1) * W;
            float y = H - (hist[i] / histMax_) * (H - 4);
            path.lineTo(x, y);
        }
        path.lineTo(W, H);
        path.closeSubpath();

        QColor fill = color;
        fill.setAlpha(55);
        p.fillPath(path, fill);

        color.setAlpha(190);
        p.setPen(QPen(color, 1));
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
    };

    drawChannel(histB_, QColor(70, 110, 255));
    drawChannel(histG_, QColor(70, 200, 70));
    drawChannel(histR_, QColor(220, 55, 55));
}
