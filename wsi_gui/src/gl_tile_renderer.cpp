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
uniform vec3 uColorMult;      // White balance gains (R, G, B) — default (1,1,1)
uniform float uBrightness;    // Brightness scale — default 1.0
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

    // Apply white balance + brightness color correction
    texColor.rgb *= uColorMult * uBrightness;
    texColor.rgb  = clamp(texColor.rgb, 0.0, 1.0);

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

    // Auto-resume follow after idle period
    followResumeTimer_ = new QTimer(this);
    followResumeTimer_->setSingleShot(true);
    followResumeTimer_->setInterval(kFollowResumeMs);
    connect(followResumeTimer_, &QTimer::timeout, this, [this]() {
        followCamera_ = true;
        needsRepaint_ = true;
    });

    // Status info label — native Qt widget rendering handles DPR correctly (no blur).
    // QLabel text is always crisp regardless of Windows display scaling.
    infoLabel_ = new QLabel(this);
    infoLabel_->setAttribute(Qt::WA_TransparentForMouseEvents);
    infoLabel_->setStyleSheet(
        "QLabel {"
        "  background-color: rgba(14,17,23,255);"
        "  font-family: 'Segoe UI'; font-size: 9pt;"
        "  padding: 0px 8px;"
        "  border: none;"
        "}");
    infoLabel_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    infoLabel_->setTextFormat(Qt::RichText);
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
    updateInfoLabel();   // reposition the overlay label to match new size
    needsRepaint_ = true;
}

// ═══════════════════════════════════════════════════════════════
// Main Render
// ═══════════════════════════════════════════════════════════════

void GlTileRenderer::paintGL() {
    glClear(GL_COLOR_BUFFER_BIT);

    drawTiles();
    drawLiveFrame();

    // Each overlay function manages its own QPainter begin/end.
    // Do NOT create a QPainter here — two concurrent painters on the same
    // QOpenGLWidget cause undefined behaviour and blurry/corrupt text.
    if (scanGridRows_ > 0)            drawScanGridOverlay();
    if (showGrid_)                    drawGrid();
    if (showMinimap_ && !pyramid_->isEmpty()) drawMinimap();
    drawStatusOverlay();
    drawRuler();

    // Sync info-label text/position. Always called from Qt's paint thread — safe.
    updateInfoLabel();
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
    tileShader_->setUniformValue("uColorMult",  QVector3D(
        static_cast<float>(ccGainR_),
        static_cast<float>(ccGainG_),
        static_cast<float>(ccGainB_)));
    tileShader_->setUniformValue("uBrightness", static_cast<float>(ccBrightness_));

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
        // Ensure continuous memory before cvtColor — sub-matrix views have non-standard step
        cv::Mat src = liveFrameMat_.isContinuous() ? liveFrameMat_ : liveFrameMat_.clone();
        cv::cvtColor(src, rgb, cv::COLOR_BGR2RGB);

        glBindTexture(GL_TEXTURE_2D, liveTexture_);
        // Set row alignment to 1 byte — cv::Mat rows may not be 4-byte aligned
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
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
    tileShader_->setUniformValue("uColorMult",  QVector3D(
        static_cast<float>(ccGainR_),
        static_cast<float>(ccGainG_),
        static_cast<float>(ccGainB_)));
    tileShader_->setUniformValue("uBrightness", static_cast<float>(ccBrightness_));
    // Border color: green=sharp, yellow=borderline, red=blurry
    QVector4D borderColor;
    if (blurScore_ >= blurThreshold_ * 1.5) {
        borderColor = QVector4D(0.0f, 0.85f, 0.35f, 1.0f);  // green
    } else if (blurScore_ >= blurThreshold_ * 0.7) {
        borderColor = QVector4D(1.0f, 0.75f, 0.0f, 1.0f);   // yellow
    } else {
        borderColor = QVector4D(0.95f, 0.15f, 0.10f, 1.0f); // red
    }
    tileShader_->setUniformValue("uDrawBorder", true);
    tileShader_->setUniformValue("uBorderColor", borderColor);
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
    // Hide grid when tiles are too small on screen — avoids the "large empty grid"
    // appearance when zoomed out.  Show only when each tile ≥ 24 px wide.
    if (zoom_ * tileWidth_ < 24.0) return;

    QPainter painter(this);
    painter.setPen(QPen(QColor(100, 100, 100, 200), 1));

    QPointF topLeftW = screenToWorld(QPointF(0, 0));
    QPointF bottomRightW = screenToWorld(QPointF(width(), height()));

    // Draw grid at tile-pyramid cell size (256 px world) so each camera frame
    // spans multiple grid cells.  Previously used camera-frame size, which made
    // one cell == one frame — the user could not tell cells from the live view.
    int gridW = pyramid_->getTileSize();
    int gridH = pyramid_->getTileSize();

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
// Scan Grid Overlay
// ═══════════════════════════════════════════════════════════════

void GlTileRenderer::initScanGrid(int rows, int cols, double cellW, double cellH) {
    scanGridRows_ = rows;
    scanGridCols_ = cols;
    scanCellW_    = cellW;
    scanCellH_    = cellH;
    capturedCells_.clear();
    needsRepaint_ = true;
}

void GlTileRenderer::clearCapturedCells() {
    capturedCells_.clear();
    needsRepaint_ = true;
}

void GlTileRenderer::markCellCaptured(int row, int col) {
    capturedCells_.insert(encodeCapturedCell(row, col));
    needsRepaint_ = true;
    update();
}

void GlTileRenderer::drawScanGridOverlay() {
    if (scanGridRows_ <= 0 || scanGridCols_ <= 0 || scanCellW_ <= 0 || scanCellH_ <= 0)
        return;

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);

    for (int r = 0; r < scanGridRows_; ++r) {
        for (int c = 0; c < scanGridCols_; ++c) {
            double worldX = c * scanCellW_;
            double worldY = r * scanCellH_;

            QPointF topLeft  = worldToScreen(QPointF(worldX,             worldY));
            QPointF botRight = worldToScreen(QPointF(worldX + scanCellW_, worldY + scanCellH_));
            QRectF cellRect(topLeft, botRight);

            bool captured = capturedCells_.count(encodeCapturedCell(r, c)) > 0;
            if (captured) {
                // Captured: green semi-transparent fill + green outline
                painter.fillRect(cellRect, QColor(0, 200, 80, 50));
                painter.setPen(QPen(QColor(0, 220, 80, 200), 2));
            } else {
                // Pending: white outline only
                painter.setPen(QPen(QColor(220, 220, 220, 100), 1));
            }
            painter.drawRect(cellRect);
        }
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
            QColor mmLiveColor;
            if (blurScore_ >= blurThreshold_ * 1.5)
                mmLiveColor = QColor(0, 200, 100);
            else if (blurScore_ >= blurThreshold_ * 0.7)
                mmLiveColor = QColor(220, 180, 0);
            else
                mmLiveColor = QColor(220, 40, 30);
            painter.setPen(QPen(mmLiveColor, 2));
            painter.drawRect(liveRect);
        }
    }

    painter.end();
}

// ═══════════════════════════════════════════════════════════════
// Status Overlay
// ═══════════════════════════════════════════════════════════════

void GlTileRenderer::drawStatusOverlay() {
    // The info strip (Zoom / Pos / Tiles / Follow) is rendered by infoLabel_,
    // a native QLabel child widget.  Qt's widget compositor scales it correctly
    // for any DPR — no blurry text regardless of Windows display scaling.
    // This function only draws the colour-coded blur indicator bar below it.

    static const int R    = 20;    // ruler strip width (must match drawRuler)
    static const int barH = 12;

    const int W       = width();
    const int H       = height();
    const int canvasX = R;
    const int canvasW = W - R;

    QPainter painter(this);
    painter.setRenderHints(QPainter::Antialiasing
                         | QPainter::SmoothPixmapTransform
                         | QPainter::TextAntialiasing, false);

    // ── Blur indicator bar ────────────────────────────────────────────────────
    const int barY = H - barH;
    painter.fillRect(canvasX, barY, canvasW, barH, QColor(18, 18, 18, 255));

    double ratio = (blurThreshold_ > 0) ? blurScore_ / (blurThreshold_ * 3.0) : 0.0;
    ratio = std::min(1.0, std::max(0.0, ratio));
    int fillW = static_cast<int>(ratio * canvasW);

    QColor barColor;
    if      (blurScore_ >= blurThreshold_ * 1.5) barColor = QColor(40,  200, 80);
    else if (blurScore_ >= blurThreshold_ * 0.7) barColor = QColor(220, 180, 0);
    else                                          barColor = QColor(220, 40,  30);
    if (fillW > 0)
        painter.fillRect(canvasX, barY, fillW, barH, barColor);

    QFont blurFont("Segoe UI", 7);
    blurFont.setHintingPreference(QFont::PreferFullHinting);
    blurFont.setStyleStrategy(QFont::NoAntialias);
    painter.setFont(blurFont);
    painter.setPen(Qt::white);
    painter.drawText(canvasX + 4, barY + barH - 2,
                     QString("Blur: %1").arg(blurScore_, 0, 'f', 1));

    painter.end();
}

// ═══════════════════════════════════════════════════════════════
// Info Label Update (DPR-safe status text via native QLabel)
// ═══════════════════════════════════════════════════════════════

void GlTileRenderer::updateInfoLabel() {
    if (!infoLabel_) return;

    static const int R     = 20;   // ruler strip (must match drawRuler / drawStatusOverlay)
    static const int barH  = 12;   // blur bar height
    static const int infoH = 20;   // info strip height

    // Always reposition — cheap when geometry hasn't changed (Qt skips the move)
    infoLabel_->setGeometry(R, height() - barH - infoH, width() - R, infoH);

    const QString followStr = followCamera_ ? "Follow ON"  : "Follow OFF";
    const QString followCol = followCamera_ ? "#32cd5a"    : "#c05050";

    // Build rich-text with inline colours. &nbsp; keeps spacing exact in the
    // rich-text layout engine; HTML entities prevent Qt from collapsing spaces.
    const QString html = QString(
        "<span style='color:#78828e'>Zoom&nbsp;</span>"
        "<span style='color:#ebf0f8'>%1%</span>"
        "<span style='color:#2e333b'>&nbsp;&nbsp;|&nbsp;&nbsp;</span>"
        "<span style='color:#78828e'>Pos&nbsp;</span>"
        "<span style='color:#ebf0f8'>(%2,&nbsp;%3)</span>"
        "<span style='color:#2e333b'>&nbsp;&nbsp;|&nbsp;&nbsp;</span>"
        "<span style='color:#78828e'>Tiles&nbsp;</span>"
        "<span style='color:#ebf0f8'>%4</span>"
        "<span style='color:#2e333b'>&nbsp;&nbsp;|&nbsp;&nbsp;</span>"
        "<span style='color:%5'>%6</span>"
    )
    .arg(static_cast<int>(std::round(zoom_ * 100)))
    .arg(static_cast<int>(lastStatus_.position.x))
    .arg(static_cast<int>(lastStatus_.position.y))
    .arg(lastStatus_.tileCount)
    .arg(followCol, followStr);

    infoLabel_->setText(html);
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

    // Get a thread-safe COPY of the tile.
    // getTile() returns a reference to internal map storage and releases the
    // shared_mutex before returning.  If the stitcher thread inserts a new tile
    // that causes the unordered_map to rehash in that window, the reference
    // dangled → stale/ghost pixels uploaded to GPU → cyclic duplication artifacts.
    // getTileCopy() clones while holding the lock, guaranteeing a live buffer.
    cv::Mat tile = pyramid_->getTileCopy(level, col, row);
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
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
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

void GlTileRenderer::setLiveFrame(const cv::Mat& frame, double worldX, double worldY, double worldW, double worldH, double blurScore) {
    QMutexLocker lock(&liveFrameMutex_);
    liveFrameMat_ = frame;
    blurScore_ = blurScore;
    liveWorldX_ = worldX;
    liveWorldY_ = worldY;
    liveWorldW_ = worldW;
    liveWorldH_ = worldH;
    liveTextureDirty_ = true;

    // Follow camera — lazy pan: only scroll when live frame drifts near the edge
    if (followCamera_ && !frame.empty()) {
        double actualW = (worldW > 0) ? worldW : frame.cols;
        double actualH = (worldH > 0) ? worldH : frame.rows;
        double frameCenterX = worldX + actualW / 2.0;
        double frameCenterY = worldY + actualH / 2.0;

        if (!hasInitialZoom_) {
            // Compute zoom to fit the live frame at ~80% of the window
            double scaleX = (width()  * 0.8) / actualW;
            double scaleY = (height() * 0.8) / actualH;
            double frameZoom = std::min(scaleX, scaleY);

            // If tiles already exist, also compute zoom to show all of them.
            double bestZoom = frameZoom;
            int bMinX, bMinY, bMaxX, bMaxY;
            if (!pyramid_->isEmpty() &&
                pyramid_->getWorldBounds(bMinX, bMinY, bMaxX, bMaxY)) {
                double wW = bMaxX - bMinX, wH = bMaxY - bMinY;
                if (wW > 0 && wH > 0) {
                    double tileZoom = std::min(width() * 0.9 / wW, height() * 0.9 / wH);
                    bestZoom = std::min(frameZoom, tileZoom);
                }
            }

            zoom_ = std::max(0.05, std::min(2.0, bestZoom));
            hasInitialZoom_ = true;
            pan_ = QPointF(-frameCenterX, -frameCenterY);
        } else {
            // Subsequent frames: only START re-centering when the frame drifts into
            // the outer 15% margin — keeps view stable during normal scanning.
            QPointF sc = worldToScreen(QPointF(frameCenterX, frameCenterY));
            double marginX = width()  * 0.15;
            double marginY = height() * 0.15;
            bool outOfView = sc.x() < marginX || sc.x() > width()  - marginX
                          || sc.y() < marginY || sc.y() > height() - marginY;
            if (outOfView) {
                // Update follow target and start (or re-aim) the smooth pan.
                followTarget_ = QPointF(-frameCenterX, -frameCenterY);
                followAnimating_ = true;
            }

            // Continue EMA animation until we reach followTarget_.
            // Keeping this OUTSIDE the outOfView block is critical: once the
            // view starts moving toward the target the frame re-enters the 85%
            // zone, outOfView flips false, and the animation must keep running
            // or the view freezes mid-way.
            //   alpha=0.30 → 94% of target in ~8 updates (≈0.27 s at 30 fps)
            //   dist < 2px → snap exactly to avoid infinite micro-drift
            if (followAnimating_) {
                double dx = followTarget_.x() - pan_.x();
                double dy = followTarget_.y() - pan_.y();
                double dist = std::hypot(dx, dy);
                if (dist < 2.0) {
                    pan_ = followTarget_;
                    followAnimating_ = false;
                } else {
                    constexpr double kAlpha = 0.30;
                    pan_ = QPointF(pan_.x() + dx * kAlpha,
                                   pan_.y() + dy * kAlpha);
                }
            }
        }
    }

    needsRepaint_ = true;
}

void GlTileRenderer::setFollowCamera(bool follow) {
    followCamera_ = follow;
    if (follow) {
        // Reset initial zoom so the next live frame re-calibrates the scale.
        hasInitialZoom_ = false;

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
    blurThreshold_ = status.blurThreshold;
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
// Pixel Ruler Overlay
// ═══════════════════════════════════════════════════════════════

static double niceRulerInterval(double worldPerPx) {
    double w = 60.0 * worldPerPx;
    if (w <= 0) return 100.0;
    double mag = std::pow(10.0, std::floor(std::log10(w)));
    double n = w / mag;
    if (n <= 1.5) return mag;
    if (n <= 3.5) return 2.0 * mag;
    if (n <= 7.5) return 5.0 * mag;
    return 10.0 * mag;
}

void GlTileRenderer::drawRuler() {
    static const int R = 20;   // ruler strip thickness (px)

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, false);

    const int W = width(), H = height();

    const QColor bg(28, 30, 34, 240);
    const QColor corner(20, 22, 26, 255);
    const QColor tickCol(155, 158, 165);
    const QColor textCol(185, 188, 195);
    const QColor borderCol(55, 58, 64);
    const QColor cursorCol(255, 85, 85, 200);

    // Backgrounds
    p.fillRect(R, 0, W - R, R,  bg);      // horizontal strip
    p.fillRect(0, R, R, H - R,  bg);      // vertical strip
    p.fillRect(0, 0, R, R,      corner);  // corner square

    double major   = niceRulerInterval(1.0 / zoom_);
    double minor   = major / 5.0;
    double majorPx = major * zoom_;

    QFont font;
    font.setFamily("Arial");
    font.setPixelSize(9);
    p.setFont(font);

    QPointF tlW = screenToWorld(QPointF(R, R));
    QPointF brW = screenToWorld(QPointF(W, H));

    // ── Horizontal ruler ─────────────────────────────────────────
    {
        double start = std::floor(tlW.x() / major) * major;
        for (double wx = start; wx <= brW.x() + major; wx += major) {
            double sx = worldToScreen(QPointF(wx, 0)).x();
            if (sx >= R && sx < W) {
                p.setPen(QPen(tickCol, 1));
                p.drawLine(QPointF(sx, R - 8), QPointF(sx, R - 1));
                if (majorPx >= 30) {
                    p.setPen(textCol);
                    QString lbl = (std::abs(wx) >= 10000)
                        ? QString("%1k").arg(static_cast<int>(wx / 1000))
                        : QString::number(static_cast<int>(wx));
                    p.drawText(QRectF(sx - 18, 1, 36, R - 10), Qt::AlignCenter, lbl);
                }
            }
            for (int i = 1; i < 5; ++i) {
                double msx = worldToScreen(QPointF(wx + i * minor, 0)).x();
                if (msx >= R && msx < W) {
                    p.setPen(QPen(tickCol, 1));
                    p.drawLine(QPointF(msx, R - 4), QPointF(msx, R - 1));
                }
            }
        }
    }

    // ── Vertical ruler ───────────────────────────────────────────
    {
        double start = std::floor(tlW.y() / major) * major;
        for (double wy = start; wy <= brW.y() + major; wy += major) {
            double sy = worldToScreen(QPointF(0, wy)).y();
            if (sy >= R && sy < H) {
                p.setPen(QPen(tickCol, 1));
                p.drawLine(QPointF(R - 8, sy), QPointF(R - 1, sy));
                if (majorPx >= 30) {
                    p.save();
                    p.translate(R / 2.0, sy);
                    p.rotate(-90.0);
                    p.setPen(textCol);
                    QString lbl = (std::abs(wy) >= 10000)
                        ? QString("%1k").arg(static_cast<int>(wy / 1000))
                        : QString::number(static_cast<int>(wy));
                    p.drawText(QRectF(-18, -5, 36, 10), Qt::AlignCenter, lbl);
                    p.restore();
                }
            }
            for (int i = 1; i < 5; ++i) {
                double msy = worldToScreen(QPointF(0, wy + i * minor)).y();
                if (msy >= R && msy < H) {
                    p.setPen(QPen(tickCol, 1));
                    p.drawLine(QPointF(R - 4, msy), QPointF(R - 1, msy));
                }
            }
        }
    }

    // ── Cursor marker ────────────────────────────────────────────
    if (cursorPos_.x() >= R && cursorPos_.y() >= R) {
        p.setPen(QPen(cursorCol, 1));
        p.drawLine(QPointF(cursorPos_.x(), 0),   QPointF(cursorPos_.x(), R - 1));
        p.drawLine(QPointF(0, cursorPos_.y()),   QPointF(R - 1, cursorPos_.y()));
    }

    // ── Borders ──────────────────────────────────────────────────
    p.setPen(QPen(borderCol, 1));
    p.drawLine(R,     R - 1, W, R - 1);   // bottom of H ruler
    p.drawLine(R - 1, R,     R - 1, H);   // right of V ruler
    p.drawLine(0,     R - 1, R, R - 1);   // corner bottom
    p.drawLine(R - 1, 0,     R - 1, R);   // corner right

    p.end();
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
    followAnimating_ = false;  // Stop smooth-follow animation on manual zoom
    followResumeTimer_->stop();  // Don't auto-resume — wait for explicit scan start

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
        followAnimating_ = false;  // Stop smooth-follow animation on manual pan
        followResumeTimer_->stop();  // Don't auto-resume — wait for explicit scan start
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

    // Track cursor for ruler marker
    cursorPos_ = event->pos();
    needsRepaint_ = true;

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

void GlTileRenderer::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        followResumeTimer_->stop();
        followCamera_ = true;
        needsRepaint_ = true;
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
