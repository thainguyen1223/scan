#include "scanningcanvas.h"
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>
#include <QMouseEvent>
#include <QResizeEvent>
#include <cmath>

ScanningCanvas::ScanningCanvas(QWidget* parent)
    : QWidget(parent)
{
    setMinimumSize(400, 300);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);

    // Dark background
    setAutoFillBackground(true);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, QColor(30, 30, 30));
    setPalette(pal);

    // Setup update throttling timer for smooth 30fps updates
    updateTimer_ = new QTimer(this);
    updateTimer_->setInterval(1000 / targetFps_);  // ~33ms for 30fps
    connect(updateTimer_, &QTimer::timeout, this, [this]() {
        if (updatePending_) {
            updatePending_ = false;
            QWidget::update();
        }
    });
    updateTimer_->start();
}

void ScanningCanvas::clear() {
    background_ = QImage();
    liveFrame_ = QImage();
    scanPath_.clear();
    currentPos_ = QPointF(0, 0);
    liveFramePos_ = QPointF(0, 0);
    cachedMinimapBg_ = QImage();
    minimapDirty_ = true;
    scheduleUpdate();
}

void ScanningCanvas::scheduleUpdate() {
    // Throttled update - marks pending and lets timer handle actual repaint
    updatePending_ = true;
}

void ScanningCanvas::setBackground(const QImage& image, bool autoFit) {
    bool wasEmpty = background_.isNull();
    background_ = image;
    minimapDirty_ = true;  // Invalidate minimap cache

    // Auto-fit view when first background is set or when requested
    if (autoFit || (wasEmpty && !background_.isNull())) {
        fitToWindow();
    }

    scheduleUpdate();
}

void ScanningCanvas::setLiveFrame(const QImage& frame, const QPointF& position) {
    liveFrame_ = frame;
    liveFramePos_ = position;

    // Add to scan path if moved significantly (reduced frequency for performance)
    if (scanPath_.isEmpty() ||
        QLineF(scanPath_.last(), position).length() > 20) {  // Increased threshold
        scanPath_.append(position);
        // Keep path reasonable size for performance
        if (scanPath_.size() > 500) {  // Reduced max path length
            scanPath_.removeFirst();
        }
    }

    scheduleUpdate();
}

void ScanningCanvas::setCurrentPosition(const QPointF& pos) {
    currentPos_ = pos;
    scheduleUpdate();
}

void ScanningCanvas::setGridVisible(bool visible) {
    showGrid_ = visible;
    scheduleUpdate();
}

void ScanningCanvas::setMinimapVisible(bool visible) {
    showMinimap_ = visible;
    scheduleUpdate();
}

void ScanningCanvas::setTileSize(int width, int height) {
    tileWidth_ = width;
    tileHeight_ = height;
    scheduleUpdate();
}

QPointF ScanningCanvas::worldToScreen(const QPointF& world) const {
    return QPointF(
        (world.x() + pan_.x()) * zoom_ + width() / 2.0,
        (world.y() + pan_.y()) * zoom_ + height() / 2.0
    );
}

QPointF ScanningCanvas::screenToWorld(const QPointF& screen) const {
    return QPointF(
        (screen.x() - width() / 2.0) / zoom_ - pan_.x(),
        (screen.y() - height() / 2.0) / zoom_ - pan_.y()
    );
}

void ScanningCanvas::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);

    // Draw background (stitched image)
    if (!background_.isNull()) {
        QPointF topLeft = worldToScreen(QPointF(0, 0));
        QSizeF scaledSize(background_.width() * zoom_, background_.height() * zoom_);
        painter.drawImage(QRectF(topLeft, scaledSize), background_);
    }

    // Draw grid
    if (showGrid_) {
        drawGrid(painter);
    }

    // Draw live camera frame
    if (!liveFrame_.isNull()) {
        drawLiveFrame(painter);
    }

    // Draw scan path (optimized: only draw visible segments)
    if (scanPath_.size() > 1) {
        painter.setPen(QPen(pathColor_, 2));

        // Calculate visible bounds with margin
        QRectF visibleRect(-50, -50, width() + 100, height() + 100);

        // Use QPainterPath for efficient batch drawing
        QPainterPath path;
        bool pathStarted = false;

        for (int i = 1; i < scanPath_.size(); ++i) {
            QPointF p1 = worldToScreen(scanPath_[i-1]);
            QPointF p2 = worldToScreen(scanPath_[i]);

            // Skip segments entirely outside visible area
            if (!visibleRect.contains(p1) && !visibleRect.contains(p2)) {
                // Check if line intersects visible rect
                QLineF line(p1, p2);
                if (!line.intersects(QLineF(visibleRect.topLeft(), visibleRect.topRight()), nullptr) &&
                    !line.intersects(QLineF(visibleRect.topRight(), visibleRect.bottomRight()), nullptr) &&
                    !line.intersects(QLineF(visibleRect.bottomRight(), visibleRect.bottomLeft()), nullptr) &&
                    !line.intersects(QLineF(visibleRect.bottomLeft(), visibleRect.topLeft()), nullptr)) {
                    pathStarted = false;
                    continue;
                }
            }

            if (!pathStarted) {
                path.moveTo(p1);
                pathStarted = true;
            }
            path.lineTo(p2);
        }

        painter.drawPath(path);

        // Draw current position dot
        if (!scanPath_.isEmpty()) {
            QPointF lastPos = worldToScreen(scanPath_.last());
            if (visibleRect.contains(lastPos)) {
                painter.setBrush(pathColor_);
                painter.drawEllipse(lastPos, 5, 5);
            }
        }
    }

    // Draw minimap
    if (showMinimap_ && !background_.isNull()) {
        drawMinimap(painter);
    }

    // Draw info text
    painter.setPen(Qt::white);
    QString info = QString("Zoom: %1%  Position: (%2, %3)")
        .arg(zoom_ * 100, 0, 'f', 0)
        .arg(currentPos_.x(), 0, 'f', 0)
        .arg(currentPos_.y(), 0, 'f', 0);
    painter.drawText(10, height() - 10, info);
}

void ScanningCanvas::drawGrid(QPainter& painter) {
    painter.setPen(QPen(gridColor_, 1));

    // Calculate visible area in world coordinates
    QPointF topLeftWorld = screenToWorld(QPointF(0, 0));
    QPointF bottomRightWorld = screenToWorld(QPointF(width(), height()));

    // Calculate grid bounds
    int startX = static_cast<int>(std::floor(topLeftWorld.x() / tileWidth_)) * tileWidth_;
    int startY = static_cast<int>(std::floor(topLeftWorld.y() / tileHeight_)) * tileHeight_;
    int endX = static_cast<int>(std::ceil(bottomRightWorld.x() / tileWidth_)) * tileWidth_;
    int endY = static_cast<int>(std::ceil(bottomRightWorld.y() / tileHeight_)) * tileHeight_;

    // Draw vertical lines
    for (int x = startX; x <= endX; x += tileWidth_) {
        QPointF top = worldToScreen(QPointF(x, topLeftWorld.y()));
        QPointF bottom = worldToScreen(QPointF(x, bottomRightWorld.y()));
        painter.drawLine(top, bottom);
    }

    // Draw horizontal lines
    for (int y = startY; y <= endY; y += tileHeight_) {
        QPointF left = worldToScreen(QPointF(topLeftWorld.x(), y));
        QPointF right = worldToScreen(QPointF(bottomRightWorld.x(), y));
        painter.drawLine(left, right);
    }
}

void ScanningCanvas::drawLiveFrame(QPainter& painter) {
    QPointF screenPos = worldToScreen(liveFramePos_);
    QSizeF scaledSize(liveFrame_.width() * zoom_, liveFrame_.height() * zoom_);
    QRectF frameRect(screenPos, scaledSize);

    // Draw the frame
    painter.drawImage(frameRect, liveFrame_);

    // Draw green border
    painter.setPen(QPen(liveFrameBorder_, 3));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(frameRect);

    // Draw corner markers
    int markerSize = 15;
    painter.setPen(QPen(liveFrameBorder_, 4));

    // Top-left
    painter.drawLine(frameRect.topLeft(), frameRect.topLeft() + QPointF(markerSize, 0));
    painter.drawLine(frameRect.topLeft(), frameRect.topLeft() + QPointF(0, markerSize));

    // Top-right
    painter.drawLine(frameRect.topRight(), frameRect.topRight() + QPointF(-markerSize, 0));
    painter.drawLine(frameRect.topRight(), frameRect.topRight() + QPointF(0, markerSize));

    // Bottom-left
    painter.drawLine(frameRect.bottomLeft(), frameRect.bottomLeft() + QPointF(markerSize, 0));
    painter.drawLine(frameRect.bottomLeft(), frameRect.bottomLeft() + QPointF(0, -markerSize));

    // Bottom-right
    painter.drawLine(frameRect.bottomRight(), frameRect.bottomRight() + QPointF(-markerSize, 0));
    painter.drawLine(frameRect.bottomRight(), frameRect.bottomRight() + QPointF(0, -markerSize));
}

void ScanningCanvas::drawMinimap(QPainter& painter) {
    // Minimap size and position
    int mapWidth = 180;
    int mapHeight = 140;
    int margin = 10;
    QRect mapRect(margin, margin, mapWidth, mapHeight);

    // Background
    painter.fillRect(mapRect, QColor(0, 0, 0, 180));
    painter.setPen(QPen(Qt::white, 1));
    painter.drawRect(mapRect);

    // Calculate scale to fit background in minimap
    if (background_.isNull()) return;

    double scaleX = (mapWidth - 4.0) / background_.width();
    double scaleY = (mapHeight - 4.0) / background_.height();
    double scale = std::min(scaleX, scaleY);

    // Use cached minimap background for performance
    QSize targetSize(background_.width() * scale, background_.height() * scale);
    if (minimapDirty_ || cachedMinimapBg_.isNull() || cachedMinimapSize_ != targetSize) {
        // Rebuild cache only when background changes
        cachedMinimapBg_ = background_.scaled(
            targetSize,
            Qt::KeepAspectRatio,
            Qt::FastTransformation
        );
        cachedMinimapSize_ = targetSize;
        minimapDirty_ = false;
    }

    int bgX = margin + 2 + (mapWidth - 4 - cachedMinimapBg_.width()) / 2;
    int bgY = margin + 2 + (mapHeight - 4 - cachedMinimapBg_.height()) / 2;
    painter.drawImage(bgX, bgY, cachedMinimapBg_);

    // Draw current view rectangle
    QPointF topLeftWorld = screenToWorld(QPointF(0, 0));
    QPointF bottomRightWorld = screenToWorld(QPointF(width(), height()));

    QRectF viewRect(
        bgX + topLeftWorld.x() * scale,
        bgY + topLeftWorld.y() * scale,
        (bottomRightWorld.x() - topLeftWorld.x()) * scale,
        (bottomRightWorld.y() - topLeftWorld.y()) * scale
    );

    painter.setPen(QPen(Qt::cyan, 2));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(viewRect);

    // Draw live frame position in minimap
    if (!liveFrame_.isNull()) {
        QRectF liveRect(
            bgX + liveFramePos_.x() * scale,
            bgY + liveFramePos_.y() * scale,
            liveFrame_.width() * scale,
            liveFrame_.height() * scale
        );
        painter.setPen(QPen(liveFrameBorder_, 2));
        painter.drawRect(liveRect);
    }
}

void ScanningCanvas::zoomIn() {
    zoom_ *= 1.25;
    zoom_ = std::min(zoom_, 10.0);
    update();
}

void ScanningCanvas::zoomOut() {
    zoom_ /= 1.25;
    zoom_ = std::max(zoom_, 0.1);
    update();
}

void ScanningCanvas::fitToWindow() {
    if (background_.isNull()) {
        zoom_ = 1.0;
        pan_ = QPointF(0, 0);
    } else {
        double scaleX = width() / static_cast<double>(background_.width());
        double scaleY = height() / static_cast<double>(background_.height());
        zoom_ = std::min(scaleX, scaleY) * 0.9;
        pan_ = QPointF(-background_.width() / 2.0, -background_.height() / 2.0);
    }
    update();
}

void ScanningCanvas::resetView() {
    zoom_ = 1.0;
    pan_ = QPointF(0, 0);
    update();
}

void ScanningCanvas::wheelEvent(QWheelEvent* event) {
    double factor = event->angleDelta().y() > 0 ? 1.15 : 1.0 / 1.15;
    double oldZoom = zoom_;
    zoom_ *= factor;
    zoom_ = std::max(0.1, std::min(10.0, zoom_));

    // Zoom towards mouse position
    QPointF mouseWorld = screenToWorld(event->position());
    pan_ = pan_ - mouseWorld * (1.0 - oldZoom / zoom_);

    update();
    event->accept();
}

void ScanningCanvas::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton) {
        panning_ = true;
        lastMousePos_ = event->pos();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
    }
}

void ScanningCanvas::mouseMoveEvent(QMouseEvent* event) {
    if (panning_) {
        QPoint delta = event->pos() - lastMousePos_;
        pan_ += QPointF(delta.x() / zoom_, delta.y() / zoom_);
        lastMousePos_ = event->pos();
        update();
        event->accept();
    }
}

void ScanningCanvas::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton) {
        panning_ = false;
        setCursor(Qt::ArrowCursor);
        event->accept();
    }
}

void ScanningCanvas::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    update();
}
