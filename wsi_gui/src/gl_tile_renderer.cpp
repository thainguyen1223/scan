#include "gl_tile_renderer.h"

#include <QWheelEvent>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QPainter>
#include <QSurfaceFormat>

#include <opencv2/imgproc.hpp>
#include <cmath>
#include <algorithm>
#include <cstring>

// ═══════════════════════════════════════════════════════════════
// Shader sources
// ═══════════════════════════════════════════════════════════════


static const char* kTileVS = R"(
#version 330 core
layout(location = 0) in vec2 aPos;
out vec2 vTexCoord;
uniform vec4 uRect;      // (x, y, w, h) in screen pixels
uniform vec2 uResolution;
void main() {
    // Map [0,1] quad to screen rect, then to NDC [-1,1]
    vec2 screenPos = uRect.xy + aPos * uRect.zw;
    vec2 ndc = (screenPos / uResolution) * 2.0 - 1.0;
    ndc.y = -ndc.y;  // Flip Y (screen Y goes down, NDC Y goes up)
    gl_Position = vec4(ndc, 0.0, 1.0);
    vTexCoord = vec2(aPos.x, aPos.y);
}
)";

static const char* kTileFS = R"(
#version 330 core
in vec2 vTexCoord;
out vec4 fragColor;
uniform sampler2D uTexture;
uniform float uAlpha;
uniform vec4 uBorderColor;
uniform float uBorderWidth;   // In texcoord space (0..1)
uniform bool uDrawBorder;
void main() {
    vec4 texColor = texture(uTexture, vTexCoord);
    texColor.a *= uAlpha;

    if (uDrawBorder) {
        // Check if near edge
        float bw = uBorderWidth;
        if (vTexCoord.x < bw || vTexCoord.x > (1.0 - bw) ||
            vTexCoord.y < bw || vTexCoord.y > (1.0 - bw)) {
            fragColor = uBorderColor;
            return;
        }
    }

    fragColor = texColor;
}
)";

// ═══════════════════════════════════════════════════════════════
// Construction
// ═══════════════════════════════════════════════════════════════

GlTileRenderer::GlTileRenderer(wsi::TilePyramid* pyramid, QWidget* parent)
    : QOpenGLWidget(parent)
    , pyramid_(pyramid)
{
    setMinimumSize(400, 300);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);

    // Request OpenGL 3.3 Core
    QSurfaceFormat fmt;
    fmt.setVersion(3, 3);
    fmt.setProfile(QSurfaceFormat::CoreProfile);
    fmt.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
    fmt.setSwapInterval(1); // VSync
    setFormat(fmt);

    // Refresh at 60 Hz
    refreshTimer_ = new QTimer(this);
    refreshTimer_->setTimerType(Qt::PreciseTimer);
    refreshTimer_->setInterval(16); // ~60fps
    connect(refreshTimer_, &QTimer::timeout, this, [this]() {
        if (needsRepaint_) {
            needsRepaint_ = false;
            update();
        }
    });
    refreshTimer_->start();
}

GlTileRenderer::~GlTileRenderer() {
    makeCurrent();

    // Delete cached textures
    for (auto& [key, texId] : textureCache_) {
        glDeleteTextures(1, &texId);
    }
    textureCache_.clear();

    if (liveTexture_) {
        glDeleteTextures(1, &liveTexture_);
    }

    doneCurrent();
}

// ═══════════════════════════════════════════════════════════════
// GL Initialization
// ═══════════════════════════════════════════════════════════════

void GlTileRenderer::initializeGL() {
    initializeOpenGLFunctions();

    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    initQuadVAO();
    initTileShader();

    // Pre-create live frame texture
    glGenTextures(1, &liveTexture_);
    glBindTexture(GL_TEXTURE_2D, liveTexture_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glInitialized_ = true;
}

void GlTileRenderer::initQuadVAO() {
    // Unit quad [0,1] x [0,1]
    float vertices[] = {
        0.0f, 0.0f,
        1.0f, 0.0f,
        1.0f, 1.0f,
        0.0f, 0.0f,
        1.0f, 1.0f,
        0.0f, 1.0f
    };

    quadVAO_.create();
    quadVAO_.bind();

    quadVBO_.create();
    quadVBO_.bind();
    quadVBO_.allocate(vertices, sizeof(vertices));

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);

    quadVBO_.release();
    quadVAO_.release();
}

void GlTileRenderer::initTileShader() {
    tileShader_ = std::make_unique<QOpenGLShaderProgram>();
    tileShader_->addShaderFromSourceCode(QOpenGLShader::Vertex, kTileVS);
    tileShader_->addShaderFromSourceCode(QOpenGLShader::Fragment, kTileFS);
    tileShader_->link();
}

void GlTileRenderer::resizeGL(int w, int h) {
    glViewport(0, 0, w, h);
    needsRepaint_ = true;
}

// ═══════════════════════════════════════════════════════════════
// Main Render
// ═══════════════════════════════════════════════════════════════

void GlTileRenderer::paintGL() {
    glClear(GL_COLOR_BUFFER_BIT);

    drawTiles();
    drawLiveFrame();

    // Use QPainter overlay for grid, minimap, and status text
    // (QPainter on QOpenGLWidget works after GL calls)
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    if (showGrid_) {
        drawGrid();
    }

    if (showMinimap_ && !pyramid_->isEmpty()) {
        drawMinimap();
    }

    drawStatusOverlay();
}

// ═══════════════════════════════════════════════════════════════
// Tile Rendering (GPU textured quads)
// ═══════════════════════════════════════════════════════════════

void GlTileRenderer::drawTiles() {
    if (pyramid_->isEmpty()) return;

    // Determine appropriate pyramid level
    int level = wsi::TilePyramid::selectLevel(zoom_);

    // Query visible tiles
    QPointF topLeftW = screenToWorld(QPointF(0, 0));
    QPointF bottomRightW = screenToWorld(QPointF(width(), height()));
    double viewW = bottomRightW.x() - topLeftW.x();
    double viewH = bottomRightW.y() - topLeftW.y();
    double centerX = topLeftW.x() + viewW / 2.0;
    double centerY = topLeftW.y() + viewH / 2.0;

    auto visibleTiles = pyramid_->queryVisible(centerX, centerY, viewW, viewH, zoom_);

    if (visibleTiles.empty()) return;

    int tileSize = pyramid_->getTileSize();

    tileShader_->bind();
    tileShader_->setUniformValue("uResolution", QVector2D(width(), height()));
    tileShader_->setUniformValue("uAlpha", 1.0f);
    tileShader_->setUniformValue("uDrawBorder", false);

    quadVAO_.bind();

    for (const auto& tc : visibleTiles) {
        GLuint texId = getOrUploadTile(tc.level, tc.col, tc.row);
        if (!texId) continue;

        // Tile world position: each tile at level L covers tileSize * 2^L world pixels
        int scale = 1 << tc.level;
        double worldX = tc.col * tileSize * scale;
        double worldY = tc.row * tileSize * scale;
        double worldW = tileSize * scale;
        double worldH = tileSize * scale;

        // Convert to screen coordinates
        QPointF screenTL = worldToScreen(QPointF(worldX, worldY));
        QPointF screenBR = worldToScreen(QPointF(worldX + worldW, worldY + worldH));
        float sx = static_cast<float>(screenTL.x());
        float sy = static_cast<float>(screenTL.y());
        float sw = static_cast<float>(screenBR.x() - screenTL.x());
        float sh = static_cast<float>(screenBR.y() - screenTL.y());

        // Frustum cull
        if (sx + sw < 0 || sy + sh < 0 || sx > width() || sy > height()) continue;

        tileShader_->setUniformValue("uRect", QVector4D(sx, sy, sw, sh));

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texId);
        tileShader_->setUniformValue("uTexture", 0);

        glDrawArrays(GL_TRIANGLES, 0, 6);
    }

    quadVAO_.release();
    tileShader_->release();
}

// ═══════════════════════════════════════════════════════════════
// Live Frame (GPU textured quad with border)
// ═══════════════════════════════════════════════════════════════

void GlTileRenderer::drawLiveFrame() {
    QMutexLocker lock(&liveFrameMutex_);
    if (liveFrameMat_.empty()) return;

    // Upload texture if dirty
    if (liveTextureDirty_) {
        cv::Mat rgb;
        cv::cvtColor(liveFrameMat_, rgb, cv::COLOR_BGR2RGB);

        glBindTexture(GL_TEXTURE_2D, liveTexture_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB,
                     rgb.cols, rgb.rows, 0,
                     GL_RGB, GL_UNSIGNED_BYTE, rgb.data);
        liveTextureDirty_ = false;
    }

    // Position in screen space — use actual world dims, not display frame pixel size
    double worldW = (liveWorldW_ > 0) ? liveWorldW_ : liveFrameMat_.cols;
    double worldH = (liveWorldH_ > 0) ? liveWorldH_ : liveFrameMat_.rows;
    QPointF screenTL = worldToScreen(QPointF(liveWorldX_, liveWorldY_));
    QPointF screenBR = worldToScreen(QPointF(liveWorldX_ + worldW, liveWorldY_ + worldH));

    float sx = static_cast<float>(screenTL.x());
    float sy = static_cast<float>(screenTL.y());
    float sw = static_cast<float>(screenBR.x() - screenTL.x());
    float sh = static_cast<float>(screenBR.y() - screenTL.y());

    tileShader_->bind();
    tileShader_->setUniformValue("uResolution", QVector2D(width(), height()));
    tileShader_->setUniformValue("uAlpha", 1.0f);
    tileShader_->setUniformValue("uRect", QVector4D(sx, sy, sw, sh));
    tileShader_->setUniformValue("uDrawBorder", true);
    tileShader_->setUniformValue("uBorderColor", QVector4D(0.0f, 0.78f, 0.39f, 1.0f)); // Green
    // Border width in texcoord space: 3 pixels / tile screen size
    float borderTex = (sw > 0) ? 3.0f / sw : 0.01f;
    tileShader_->setUniformValue("uBorderWidth", borderTex);

    quadVAO_.bind();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, liveTexture_);
    tileShader_->setUniformValue("uTexture", 0);

    glDrawArrays(GL_TRIANGLES, 0, 6);

    quadVAO_.release();
    tileShader_->release();
}

// ═══════════════════════════════════════════════════════════════
// Grid (QPainter overlay - minimal cost, few lines)
// ═══════════════════════════════════════════════════════════════

void GlTileRenderer::drawGrid() {
    QPainter painter(this);
    painter.setPen(QPen(QColor(100, 100, 100, 200), 1));

    QPointF topLeftW = screenToWorld(QPointF(0, 0));
    QPointF bottomRightW = screenToWorld(QPointF(width(), height()));

    int gridW = tileWidth_;
    int gridH = tileHeight_;

    int startX = static_cast<int>(std::floor(topLeftW.x() / gridW)) * gridW;
    int startY = static_cast<int>(std::floor(topLeftW.y() / gridH)) * gridH;
    int endX = static_cast<int>(std::ceil(bottomRightW.x() / gridW)) * gridW;
    int endY = static_cast<int>(std::ceil(bottomRightW.y() / gridH)) * gridH;

    for (int x = startX; x <= endX; x += gridW) {
        QPointF top = worldToScreen(QPointF(x, topLeftW.y()));
        QPointF bottom = worldToScreen(QPointF(x, bottomRightW.y()));
        painter.drawLine(top, bottom);
    }
    for (int y = startY; y <= endY; y += gridH) {
        QPointF left = worldToScreen(QPointF(topLeftW.x(), y));
        QPointF right = worldToScreen(QPointF(bottomRightW.x(), y));
        painter.drawLine(left, right);
    }
    painter.end();
}

// ═══════════════════════════════════════════════════════════════
// Minimap (QPainter overlay)
// ═══════════════════════════════════════════════════════════════

void GlTileRenderer::drawMinimap() {
    QPainter painter(this);

    int mapW = 180, mapH = 140, margin = 10;
    QRect mapRect(margin, margin, mapW, mapH);

    // Background
    painter.fillRect(mapRect, QColor(0, 0, 0, 180));
    painter.setPen(QPen(Qt::white, 1));
    painter.drawRect(mapRect);

    // Get world bounds from pyramid
    int minX, minY, maxX, maxY;
    if (!pyramid_->getWorldBounds(minX, minY, maxX, maxY)) {
        painter.end();
        return;
    }

    double worldW = maxX - minX;
    double worldH = maxY - minY;
    if (worldW <= 0 || worldH <= 0) { painter.end(); return; }

    double scaleX = (mapW - 4.0) / worldW;
    double scaleY = (mapH - 4.0) / worldH;
    double scale = std::min(scaleX, scaleY);

    int contentW = static_cast<int>(worldW * scale);
    int contentH = static_cast<int>(worldH * scale);
    int offX = margin + 2 + (mapW - 4 - contentW) / 2;
    int offY = margin + 2 + (mapH - 4 - contentH) / 2;

    // Draw tile coverage as filled rectangles
    int tileSize = pyramid_->getTileSize();
    int mmLevel = std::min(3, wsi::TilePyramid::MAX_LEVELS - 1); // Use low-res level for minimap
    int mmScale = 1 << mmLevel;

    int mmMinCol, mmMinRow, mmMaxCol, mmMaxRow;
    if (pyramid_->getBounds(mmLevel, mmMinCol, mmMinRow, mmMaxCol, mmMaxRow)) {
        for (int row = mmMinRow; row <= mmMaxRow; ++row) {
            for (int col = mmMinCol; col <= mmMaxCol; ++col) {
                if (!pyramid_->hasTile(mmLevel, col, row)) continue;

                double tWorldX = col * tileSize * mmScale;
                double tWorldY = row * tileSize * mmScale;
                double tWorldW = tileSize * mmScale;
                double tWorldH = tileSize * mmScale;

                QRectF r(offX + (tWorldX - minX) * scale,
                         offY + (tWorldY - minY) * scale,
                         tWorldW * scale,
                         tWorldH * scale);
                painter.fillRect(r, QColor(80, 120, 200, 150));
            }
        }
    }

    // Draw viewport rectangle
    QPointF topLeftW = screenToWorld(QPointF(0, 0));
    QPointF bottomRightW = screenToWorld(QPointF(width(), height()));
    QRectF viewRect(
        offX + (topLeftW.x() - minX) * scale,
        offY + (topLeftW.y() - minY) * scale,
        (bottomRightW.x() - topLeftW.x()) * scale,
        (bottomRightW.y() - topLeftW.y()) * scale
    );
    painter.setPen(QPen(Qt::cyan, 2));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(viewRect);

    // Draw live frame position
    {
        QMutexLocker lock(&liveFrameMutex_);
        if (!liveFrameMat_.empty()) {
            QRectF liveRect(
                offX + (liveWorldX_ - minX) * scale,
                offY + (liveWorldY_ - minY) * scale,
                liveFrameMat_.cols * scale,
                liveFrameMat_.rows * scale
            );
            painter.setPen(QPen(QColor(0, 200, 100), 2));
            painter.drawRect(liveRect);
        }
    }

    painter.end();
}

// ═══════════════════════════════════════════════════════════════
// Status Overlay
// ═══════════════════════════════════════════════════════════════

void GlTileRenderer::drawStatusOverlay() {
    QPainter painter(this);
    painter.setPen(Qt::white);

    QString followStr = followCamera_ ? " [Follow ON]" : " [Follow OFF]";
    QString info = QString("Zoom: %1%  Pos: (%2, %3)  Tiles: %4%5")
        .arg(zoom_ * 100, 0, 'f', 0)
        .arg(lastStatus_.position.x, 0, 'f', 0)
        .arg(lastStatus_.position.y, 0, 'f', 0)
        .arg(lastStatus_.tileCount)
        .arg(followStr);
    painter.drawText(10, height() - 10, info);

    // Follow mode border
    if (followCamera_) {
        painter.setPen(QPen(QColor(0, 200, 100), 2));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(2, 2, width() - 4, height() - 4);
    }

    painter.end();
}

// ═══════════════════════════════════════════════════════════════
// Texture Cache
// ═══════════════════════════════════════════════════════════════

GLuint GlTileRenderer::getOrUploadTile(int level, int col, int row) {
    TileCacheKey key{level, col, row};

    auto it = textureCache_.find(key);
    if (it != textureCache_.end()) {
        touchLRU(key);
        return it->second;
    }

    // Get tile from pyramid
    const cv::Mat& tile = pyramid_->getTile(level, col, row);
    if (tile.empty()) return 0;

    // Evict if at capacity
    if (static_cast<int>(textureCache_.size()) >= MAX_CACHED_TEXTURES) {
        evictLRU();
    }

    // Create and upload texture
    GLuint texId;
    glGenTextures(1, &texId);
    uploadTexture(texId, tile);

    textureCache_[key] = texId;
    lruOrder_.push_front(key);

    return texId;
}

void GlTileRenderer::uploadTexture(GLuint texId, const cv::Mat& tile) {
    cv::Mat rgb;
    if (tile.channels() == 3) {
        cv::cvtColor(tile, rgb, cv::COLOR_BGR2RGB);
    } else if (tile.channels() == 1) {
        cv::cvtColor(tile, rgb, cv::COLOR_GRAY2RGB);
    } else {
        rgb = tile;
    }

    glBindTexture(GL_TEXTURE_2D, texId);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB,
                 rgb.cols, rgb.rows, 0,
                 GL_RGB, GL_UNSIGNED_BYTE, rgb.data);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    // Anisotropic filtering for better quality at oblique zoom levels
    GLfloat maxAniso = 1.0f;
    glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &maxAniso);
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, std::min(maxAniso, 4.0f));
}

void GlTileRenderer::touchLRU(const TileCacheKey& key) {
    // Move to front
    lruOrder_.remove(key);
    lruOrder_.push_front(key);
}

void GlTileRenderer::evictLRU() {
    if (lruOrder_.empty()) return;

    TileCacheKey oldest = lruOrder_.back();
    lruOrder_.pop_back();

    auto it = textureCache_.find(oldest);
    if (it != textureCache_.end()) {
        glDeleteTextures(1, &it->second);
        textureCache_.erase(it);
    }
}

void GlTileRenderer::removeFromCache(const TileCacheKey& key) {
    auto it = textureCache_.find(key);
    if (it != textureCache_.end()) {
        glDeleteTextures(1, &it->second);
        textureCache_.erase(it);
    }
    lruOrder_.remove(key);
}

void GlTileRenderer::invalidateTiles(const std::vector<wsi::TileCoord>& coords) {
    makeCurrent();
    for (const auto& tc : coords) {
        removeFromCache({tc.level, tc.col, tc.row});
    }
    doneCurrent();
    needsRepaint_ = true;
}

void GlTileRenderer::invalidateAllTiles() {
    makeCurrent();
    for (auto& [key, texId] : textureCache_) {
        glDeleteTextures(1, &texId);
    }
    textureCache_.clear();
    lruOrder_.clear();
    doneCurrent();
    needsRepaint_ = true;
}

// ═══════════════════════════════════════════════════════════════
// Public API
// ═══════════════════════════════════════════════════════════════

void GlTileRenderer::setLiveFrame(const cv::Mat& frame, double worldX, double worldY, double worldW, double worldH) {
    QMutexLocker lock(&liveFrameMutex_);
    liveFrameMat_ = frame;
    liveWorldX_ = worldX;
    liveWorldY_ = worldY;
    liveWorldW_ = worldW;
    liveWorldH_ = worldH;
    liveTextureDirty_ = true;

    // Follow camera — center on actual world size, not display frame pixel size
    if (followCamera_ && !frame.empty()) {
        double actualW = (worldW > 0) ? worldW : frame.cols;
        double actualH = (worldH > 0) ? worldH : frame.rows;
        double frameCenterX = worldX + actualW / 2.0;
        double frameCenterY = worldY + actualH / 2.0;
        pan_ = QPointF(-frameCenterX, -frameCenterY);

        if (!hasInitialZoom_) {
            zoom_ = (width() * 0.6) / actualW;
            zoom_ = std::max(0.05, std::min(2.0, zoom_));
            hasInitialZoom_ = true;
        }
    }

    needsRepaint_ = true;
}

void GlTileRenderer::setFollowCamera(bool follow) {
    followCamera_ = follow;
    if (follow) {
        QMutexLocker lock(&liveFrameMutex_);
        if (!liveFrameMat_.empty()) {
            double actualW = (liveWorldW_ > 0) ? liveWorldW_ : liveFrameMat_.cols;
            double actualH = (liveWorldH_ > 0) ? liveWorldH_ : liveFrameMat_.rows;
            double cx = liveWorldX_ + actualW / 2.0;
            double cy = liveWorldY_ + actualH / 2.0;
            pan_ = QPointF(-cx, -cy);
        }
    }
    needsRepaint_ = true;
}

void GlTileRenderer::setGridVisible(bool visible) {
    showGrid_ = visible;
    needsRepaint_ = true;
}

void GlTileRenderer::setMinimapVisible(bool visible) {
    showMinimap_ = visible;
    needsRepaint_ = true;
}

void GlTileRenderer::setStatus(const wsi::PipelineStatus& status) {
    lastStatus_ = status;
    needsRepaint_ = true;
}

void GlTileRenderer::onTilesInserted(wsi::TileInsertedEvent event) {
    // Invalidate modified textures so they get re-uploaded
    invalidateTiles(event.modifiedTiles);
}

void GlTileRenderer::clear() {
    invalidateAllTiles();
    {
        QMutexLocker lock(&liveFrameMutex_);
        liveFrameMat_ = cv::Mat();
        liveWorldW_ = 0;
        liveWorldH_ = 0;
    }
    lastStatus_ = wsi::PipelineStatus{};
    hasInitialZoom_ = false;
    zoom_ = 1.0;
    pan_ = QPointF(0, 0);
    needsRepaint_ = true;
}

// ═══════════════════════════════════════════════════════════════
// Coordinate Transforms
// ═══════════════════════════════════════════════════════════════

QPointF GlTileRenderer::worldToScreen(const QPointF& world) const {
    return QPointF(
        (world.x() + pan_.x()) * zoom_ + width() / 2.0,
        (world.y() + pan_.y()) * zoom_ + height() / 2.0
    );
}

QPointF GlTileRenderer::screenToWorld(const QPointF& screen) const {
    return QPointF(
        (screen.x() - width() / 2.0) / zoom_ - pan_.x(),
        (screen.y() - height() / 2.0) / zoom_ - pan_.y()
    );
}

// ═══════════════════════════════════════════════════════════════
// View Controls
// ═══════════════════════════════════════════════════════════════

void GlTileRenderer::zoomIn() {
    zoom_ *= 1.25;
    zoom_ = std::min(zoom_, 10.0);
    emit zoomChanged(zoom_);
    needsRepaint_ = true;
}

void GlTileRenderer::zoomOut() {
    zoom_ /= 1.25;
    zoom_ = std::max(zoom_, 0.01);
    emit zoomChanged(zoom_);
    needsRepaint_ = true;
}

void GlTileRenderer::fitToWindow() {
    int minX, minY, maxX, maxY;
    if (pyramid_->getWorldBounds(minX, minY, maxX, maxY)) {
        double worldW = maxX - minX;
        double worldH = maxY - minY;
        if (worldW > 0 && worldH > 0) {
            double scaleX = width() / worldW;
            double scaleY = height() / worldH;
            zoom_ = std::min(scaleX, scaleY) * 0.9;
            double cx = minX + worldW / 2.0;
            double cy = minY + worldH / 2.0;
            pan_ = QPointF(-cx, -cy);
        }
    } else {
        zoom_ = 1.0;
        pan_ = QPointF(0, 0);
    }
    emit zoomChanged(zoom_);
    needsRepaint_ = true;
}

void GlTileRenderer::resetView() {
    zoom_ = 1.0;
    pan_ = QPointF(0, 0);
    emit zoomChanged(zoom_);
    needsRepaint_ = true;
}

void GlTileRenderer::toggleFollowCamera() {
    setFollowCamera(!followCamera_);
}

// ═══════════════════════════════════════════════════════════════
// Input Events
// ═══════════════════════════════════════════════════════════════

void GlTileRenderer::wheelEvent(QWheelEvent* event) {
    followCamera_ = false;

    double factor = event->angleDelta().y() > 0 ? 1.15 : 1.0 / 1.15;
    double oldZoom = zoom_;
    double newZoom = zoom_ * factor;
    newZoom = std::max(0.01, std::min(10.0, newZoom));

    // Zoom towards mouse position:
    // The world point under the cursor must remain at the same screen position.
    //   screen = (world + pan) * zoom + viewportCenter
    //   world  = (screen - viewportCenter) / zoom - pan
    // Require worldBefore == worldAfter  =>
    //   (screen - vc) / oldZoom - oldPan == (screen - vc) / newZoom - newPan
    //   newPan = oldPan + (screen - vc) * (1/newZoom - 1/oldZoom)
    QPointF screenPos = event->position();
    double sx = screenPos.x() - width()  / 2.0;
    double sy = screenPos.y() - height() / 2.0;

    pan_ = QPointF(
        pan_.x() + sx * (1.0 / newZoom - 1.0 / oldZoom),
        pan_.y() + sy * (1.0 / newZoom - 1.0 / oldZoom)
    );
    zoom_ = newZoom;

    emit zoomChanged(zoom_);
    needsRepaint_ = true;
    event->accept();
}

void GlTileRenderer::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton) {
        panning_ = true;
        lastMousePos_ = event->pos();
        setCursor(Qt::ClosedHandCursor);
        followCamera_ = false;
        event->accept();
    }
}

void GlTileRenderer::mouseMoveEvent(QMouseEvent* event) {
    if (panning_) {
        QPoint delta = event->pos() - lastMousePos_;
        pan_ += QPointF(delta.x() / zoom_, delta.y() / zoom_);
        lastMousePos_ = event->pos();
        needsRepaint_ = true;
        event->accept();
    }

    // Emit world position under cursor
    QPointF worldPos = screenToWorld(event->position());
    emit positionChanged(worldPos);
}

void GlTileRenderer::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton) {
        panning_ = false;
        setCursor(Qt::ArrowCursor);
        event->accept();
    }
}

void GlTileRenderer::keyPressEvent(QKeyEvent* event) {
    switch (event->key()) {
        case Qt::Key_F:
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
            QOpenGLWidget::keyPressEvent(event);
    }
}
