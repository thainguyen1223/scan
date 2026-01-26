#pragma once

#include <QGraphicsView>
#include <QGraphicsScene>
#include <opencv2/opencv.hpp>

class ImageViewer : public QGraphicsView {
    Q_OBJECT

public:
    explicit ImageViewer(QWidget* parent = nullptr);

    void setImage(const cv::Mat& image);
    void setImage(const QImage& image);
    void clear();

    double getZoom() const { return zoom_; }

public slots:
    void zoomIn();
    void zoomOut();
    void fitToWindow();
    void resetZoom();

protected:
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    QGraphicsScene* scene_;
    QGraphicsPixmapItem* pixmapItem_ = nullptr;
    double zoom_ = 1.0;
    bool panning_ = false;
    QPoint lastMousePos_;
};
