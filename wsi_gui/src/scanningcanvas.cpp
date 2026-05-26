#include "scanningcanvas.h"
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>
#include <QMouseEvent>
#include <QResizeEvent>
#include <QKeyEvent>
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

    // Setup update throttling timer for smooth 60fps updates (Promicra-like)
    updateTimer_ = new QTimer(this);
    updateTimer_->setTimerType(Qt::PreciseTimer);  // Precise timing for smoothness
    updateTimer_->setInterval(1000 / targetFps_);  // ~16ms for 60fps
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
    // Reset view state so next scan starts fresh at 145%
    pan_ = QPointF(0, 0);
    zoom_ = 1.45;
    followCamera_ = true;   // Re-enable follow so first frame auto-centers
    hasInitialZoom_ = false;
    scheduleUpdate();
}

void ScanningCanvas::scheduleUpdate() {
    // Throttled update - marks pending and lets timer handle actual repaint
    updatePending_ = true;
}

void ScanningCanvas::setBackground(const QImage& image, bool autoFit) {
    bool wasEmpty = background_.isNull();
    background_ = image;
    bgOrigin_ = QPointF(0, 0);
    bgWorldScale_ = 1.0;
    minimapDirty_ = true;  // Invalidate minimap cache

    // Auto-fit view when first background is set or when requested
    if (autoFit || (wasEmpty && !background_.isNull())) {
        fitToWindow();
    }

    scheduleUpdate();
}

void ScanningCanvas::setBackgroundWorld(const QImage& image, double originX, double originY, double worldScale) {
    background_ = image;
    bgOrigin_ = QPointF(originX, originY);
    bgWorldScale_ = worldScale;
    minimapDirty_ = true;

    scheduleUpdate();
}

void ScanningCanvas::setLiveFrame(const QImage& frame, const QPointF& position, double frameScale) {
    liveFrame_ = frame;
    liveFramePos_ = position;       // Position in WORLD coordinates
    liveFrameScale_ = frameScale;   // QImage pixels * frameScale = WORLD pixels

    // Add to scan path if moved significantly (reduced frequency for performance)
    if (scanPath_.isEmpty() ||
        QLineF(scanPath_.last(), position).length() > 50) {  // World coords threshold
        scanPath_.append(position);
        if (scanPath_.size() > 500) {
            scanPath_.removeFirst();
        }
    }

    // Follow camera mode: auto-pan to keep live frame centered
    if (followCamera_ && !liveFrame_.isNull()) {
        // Frame size in WORLD coordinates
        double frameWorldW = frame.width() * frameScale;
        double frameWorldH = frame.height() * frameScale;

        // Center of live frame in world coordinates
        QPointF frameCenter = position + QPointF(frameWorldW / 2.0, frameWorldH / 2.0);

        // Set pan to center the frame on screen
        pan_ = QPointF(-frameCenter.x(), -frameCenter.y());

        // Fixed initial zoom 145% when scanner first opens
        if (!hasInitialZoom_) {
            zoom_ = 1.45;
            hasInitialZoom_ = true;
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

    // Always use smooth interpolation for microscopy images
    painter.setRenderHint(QPainter::SmoothPixmapTransform);

    // Draw checkered background (like ToupView) - ALWAYS visible
    drawCheckerboard(painter);

    // Draw grid FIRST (behind everything)
    if (showGrid_) {
        drawGrid(painter);
    }

    // Draw background (stitched image) on top of grid
    // Background is mapped to world coordinates using bgOrigin_ and bgWorldScale_
    if (!background_.isNull()) {
        QPointF topLeft = worldToScreen(bgOrigin_);
        // bg pixels * bgWorldScale_ = world size, then * zoom_ = screen size
        QSizeF scaledSize(background_.width() * bgWorldScale_ * zoom_,
                          background_.height() * bgWorldScale_ * zoom_);
        painter.drawImage(QRectF(topLeft, scaledSize), background_);
    }

    // Draw live camera frame
    if (!liveFrame_.isNull()) {
        drawLiveFrame(painter);
    }

    // Scan path disabled per user request
    /* 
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
    */

    // Draw minimap
    if (showMinimap_ && !background_.isNull()) {
        drawMinimap(painter);
    }

    // Draw info text
    painter.setPen(Qt::white);
    QString followStatus = followCamera_ ? " [Follow ON]" : " [Follow OFF - drag/zoom to disable]";
    QString info = QString("Zoom: %1%  Position: (%2, %3)%4")
        .arg(zoom_ * 100, 0, 'f', 0)
        .arg(currentPos_.x(), 0, 'f', 0)
        .arg(currentPos_.y(), 0, 'f', 0)
        .arg(followStatus);
    painter.drawText(10, height() - 10, info);

    // Draw follow mode indicator
    if (followCamera_) {
        painter.setPen(QPen(QColor(0, 200, 100), 2));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(2, 2, width() - 4, height() - 4);
    }
}

void ScanningCanvas::drawCheckerboard(QPainter& painter) {
    // Draw checkered background like ToupView/Photoshop transparency grid
    const int checkSize = 20;  // Size of each check square
    QColor lightGray(200, 200, 200);
    QColor darkGray(170, 170, 170);

    for (int y = 0; y < height(); y += checkSize) {
        for (int x = 0; x < width(); x += checkSize) {
            bool isLight = ((x / checkSize) + (y / checkSize)) % 2 == 0;
            painter.fillRect(x, y, checkSize, checkSize, isLight ? lightGray : darkGray);
        }
    }
}

void ScanningCanvas::drawGrid(QPainter& painter) {
    // More visible grid lines (like ToupView)
    painter.setPen(QPen(QColor(100, 100, 100, 200), 1));

    // Calculate visible area in world coordinates
    QPointF topLeftWorld = screenToWorld(QPointF(0, 0));
    QPointF bottomRightWorld = screenToWorld(QPointF(width(), height()));

    // Use actual tile size based on camera resolution
    int gridW = tileWidth_;
    int gridH = tileHeight_;

    // Calculate grid bounds
    int startX = static_cast<int>(std::floor(topLeftWorld.x() / gridW)) * gridW;
    int startY = static_cast<int>(std::floor(topLeftWorld.y() / gridH)) * gridH;
    int endX = static_cast<int>(std::ceil(bottomRightWorld.x() / gridW)) * gridW;
    int endY = static_cast<int>(std::ceil(bottomRightWorld.y() / gridH)) * gridH;

    // Draw vertical lines
    for (int x = startX; x <= endX; x += gridW) {
        QPointF top = worldToScreen(QPointF(x, topLeftWorld.y()));
        QPointF bottom = worldToScreen(QPointF(x, bottomRightWorld.y()));
        painter.drawLine(top, bottom);
    }

    // Draw horizontal lines
    for (int y = startY; y <= endY; y += gridH) {
        QPointF left = worldToScreen(QPointF(topLeftWorld.x(), y));
        QPointF right = worldToScreen(QPointF(bottomRightWorld.x(), y));
        painter.drawLine(left, right);
    }
}

void ScanningCanvas::drawLiveFrame(QPainter& painter) {
    QPointF screenPos = worldToScreen(liveFramePos_);
    // liveFrameScale_ converts QImage pixels to WORLD pixels
    // zoom_ converts WORLD pixels to SCREEN pixels
    QSizeF scaledSize(liveFrame_.width() * liveFrameScale_ * zoom_,
                      liveFrame_.height() * liveFrameScale_ * zoom_);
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

    if (background_.isNull()) return;

    // Background world size
    double worldW = background_.width() * bgWorldScale_;
    double worldH = background_.height() * bgWorldScale_;

    // Scale to fit world area in minimap
    double scaleX = (mapWidth - 4.0) / worldW;
    double scaleY = (mapHeight - 4.0) / worldH;
    double scale = std::min(scaleX, scaleY);

    // Use cached minimap background for performance
    int targetW = static_cast<int>(worldW * scale);
    int targetH = static_cast<int>(worldH * scale);
    QSize targetSize(targetW, targetH);
    if (minimapDirty_ || cachedMinimapBg_.isNull() || cachedMinimapSize_ != targetSize) {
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

    // Draw current view rectangle (world coords -> minimap coords)
    QPointF topLeftWorld = screenToWorld(QPointF(0, 0));
    QPointF bottomRightWorld = screenToWorld(QPointF(width(), height()));

    QRectF viewRect(
        bgX + (topLeftWorld.x() - bgOrigin_.x()) * scale,
        bgY + (topLeftWorld.y() - bgOrigin_.y()) * scale,
        (bottomRightWorld.x() - topLeftWorld.x()) * scale,
        (bottomRightWorld.y() - topLeftWorld.y()) * scale
    );

    painter.setPen(QPen(Qt::cyan, 2));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(viewRect);

    // Draw live frame position in minimap
    if (!liveFrame_.isNull()) {
        double liveWorldW = liveFrame_.width() * liveFrameScale_;
        double liveWorldH = liveFrame_.height() * liveFrameScale_;
        QRectF liveRect(
            bgX + (liveFramePos_.x() - bgOrigin_.x()) * scale,
            bgY + (liveFramePos_.y() - bgOrigin_.y()) * scale,
            liveWorldW * scale,
            liveWorldH * scale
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
    zoom_ = std::max(zoom_, 0.01);
    update();
}

void ScanningCanvas::fitToWindow() {
    if (background_.isNull()) {
        zoom_ = 1.0;
        pan_ = QPointF(0, 0);
    } else {
        // Background world size
        double worldW = background_.width() * bgWorldScale_;
        double worldH = background_.height() * bgWorldScale_;
        double scaleX = width() / worldW;
        double scaleY = height() / worldH;
        zoom_ = std::min(scaleX, scaleY) * 0.9;
        zoom_ = std::max(zoom_, 0.01); // Clamp so large imports don't fall below wheel-zoom minimum
        // Center on background center in world coords
        QPointF bgCenter = bgOrigin_ + QPointF(worldW / 2.0, worldH / 2.0);
        pan_ = QPointF(-bgCenter.x(), -bgCenter.y());
    }
    update();
}

void ScanningCanvas::resetView() {
    zoom_ = 1.0;
    pan_ = QPointF(0, 0);
    update();
}

void ScanningCanvas::setFollowCamera(bool follow) {
    followCamera_ = follow;
    if (follow) {
        // Re-center on current live frame position (world coordinates)
        if (!liveFrame_.isNull()) {
            double frameWorldW = liveFrame_.width() * liveFrameScale_;
            double frameWorldH = liveFrame_.height() * liveFrameScale_;
            QPointF frameCenter = liveFramePos_ + QPointF(frameWorldW / 2.0, frameWorldH / 2.0);
            pan_ = QPointF(-frameCenter.x(), -frameCenter.y());
        }
    }
    scheduleUpdate();
}

void ScanningCanvas::toggleFollowCamera() {
    setFollowCamera(!followCamera_);
}

void ScanningCanvas::wheelEvent(QWheelEvent* event) {
    // Disable follow mode when user manually zooms
    followCamera_ = false;

    double factor = event->angleDelta().y() > 0 ? 1.15 : 1.0 / 1.15;

    // Step 1: Capture world point under cursor BEFORE changing zoom
    QPointF mouseWorld = screenToWorld(event->position());

    // Step 2: Apply zoom
    zoom_ *= factor;
    zoom_ = std::max(0.01, std::min(10.0, zoom_));

    // Step 3: Adjust pan so mouseWorld stays under the cursor after zoom
    // Derivation: screen = (world + pan) * zoom + center
    //   => pan = (screen - center) / zoom - world
    QPointF s = event->position();
    pan_ = QPointF(
        (s.x() - width()  / 2.0) / zoom_ - mouseWorld.x(),
        (s.y() - height() / 2.0) / zoom_ - mouseWorld.y()
    );

    update();
    event->accept();
}

void ScanningCanvas::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton) {
        panning_ = true;
        lastMousePos_ = event->pos();
        setCursor(Qt::ClosedHandCursor);
        // Disable follow mode when user manually pans
        followCamera_ = false;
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

void ScanningCanvas::keyPressEvent(QKeyEvent* event) {
    switch (event->key()) {
        case Qt::Key_F:
            // Toggle follow camera mode
            toggleFollowCamera();
            event->accept();
            break;
        case Qt::Key_Plus:
        case Qt::Key_Equal:
            zoomIn();
            event->accept();
            break;
        case Qt::Key_Minus:
            zoomOut();
            event->accept();
            break;
        case Qt::Key_Home:
            fitToWindow();
            event->accept();
            break;
        case Qt::Key_0:
            resetView();
            event->accept();
            break;
        default:
            QWidget::keyPressEvent(event);
    }
}
