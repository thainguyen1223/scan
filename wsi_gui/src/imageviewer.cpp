#include "imageviewer.h"
#include <QWheelEvent>
#include <QMouseEvent>
#include <QScrollBar>
#include <QGraphicsPixmapItem>

ImageViewer::ImageViewer(QWidget* parent) : QGraphicsView(parent) {
    scene_ = new QGraphicsScene(this);
    setScene(scene_);

    setRenderHint(QPainter::Antialiasing);
    setRenderHint(QPainter::SmoothPixmapTransform);
    setDragMode(QGraphicsView::ScrollHandDrag);
    setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);

    setBackgroundBrush(QBrush(QColor(30, 30, 30)));
}

void ImageViewer::setImage(const cv::Mat& image) {
    if (image.empty()) return;

    // Convert OpenCV Mat to QImage
    QImage qimg;
    if (image.type() == CV_8UC3) {
        cv::Mat rgb;
        cv::cvtColor(image, rgb, cv::COLOR_BGR2RGB);
        qimg = QImage(rgb.data, rgb.cols, rgb.rows, rgb.step, QImage::Format_RGB888).copy();
    } else if (image.type() == CV_8UC1) {
        qimg = QImage(image.data, image.cols, image.rows, image.step, QImage::Format_Grayscale8).copy();
    } else {
        return;
    }

    scene_->clear();
    pixmapItem_ = scene_->addPixmap(QPixmap::fromImage(qimg));
    scene_->setSceneRect(pixmapItem_->boundingRect());

    fitToWindow();
}

void ImageViewer::setImage(const QImage& qimg) {
    if (qimg.isNull()) return;

    scene_->clear();
    pixmapItem_ = scene_->addPixmap(QPixmap::fromImage(qimg));
    scene_->setSceneRect(pixmapItem_->boundingRect());

    // Don't call fitToWindow on every update during scanning to preserve user's view
}

void ImageViewer::clear() {
    scene_->clear();
    pixmapItem_ = nullptr;
}

void ImageViewer::zoomIn() {
    zoom_ *= 1.25;
    setTransform(QTransform::fromScale(zoom_, zoom_));
}

void ImageViewer::zoomOut() {
    zoom_ /= 1.25;
    setTransform(QTransform::fromScale(zoom_, zoom_));
}

void ImageViewer::fitToWindow() {
    if (!pixmapItem_) return;

    fitInView(scene_->sceneRect(), Qt::KeepAspectRatio);
    zoom_ = transform().m11();
}

void ImageViewer::resetZoom() {
    zoom_ = 1.0;
    setTransform(QTransform());
}

void ImageViewer::wheelEvent(QWheelEvent* event) {
    if (event->modifiers() & Qt::ControlModifier) {
        double factor = event->angleDelta().y() > 0 ? 1.15 : 1.0 / 1.15;
        zoom_ *= factor;
        scale(factor, factor);
        event->accept();
    } else {
        QGraphicsView::wheelEvent(event);
    }
}

void ImageViewer::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::MiddleButton) {
        panning_ = true;
        lastMousePos_ = event->pos();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
    } else {
        QGraphicsView::mousePressEvent(event);
    }
}

void ImageViewer::mouseMoveEvent(QMouseEvent* event) {
    if (panning_) {
        QPoint delta = event->pos() - lastMousePos_;
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta.x());
        verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
        lastMousePos_ = event->pos();
        event->accept();
    } else {
        QGraphicsView::mouseMoveEvent(event);
    }
}

void ImageViewer::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::MiddleButton) {
        panning_ = false;
        setCursor(Qt::ArrowCursor);
        event->accept();
    } else {
        QGraphicsView::mouseReleaseEvent(event);
    }
}
