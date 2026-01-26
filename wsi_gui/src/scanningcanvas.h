#pragma once

#include <QWidget>
#include <QImage>
#include <QTimer>
#include <QPoint>
#include <opencv2/opencv.hpp>

class ScanningCanvas : public QWidget {
    Q_OBJECT

public:
    explicit ScanningCanvas(QWidget* parent = nullptr);

    // Set the stitched background image
    // If autoFit is true, automatically fit to window when background changes
    void setBackground(const QImage& image, bool autoFit = false);

    // Set live camera frame and its position
    void setLiveFrame(const QImage& frame, const QPointF& position);

    // Set current scanning position (for indicator)
    void setCurrentPosition(const QPointF& pos);

    // Control grid visibility
    void setGridVisible(bool visible);
    void setMinimapVisible(bool visible);

    // Set tile size for grid
    void setTileSize(int width, int height);

    // Clear everything
    void clear();

    // Get current zoom and pan
    double getZoom() const { return zoom_; }
    QPointF getPan() const { return pan_; }

public slots:
    void zoomIn();
    void zoomOut();
    void fitToWindow();
    void resetView();

protected:
    void paintEvent(QPaintEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void drawGrid(QPainter& painter);
    void drawMinimap(QPainter& painter);
    void drawLiveFrame(QPainter& painter);
    void drawPositionIndicator(QPainter& painter);
    QPointF worldToScreen(const QPointF& world) const;
    QPointF screenToWorld(const QPointF& screen) const;
    void scheduleUpdate();  // Throttled update for smooth rendering

    // Images
    QImage background_;
    QImage liveFrame_;
    QPointF liveFramePos_;

    // View state
    double zoom_ = 1.0;
    QPointF pan_{0, 0};
    bool panning_ = false;
    QPoint lastMousePos_;

    // Current scanning position
    QPointF currentPos_{0, 0};
    QList<QPointF> scanPath_;  // History of positions for path visualization

    // Display options
    bool showGrid_ = true;
    bool showMinimap_ = true;
    int tileWidth_ = 640;
    int tileHeight_ = 480;

    // Colors
    QColor gridColor_{100, 100, 100, 100};
    QColor liveFrameBorder_{0, 200, 100};  // Green border for live frame
    QColor pathColor_{255, 0, 0};  // Red for scan path

    // Performance optimization: cached minimap
    QImage cachedMinimapBg_;
    QSize cachedMinimapSize_;
    bool minimapDirty_ = true;

    // Update throttling
    QTimer* updateTimer_ = nullptr;
    bool updatePending_ = false;
    int targetFps_ = 30;  // Target frame rate for updates
};
