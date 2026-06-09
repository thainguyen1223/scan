#pragma once

#include "tile_pyramid.h"
#include "stitcher_pipeline.h"

#include <QOpenGLWidget>
#include <QOpenGLFunctions_3_3_Core>
#include <QOpenGLShaderProgram>
#include <QOpenGLBuffer>
#include <QOpenGLVertexArrayObject>
#include <QOpenGLTexture>
#include <QTimer>
#include <QLabel>
#include <QPointF>
#include <QElapsedTimer>
#include <QMutex>

#include <opencv2/core.hpp>
#include <unordered_map>
#include <unordered_set>
#include <list>
#include <memory>
#include <vector>

// ═══════════════════════════════════════════════════════════════
// GlTileRenderer - OpenGL 3.3 tile-based canvas renderer
//
// GPU-accelerated rendering:
//   - Solid black background
//   - Tile textures from TilePyramid with LRU cache
//   - Level-of-detail selection based on zoom
//   - Live camera frame overlay
// ═══════════════════════════════════════════════════════════════

class GlTileRenderer : public QOpenGLWidget, protected QOpenGLFunctions_3_3_Core {
    Q_OBJECT

public:
    explicit GlTileRenderer(wsi::TilePyramid* pyramid, QWidget* parent = nullptr);
    ~GlTileRenderer() override;

    // ── Tile data ───────────────────────────────────────────────
    void invalidateTiles(const std::vector<wsi::TileCoord>& coords);
    void invalidateAllTiles();

    // ── Live frame ──────────────────────────────────────────────
    // frame: downscaled display image; worldW/worldH: actual world size (may differ)
    void setLiveFrame(const cv::Mat& frame, double worldX, double worldY, double worldW, double worldH, double blurScore = 0.0);

    // ── View control ────────────────────────────────────────────
    double zoom() const { return zoom_; }
    QPointF pan() const { return pan_; }

    void setFollowCamera(bool follow);
    bool isFollowingCamera() const { return followCamera_; }

    // Display options
    void setGridVisible(bool visible);
    void setMinimapVisible(bool visible);
    void setTileSize(int w, int h) { tileWidth_ = w; tileHeight_ = h; }

    // Color correction (white balance + brightness) applied in shader to all tiles + live frame
    void setColorCorrection(double gainR, double gainG, double gainB, double brightness) {
        ccGainR_ = gainR; ccGainG_ = gainG; ccGainB_ = gainB; ccBrightness_ = brightness;
        needsRepaint_ = true;
    }
    void resetColorCorrection() { ccGainR_ = ccGainG_ = ccGainB_ = ccBrightness_ = 1.0; needsRepaint_ = true; }

    // ── Status overlay ──────────────────────────────────────────
    void setStatus(const wsi::PipelineStatus& status);

    // ── Scan grid overlay ───────────────────────────────────────
    // Shows which grid cells have been captured during auto grid scan.
    // Each cell covers one camera frame (cellW × cellH world pixels).
    void initScanGrid(int rows, int cols, double cellW, double cellH);
    void clearCapturedCells();
    void markCellCaptured(int row, int col);

    // ── Coordinate transform (public for external use) ──────────
    QPointF worldToScreen(const QPointF& world) const;
    QPointF screenToWorld(const QPointF& screen) const;

public slots:
    void zoomIn();
    void zoomOut();
    void fitToWindow();
    void resetView();
    void toggleFollowCamera();
    void clear();

    // Called when StitcherPipeline inserts tiles
    void onTilesInserted(wsi::TileInsertedEvent event);

signals:
    void zoomChanged(double zoom);
    void positionChanged(QPointF worldPos);

protected:
    // QOpenGLWidget overrides
    void initializeGL() override;
    void resizeGL(int w, int h) override;
    void paintGL() override;

    // Input events
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    // ── Rendering passes ────────────────────────────────────────
    void drawTiles();
    void drawLiveFrame();
    void drawGrid();
    void drawMinimap();
    void drawStatusOverlay();
    void drawRuler();
    void drawScanGridOverlay();

    // ── Shader setup ────────────────────────────────────────────
    void initTileShader();
    void initQuadVAO();

    // ── Texture cache (LRU) ─────────────────────────────────────
    struct CachedTexture {
        GLuint textureId = 0;
        wsi::TileCoord coord;
        bool valid = false;
    };

    GLuint getOrUploadTile(int level, int col, int row);
    void evictLRU();
    void uploadTexture(GLuint texId, const cv::Mat& tile);

    static constexpr int MAX_CACHED_TEXTURES = 512;   // ~96 MB VRAM at 256x256 RGB

    // Key for texture cache: encodes (level, col, row)
    struct TileCacheKey {
        int level, col, row;
        bool operator==(const TileCacheKey& o) const {
            return level == o.level && col == o.col && row == o.row;
        }
    };
    struct TileCacheKeyHash {
        size_t operator()(const TileCacheKey& k) const {
            size_t h = std::hash<int>()(k.level);
            h ^= std::hash<int>()(k.col) + 0x9e3779b9 + (h << 6) + (h >> 2);
            h ^= std::hash<int>()(k.row) + 0x9e3779b9 + (h << 6) + (h >> 2);
            return h;
        }
    };

    std::unordered_map<TileCacheKey, GLuint, TileCacheKeyHash> textureCache_;
    std::list<TileCacheKey> lruOrder_;   // Front = most recently used

    void touchLRU(const TileCacheKey& key);
    void removeFromCache(const TileCacheKey& key);

    // ── Data ────────────────────────────────────────────────────
    wsi::TilePyramid* pyramid_;

    // Shaders
    std::unique_ptr<QOpenGLShaderProgram> tileShader_;

    // Quad geometry (shared by all draw calls)
    QOpenGLVertexArrayObject quadVAO_;
    QOpenGLBuffer quadVBO_;

    // Live frame
    cv::Mat liveFrameMat_;
    double liveWorldX_ = 0, liveWorldY_ = 0;
    double liveWorldW_ = 0, liveWorldH_ = 0;  // Actual world size (may differ from display frame)
    GLuint liveTexture_ = 0;
    bool liveTextureDirty_ = true;
    QMutex liveFrameMutex_;

    // View state
    double zoom_ = 0.25;
    QPointF pan_{0, 0};
    bool panning_ = false;
    QPoint lastMousePos_;

    // Follow camera
    bool followCamera_ = true;
    bool hasInitialZoom_ = false;
    QPointF followTarget_{0, 0};   // Smooth-follow target (world coords)
    bool followAnimating_ = false; // True while EMA is converging toward followTarget_

    // Display options
    bool showGrid_ = true;
    bool showMinimap_ = false;
    int tileWidth_ = 640;    // For grid drawing
    int tileHeight_ = 480;

    // Ruler
    QPoint cursorPos_;

    // Status
    wsi::PipelineStatus lastStatus_;
    double blurScore_ = 0.0;
    double blurThreshold_ = 25.0;

    // Status info label (QLabel overlay — avoids QPainter DPR blur on OpenGL)
    QLabel* infoLabel_ = nullptr;
    void updateInfoLabel();

    // Color correction uniforms (white balance + brightness)
    double ccGainR_ = 1.0, ccGainG_ = 1.0, ccGainB_ = 1.0;
    double ccBrightness_ = 1.0;

    // Update throttle
    QTimer* refreshTimer_ = nullptr;
    bool needsRepaint_ = true;

    // Auto-resume follow: re-enables followCamera_ after N ms of no manual pan/zoom
    QTimer* followResumeTimer_ = nullptr;
    static constexpr int kFollowResumeMs = 4000; // 4 seconds idle → follow re-engages

    // Projection matrix (ortho, updated on resize)
    float projMatrix_[16]{};
    void updateProjection();

    // GL state
    bool glInitialized_ = false;

    // ── Scan grid state ──────────────────────────────────────────
    int scanGridRows_ = 0;
    int scanGridCols_ = 0;
    double scanCellW_  = 0.0;
    double scanCellH_  = 0.0;
    std::unordered_set<uint64_t> capturedCells_;  // encoded (row<<32|col)

    static uint64_t encodeCapturedCell(int row, int col) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(row)) << 32)
             | static_cast<uint64_t>(static_cast<uint32_t>(col));
    }
};
