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

    // Set the stitched background image (legacy, origin at 0,0, 1:1 scale)
    void setBackground(const QImage& image, bool autoFit = false);

    // Set background with world coordinate transform
    // originX/Y: where the background's top-left corner is in world coordinates
    // worldScale: multiply bg pixel coords by this to get world coordinates
    void setBackgroundWorld(const QImage& image, double originX, double originY, double worldScale);

    // Set live camera frame in WORLD coordinates
    // position: top-left corner of the frame in world coordinates (stitcher global pixels)
    // frameScale: multiply QImage pixel dimensions by this to get WORLD dimensions
    void setLiveFrame(const QImage& frame, const QPointF& position, double frameScale = 1.0);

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

    // Follow camera mode - keeps live frame centered and at constant size
    void setFollowCamera(bool follow);
    bool isFollowingCamera() const { return followCamera_; }

public slots:
    void zoomIn();
    void zoomOut();
    void fitToWindow();
    void resetView();
    void toggleFollowCamera();  // Toggle follow mode

protected:
    void paintEvent(QPaintEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void drawCheckerboard(QPainter& painter);  // Checkered bg like ToupView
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
    QPointF liveFramePos_;       // Live frame position in WORLD coordinates
    double liveFrameScale_ = 1.0;  // Multiply QImage pixels by this to get WORLD size

    // Background world transform
    QPointF bgOrigin_{0, 0};     // Background top-left in world coordinates
    double bgWorldScale_ = 1.0;  // Multiply bg pixels by this to get world coordinates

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

    // Follow camera mode (like ToupView)
    bool followCamera_ = true;  // Default ON - auto-pan to keep live frame visible
    double followZoom_ = 1.0;   // Fixed zoom level when following
    bool hasInitialZoom_ = false;  // Track if initial zoom has been set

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
    int targetFps_ = 60;  // Target 60fps for Promicra-like smoothness
};
