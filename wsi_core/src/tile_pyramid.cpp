#include "tile_pyramid.h"
#include "tile_blender.h"
#include "blending.h"
#include <opencv2/imgproc.hpp>
#include <opencv2/imgcodecs.hpp>
#include <iostream>
#include <algorithm>
#include <cmath>
#include <climits>
#include <fstream>
#include <set>

namespace wsi {

// Static empty tile for returning const references
const cv::Mat TilePyramid::emptyTile_ = cv::Mat();

TilePyramid::TilePyramid() {
    // Pre-create feather mask for common tile size
    featherMask_ = cv::Mat();
}

TilePyramid::~TilePyramid() {}

void TilePyramid::setFOVMask(const cv::Mat& mask) {
    if (mask.empty() || mask.type() != CV_32F) return;
    fovMask_ = mask.clone();
    // Invalidate combined mask cache so it gets rebuilt on next use
    combinedMask_ = cv::Mat();
    combinedMaskSize_ = cv::Size();
}

int TilePyramid::selectLevel(double zoom) {
    if (zoom >= 1.0) return 0;
    int level = static_cast<int>(std::floor(-std::log2(zoom)));
    return std::max(0, std::min(level, MAX_LEVELS - 1));
}

cv::Mat TilePyramid::getFeatherMask(cv::Size size) {
    if (!featherMask_.empty() && lastMaskSize_ == size) {
        return featherMask_;
    }

    int bw = std::min(featherBorder_, std::min(size.width, size.height) / 2);
    cv::Mat mask(size, CV_32F, cv::Scalar(1.0f));

    for (int y = 0; y < size.height; ++y) {
        float* row = mask.ptr<float>(y);
        int distTop = y;
        int distBottom = size.height - 1 - y;
        int distY = std::min(distTop, distBottom);

        for (int x = 0; x < size.width; ++x) {
            int distLeft = x;
            int distRight = size.width - 1 - x;
            int distX = std::min(distLeft, distRight);
            int minDist = std::min(distX, distY);

            if (minDist < bw) {
                float t = static_cast<float>(minDist) / static_cast<float>(bw);
                row[x] = t * t * (3.0f - 2.0f * t);
            }
        }
    }

    featherMask_ = mask;
    lastMaskSize_ = size;
    return mask;
}

TilePyramid::TileData& TilePyramid::getOrCreateTile(int level, int col, int row) {
    uint64_t key = encodeKey(col, row);
    auto& levelMap = levels_[level];
    auto it = levelMap.find(key);
    if (it != levelMap.end()) {
        return it->second;
    }

    // Create new black tile
    TileData td;
    td.pixels = cv::Mat::zeros(TILE_SIZE, TILE_SIZE, CV_8UC3);
    td.dirty = true;
    auto result = levelMap.emplace(key, std::move(td));
    totalTiles_++;
    boundsDirty_ = true;
    return result.first->second;
}

void TilePyramid::blendIntoTile(cv::Mat& tile, const cv::Mat& source,
                                  int offsetInTileX, int offsetInTileY) {
    if (source.empty() || tile.empty()) return;

    // Calculate intersection within tile
    int copyW = std::min(source.cols, TILE_SIZE - offsetInTileX);
    int copyH = std::min(source.rows, TILE_SIZE - offsetInTileY);
    if (copyW <= 0 || copyH <= 0) return;

    cv::Rect dstROI(offsetInTileX, offsetInTileY, copyW, copyH);
    cv::Rect srcROI(0, 0, copyW, copyH);

    // Check if destination region is empty
    cv::Mat dstRegion = tile(dstROI);
    cv::Scalar dstSum = cv::sum(dstRegion);
    bool dstEmpty = (dstSum[0] + dstSum[1] + dstSum[2]) < 1.0;

    if (dstEmpty) {
        // Direct copy - no blending needed
        source(srcROI).copyTo(dstRegion);
        return;
    }

    // Feather blending using source image mask
    cv::Mat fullMask = getFeatherMask(source.size());
    cv::Mat maskRegion = fullMask(srcROI);
    cv::Mat srcRegion = source(srcROI);

    // Blend: dst = src * alpha + dst * (1 - alpha)
    for (int y = 0; y < copyH; ++y) {
        const uchar* srcPtr = srcRegion.ptr<uchar>(y);
        uchar* dstPtr = dstRegion.ptr<uchar>(y);
        const float* maskPtr = maskRegion.ptr<float>(y);

        for (int x = 0; x < copyW; ++x) {
            float alpha = maskPtr[x];
            float invAlpha = 1.0f - alpha;
            int idx = x * 3;
            dstPtr[idx + 0] = static_cast<uchar>(srcPtr[idx + 0] * alpha + dstPtr[idx + 0] * invAlpha);
            dstPtr[idx + 1] = static_cast<uchar>(srcPtr[idx + 1] * alpha + dstPtr[idx + 1] * invAlpha);
            dstPtr[idx + 2] = static_cast<uchar>(srcPtr[idx + 2] * alpha + dstPtr[idx + 2] * invAlpha);
        }
    }
}

std::vector<TileCoord> TilePyramid::insertIntoLevel0(const cv::Mat& image, int worldX, int worldY,
                                                      double blurScore) {
    std::vector<TileCoord> modified;

    int startCol = worldX / TILE_SIZE;
    int startRow = worldY / TILE_SIZE;
    int endCol = (worldX + image.cols - 1) / TILE_SIZE;
    int endRow = (worldY + image.rows - 1) / TILE_SIZE;

    // Handle negative coordinates
    if (worldX < 0) startCol = (worldX - TILE_SIZE + 1) / TILE_SIZE;
    if (worldY < 0) startRow = (worldY - TILE_SIZE + 1) / TILE_SIZE;

    // Pre-compute feather mask once (not guarded — only called from stitcher thread)
    cv::Mat fullMask = getFeatherMask(image.size());

    // Combine feather mask with circular FOV mask if available.
    cv::Mat combinedMask;
    if (!fovMask_.empty() && fovMask_.size() == image.size()) {
        if (combinedMask_.empty() || combinedMaskSize_ != image.size()) {
            combinedMask_ = fullMask.mul(fovMask_);
            combinedMaskSize_ = image.size();
        }
        combinedMask = combinedMask_;
    } else {
        combinedMask = fullMask;
    }

    // Single unique lock: blend directly in-place to avoid cloning all tiles.
    // The renderer uses shared_lock so it waits briefly during this update.
    std::unique_lock<std::shared_mutex> lock(mutex_);

    for (int col = startCol; col <= endCol; ++col) {
        for (int row = startRow; row <= endRow; ++row) {
            int tileWorldX = col * TILE_SIZE;
            int tileWorldY = row * TILE_SIZE;

            int intStartX = std::max(tileWorldX, worldX);
            int intStartY = std::max(tileWorldY, worldY);
            int intEndX = std::min(tileWorldX + TILE_SIZE, worldX + image.cols);
            int intEndY = std::min(tileWorldY + TILE_SIZE, worldY + image.rows);

            int intW = intEndX - intStartX;
            int intH = intEndY - intStartY;
            if (intW <= 0 || intH <= 0) continue;

            // Only write tiles that are FULLY covered by the frame.
            // Tiles at the frame boundary (partially covered) produce black
            // borders that leave visible gaps in the scan output.
            if (intW < TILE_SIZE || intH < TILE_SIZE) continue;

            int srcX = intStartX - worldX;
            int srcY = intStartY - worldY;
            int dstX = intStartX - tileWorldX;
            int dstY = intStartY - tileWorldY;

            if (srcX < 0 || srcY < 0 || srcX + intW > image.cols || srcY + intH > image.rows) continue;
            if (dstX < 0 || dstY < 0 || dstX + intW > TILE_SIZE || dstY + intH > TILE_SIZE) continue;

            // If an existing tile was captured with a sharper frame, skip this tile.
            // blurScore == 0.0 means the caller didn't supply a score → always write.
            if (blurScore > 0.0) {
                uint64_t ck = encodeKey(col, row);
                auto existIt = levels_[0].find(ck);
                if (existIt != levels_[0].end() && blurScore <= existIt->second.blurScore)
                    continue;
            }

            TileData& td = getOrCreateTile(0, col, row);
            if (td.pixels.empty())
                td.pixels = cv::Mat::zeros(TILE_SIZE, TILE_SIZE, CV_8UC3);

            // Replacing an existing tile with a sharper frame: direct copy for best quality
            // (no blending — we want the clean, unblended sharpest capture at this position).
            if (blurScore > 0.0 && td.blurScore > 0.0 && blurScore > td.blurScore) {
                image(cv::Rect(srcX, srcY, intW, intH))
                    .copyTo(td.pixels(cv::Rect(dstX, dstY, intW, intH)));
                td.blurScore = blurScore;
                td.dirty = true;
                modified.push_back({0, col, row});
                continue;
            }

            cv::Mat srcRegion = image(cv::Rect(srcX, srcY, intW, intH));
            cv::Mat maskRegion = combinedMask(cv::Rect(srcX, srcY, intW, intH));
            cv::Mat dstRegion = td.pixels(cv::Rect(dstX, dstY, intW, intH));

            for (int y = 0; y < intH; ++y) {
                const uchar* sp = srcRegion.ptr<uchar>(y);
                uchar* dp       = dstRegion.ptr<uchar>(y);
                const float* mp = maskRegion.ptr<float>(y);
                for (int x = 0; x < intW; ++x) {
                    float alpha = mp[x];
                    if (alpha < 0.01f) continue;

                    int i = x * 3;
                    bool dstEmpty = (dp[i] == 0 && dp[i+1] == 0 && dp[i+2] == 0);

                    if (dstEmpty || alpha > 0.99f) {
                        // First write or fully-opaque center: hard copy for maximum sharpness.
                        // The feather border handles edge transitions; the center must
                        // never be degraded by repeated blending (prevents cumulative blur).
                        dp[i+0] = sp[i+0];
                        dp[i+1] = sp[i+1];
                        dp[i+2] = sp[i+2];
                    } else {
                        // Feather zone: weighted blend for smooth edge transition
                        float ia = 1.0f - alpha;
                        dp[i+0] = static_cast<uchar>(sp[i+0] * alpha + dp[i+0] * ia);
                        dp[i+1] = static_cast<uchar>(sp[i+1] * alpha + dp[i+1] * ia);
                        dp[i+2] = static_cast<uchar>(sp[i+2] * alpha + dp[i+2] * ia);
                    }
                }
            }

            if (blurScore > 0.0) td.blurScore = blurScore;
            td.dirty = true;
            modified.push_back({0, col, row});
        }
    }
    boundsDirty_ = true;

    return modified;
}

std::vector<TileCoord> TilePyramid::generatePyramidLevel(int sourceLevel, const std::vector<TileCoord>& modifiedTiles) {
    std::vector<TileCoord> parentModified;
    int targetLevel = sourceLevel + 1;
    if (targetLevel >= MAX_LEVELS) return parentModified;

    // Collect unique parent tile coordinates
    std::set<uint64_t> parentKeys;
    for (const auto& tc : modifiedTiles) {
        int parentCol = (tc.col >= 0) ? tc.col / 2 : (tc.col - 1) / 2;
        int parentRow = (tc.row >= 0) ? tc.row / 2 : (tc.row - 1) / 2;
        parentKeys.insert(encodeKey(parentCol, parentRow));
    }

    // Pre-read all source tiles under one shared lock
    struct ParentWork {
        int parentCol, parentRow;
        cv::Mat combined;
    };
    std::vector<ParentWork> work;
    work.reserve(parentKeys.size());

    {
        std::shared_lock<std::shared_mutex> rlock(mutex_);
        for (uint64_t pkey : parentKeys) {
            int parentCol, parentRow;
            decodeKey(pkey, parentCol, parentRow);

            cv::Mat combined(TILE_SIZE * 2, TILE_SIZE * 2, CV_8UC3, cv::Scalar(0, 0, 0));
            bool hasAnyTile = false;
            int baseCol = parentCol * 2;
            int baseRow = parentRow * 2;
            for (int dy = 0; dy < 2; ++dy) {
                for (int dx = 0; dx < 2; ++dx) {
                    uint64_t srcKey = encodeKey(baseCol + dx, baseRow + dy);
                    auto it = levels_[sourceLevel].find(srcKey);
                    if (it != levels_[sourceLevel].end() && !it->second.pixels.empty()) {
                        cv::Rect roi(dx * TILE_SIZE, dy * TILE_SIZE, TILE_SIZE, TILE_SIZE);
                        it->second.pixels.copyTo(combined(roi));
                        hasAnyTile = true;
                    }
                }
            }
            if (hasAnyTile)
                work.push_back({parentCol, parentRow, std::move(combined)});
        }
    }  // release shared lock

    // Downsample all — no lock
    std::vector<cv::Mat> thumbnails(work.size());
    for (size_t i = 0; i < work.size(); ++i) {
        cv::resize(work[i].combined, thumbnails[i],
                   cv::Size(TILE_SIZE, TILE_SIZE), 0, 0, cv::INTER_AREA);
    }

    // Write all under one unique lock
    {
        std::unique_lock<std::shared_mutex> wlock(mutex_);
        for (size_t i = 0; i < work.size(); ++i) {
            TileData& parentTd = getOrCreateTile(targetLevel, work[i].parentCol, work[i].parentRow);
            thumbnails[i].copyTo(parentTd.pixels);
            parentTd.dirty = true;
            parentModified.push_back({targetLevel, work[i].parentCol, work[i].parentRow});
        }
    }

    return parentModified;
}

cv::Scalar TilePyramid::computeFrameGain(const cv::Mat& image, int worldX, int worldY) const {
    // Sample ALL overlapping tiles in one pass under a single shared lock.
    // Return a single per-channel gain so the caller can apply a uniform
    // correction to the full frame BEFORE splitting it into tiles.
    cv::Scalar gain(1.0, 1.0, 1.0);
    if (image.empty()) return gain;

    int startCol = worldX / TILE_SIZE;
    int endCol   = (worldX + image.cols - 1) / TILE_SIZE;
    int startRow = worldY / TILE_SIZE;
    int endRow   = (worldY + image.rows - 1) / TILE_SIZE;
    if (worldX < 0) startCol = (worldX - TILE_SIZE + 1) / TILE_SIZE;
    if (worldY < 0) startRow = (worldY - TILE_SIZE + 1) / TILE_SIZE;

    double sumSB = 0, sumSG = 0, sumSR = 0;
    double sumDB = 0, sumDG = 0, sumDR = 0;
    int totalSamples = 0;

    {
        std::shared_lock<std::shared_mutex> rlock(mutex_);
        for (int col = startCol; col <= endCol; ++col) {
            for (int row = startRow; row <= endRow; ++row) {
                uint64_t key = encodeKey(col, row);
                auto it = levels_[0].find(key);
                if (it == levels_[0].end() || it->second.pixels.empty()) continue;

                const cv::Mat& tile = it->second.pixels;

                int tileWorldX = col * TILE_SIZE;
                int tileWorldY = row * TILE_SIZE;

                int ix0 = std::max(tileWorldX, worldX);
                int iy0 = std::max(tileWorldY, worldY);
                int ix1 = std::min(tileWorldX + TILE_SIZE, worldX + image.cols);
                int iy1 = std::min(tileWorldY + TILE_SIZE, worldY + image.rows);
                int iw = ix1 - ix0, ih = iy1 - iy0;
                if (iw <= 0 || ih <= 0) continue;

                int srcX = ix0 - worldX,   srcY = iy0 - worldY;
                int dstX = ix0 - tileWorldX, dstY = iy0 - tileWorldY;

                // Sample at a coarse stride for speed
                int stride = std::max(4, std::min(iw, ih) / 16);
                for (int y = 0; y < ih; y += stride) {
                    const uchar* sp = image.ptr<uchar>(srcY + y) + (srcX * 3);
                    const uchar* dp = tile.ptr<uchar>(dstY + y)  + (dstX * 3);
                    for (int x = 0; x < iw; x += stride) {
                        int i = x * 3;
                        bool srcOk = (sp[i] > 5 || sp[i+1] > 5 || sp[i+2] > 5);
                        bool dstOk = (dp[i] > 5 || dp[i+1] > 5 || dp[i+2] > 5);
                        if (srcOk && dstOk) {
                            sumSB += sp[i];   sumSG += sp[i+1]; sumSR += sp[i+2];
                            sumDB += dp[i];   sumDG += dp[i+1]; sumDR += dp[i+2];
                            ++totalSamples;
                        }
                    }
                }
            }
        }
    }   // release shared lock

    if (totalSamples >= 32) {
        double aB = sumSB / totalSamples, aG = sumSG / totalSamples, aR = sumSR / totalSamples;
        double dB = sumDB / totalSamples, dG = sumDG / totalSamples, dR = sumDR / totalSamples;
        if (aB > 5.0) gain[0] = std::clamp(dB / aB, 0.80, 1.25);
        if (aG > 5.0) gain[1] = std::clamp(dG / aG, 0.80, 1.25);
        if (aR > 5.0) gain[2] = std::clamp(dR / aR, 0.80, 1.25);
    }

    return gain;
}

// ════════════════════════════════════════════════════════════════
// Canvas Region Extraction (for canvas-anchor position correction)
// ════════════════════════════════════════════════════════════════

cv::Mat TilePyramid::getCanvasRegion(int worldX, int worldY, int width, int height) const {
    cv::Mat region(height, width, CV_8UC3, cv::Scalar(0, 0, 0));
    if (width <= 0 || height <= 0) return region;

    std::shared_lock<std::shared_mutex> lock(mutex_);

    int startCol = worldX / TILE_SIZE;
    int startRow = worldY / TILE_SIZE;
    int endCol   = (worldX + width  - 1) / TILE_SIZE;
    int endRow   = (worldY + height - 1) / TILE_SIZE;
    if (worldX < 0) startCol = (worldX - TILE_SIZE + 1) / TILE_SIZE;
    if (worldY < 0) startRow = (worldY - TILE_SIZE + 1) / TILE_SIZE;

    for (int col = startCol; col <= endCol; ++col) {
        for (int row = startRow; row <= endRow; ++row) {
            uint64_t key = encodeKey(col, row);
            auto it = levels_[0].find(key);
            if (it == levels_[0].end() || it->second.pixels.empty()) continue;

            int tileWorldX = col * TILE_SIZE;
            int tileWorldY = row * TILE_SIZE;

            int ix0 = std::max(tileWorldX, worldX);
            int iy0 = std::max(tileWorldY, worldY);
            int ix1 = std::min(tileWorldX + TILE_SIZE, worldX + width);
            int iy1 = std::min(tileWorldY + TILE_SIZE, worldY + height);
            int iw  = ix1 - ix0, ih = iy1 - iy0;
            if (iw <= 0 || ih <= 0) continue;

            int srcX = ix0 - tileWorldX, srcY = iy0 - tileWorldY;
            int dstX = ix0 - worldX,     dstY = iy0 - worldY;

            if (srcX < 0 || srcY < 0 || srcX + iw > TILE_SIZE || srcY + ih > TILE_SIZE) continue;
            if (dstX < 0 || dstY < 0 || dstX + iw > width     || dstY + ih > height)   continue;

            it->second.pixels(cv::Rect(srcX, srcY, iw, ih)).copyTo(
                region(cv::Rect(dstX, dstY, iw, ih)));
        }
    }
    return region;
}

float TilePyramid::getContentFraction(int worldX, int worldY, int width, int height) const {
    if (width <= 0 || height <= 0) return 0.0f;

    std::shared_lock<std::shared_mutex> lock(mutex_);

    int startCol = worldX / TILE_SIZE;
    int startRow = worldY / TILE_SIZE;
    int endCol   = (worldX + width  - 1) / TILE_SIZE;
    int endRow   = (worldY + height - 1) / TILE_SIZE;
    if (worldX < 0) startCol = (worldX - TILE_SIZE + 1) / TILE_SIZE;
    if (worldY < 0) startRow = (worldY - TILE_SIZE + 1) / TILE_SIZE;

    int total = 0, filled = 0;
    for (int col = startCol; col <= endCol; ++col) {
        for (int row = startRow; row <= endRow; ++row) {
            ++total;
            uint64_t key = encodeKey(col, row);
            if (levels_[0].count(key)) ++filled;
        }
    }
    return (total > 0) ? static_cast<float>(filled) / total : 0.0f;
}

// ════════════════════════════════════════════════════════════════

std::vector<TileCoord> TilePyramid::insertImage(const cv::Mat& image, int worldX, int worldY,
                                                double blurScore) {
    if (image.empty()) return {};

    std::vector<TileCoord> allModified = insertIntoLevel0(image, worldX, worldY, blurScore);

    // Generate only first 2 pyramid levels during real-time scanning.
    // Higher levels (2–7) are generated on demand during export.
    // This minimizes cascading overhead for each tile insertion.
    static constexpr int REALTIME_LEVELS = 2;
    std::vector<TileCoord> currentModified = allModified;
    for (int level = 0; level < REALTIME_LEVELS - 1 && !currentModified.empty(); ++level) {
        std::vector<TileCoord> parentModified = generatePyramidLevel(level, currentModified);
        allModified.insert(allModified.end(), parentModified.begin(), parentModified.end());
        currentModified = std::move(parentModified);
    }

    return allModified;
}

const cv::Mat& TilePyramid::getTile(int level, int col, int row) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);

    if (level < 0 || level >= MAX_LEVELS) return emptyTile_;

    uint64_t key = encodeKey(col, row);
    auto it = levels_[level].find(key);
    if (it != levels_[level].end()) {
        return it->second.pixels;
    }
    return emptyTile_;
}

cv::Mat TilePyramid::getTileCopy(int level, int col, int row) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);

    if (level < 0 || level >= MAX_LEVELS) return cv::Mat();

    uint64_t key = encodeKey(col, row);
    auto it = levels_[level].find(key);
    if (it != levels_[level].end() && !it->second.pixels.empty()) {
        return it->second.pixels.clone();  // clone INSIDE the lock
    }
    return cv::Mat();
}

bool TilePyramid::hasTile(int level, int col, int row) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);

    if (level < 0 || level >= MAX_LEVELS) return false;

    uint64_t key = encodeKey(col, row);
    return levels_[level].find(key) != levels_[level].end();
}

std::vector<TileCoord> TilePyramid::queryVisible(
    double viewCenterX, double viewCenterY,
    double viewportW, double viewportH,
    double zoom) const {

    std::shared_lock<std::shared_mutex> lock(mutex_);

    int level = selectLevel(zoom);

    // Fall back to the highest populated level when the ideal level has no tiles.
    // During real-time scanning only levels 0–1 exist (REALTIME_LEVELS = 2), so
    // zooming out past 0.5x would select level 2+ which is empty → blank canvas.
    while (level > 0 && levels_[level].empty()) {
        --level;
    }

    // Scale factor from world coords to this level's tile coords
    int levelScale = 1 << level;  // 2^level
    int tileWorldSize = TILE_SIZE * levelScale;

    // viewportW/H are already in world coordinates (screen pixels / zoom),
    // so just halve them — do NOT divide by zoom again.
    double halfW = viewportW / 2.0;
    double halfH = viewportH / 2.0;
    double minX = viewCenterX - halfW;
    double minY = viewCenterY - halfH;
    double maxX = viewCenterX + halfW;
    double maxY = viewCenterY + halfH;

    // Convert to tile coords at this level (with margin)
    int startCol = static_cast<int>(std::floor(minX / tileWorldSize)) - 1;
    int startRow = static_cast<int>(std::floor(minY / tileWorldSize)) - 1;
    int endCol = static_cast<int>(std::ceil(maxX / tileWorldSize)) + 1;
    int endRow = static_cast<int>(std::ceil(maxY / tileWorldSize)) + 1;

    std::vector<TileCoord> result;
    result.reserve((endCol - startCol + 1) * (endRow - startRow + 1));

    const auto& levelMap = levels_[level];
    for (int col = startCol; col <= endCol; ++col) {
        for (int row = startRow; row <= endRow; ++row) {
            uint64_t key = encodeKey(col, row);
            if (levelMap.find(key) != levelMap.end()) {
                result.push_back({level, col, row});
            }
        }
    }

    return result;
}

void TilePyramid::updateBoundsCache() const {
    if (!boundsDirty_) return;

    for (int lvl = 0; lvl < MAX_LEVELS; ++lvl) {
        auto& b = boundsCache_[lvl];
        b.minCol = INT_MAX;
        b.minRow = INT_MAX;
        b.maxCol = INT_MIN;
        b.maxRow = INT_MIN;
        b.valid = false;

        for (const auto& kv : levels_[lvl]) {
            int col, row;
            decodeKey(kv.first, col, row);
            b.minCol = std::min(b.minCol, col);
            b.minRow = std::min(b.minRow, row);
            b.maxCol = std::max(b.maxCol, col);
            b.maxRow = std::max(b.maxRow, row);
            b.valid = true;
        }
    }

    boundsDirty_ = false;
}

bool TilePyramid::getBounds(int level, int& minCol, int& minRow, int& maxCol, int& maxRow) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);

    if (level < 0 || level >= MAX_LEVELS) return false;

    updateBoundsCache();
    const auto& b = boundsCache_[level];
    if (!b.valid) return false;

    minCol = b.minCol;
    minRow = b.minRow;
    maxCol = b.maxCol;
    maxRow = b.maxRow;
    return true;
}

bool TilePyramid::getWorldBounds(int& minX, int& minY, int& maxX, int& maxY) const {
    int minCol, minRow, maxCol, maxRow;
    if (!getBounds(0, minCol, minRow, maxCol, maxRow)) return false;

    minX = minCol * TILE_SIZE;
    minY = minRow * TILE_SIZE;
    maxX = (maxCol + 1) * TILE_SIZE;
    maxY = (maxRow + 1) * TILE_SIZE;
    return true;
}

size_t TilePyramid::tileCount(int level) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);

    if (level == -1) return totalTiles_.load();

    if (level < 0 || level >= MAX_LEVELS) return 0;
    return levels_[level].size();
}

void TilePyramid::clear() {
    std::unique_lock<std::shared_mutex> lock(mutex_);

    for (auto& levelMap : levels_) {
        levelMap.clear();
    }
    totalTiles_ = 0;
    boundsDirty_ = true;
}

void TilePyramid::iterateTiles(int level, TileIterator callback) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);

    if (level < 0 || level >= MAX_LEVELS) return;

    // Collect and sort by row-major order
    struct TileEntry {
        int col, row;
        const cv::Mat* pixels;
    };
    std::vector<TileEntry> entries;
    entries.reserve(levels_[level].size());

    for (const auto& kv : levels_[level]) {
        int col, row;
        decodeKey(kv.first, col, row);
        entries.push_back({col, row, &kv.second.pixels});
    }

    std::sort(entries.begin(), entries.end(), [](const TileEntry& a, const TileEntry& b) {
        if (a.row != b.row) return a.row < b.row;
        return a.col < b.col;
    });

    for (const auto& e : entries) {
        callback(e.col, e.row, *e.pixels);
    }
}

bool TilePyramid::saveToFile(const std::string& path) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);

    try {
        cv::FileStorage fs(path, cv::FileStorage::WRITE);
        if (!fs.isOpened()) {
            std::cerr << "Cannot open file for writing: " << path << std::endl;
            return false;
        }

        fs << "format" << "PathoCam2";
        fs << "version" << 2;
        fs << "tileSize" << TILE_SIZE;

        // Write each level
        for (int lvl = 0; lvl < MAX_LEVELS; ++lvl) {
            if (levels_[lvl].empty()) continue;

            std::string levelName = "level_" + std::to_string(lvl);
            fs << levelName << "[";

            for (const auto& kv : levels_[lvl]) {
                int col, row;
                decodeKey(kv.first, col, row);

                std::vector<uchar> buf;
                cv::imencode(".png", kv.second.pixels, buf);

                fs << "{";
                fs << "col" << col;
                fs << "row" << row;
                fs << "data" << buf;
                fs << "}";
            }
            fs << "]";
        }

        fs.release();
        std::cout << "Project saved: " << totalTiles_.load() << " tiles to " << path << std::endl;
        return true;
    } catch (const cv::Exception& e) {
        std::cerr << "Error saving project: " << e.what() << std::endl;
        return false;
    }
}

bool TilePyramid::loadFromFile(const std::string& path) {
    std::unique_lock<std::shared_mutex> lock(mutex_);

    try {
        cv::FileStorage fs(path, cv::FileStorage::READ);
        if (!fs.isOpened()) {
            std::cerr << "Cannot open file for reading: " << path << std::endl;
            return false;
        }

        std::string format;
        fs["format"] >> format;
        if (format != "PathoCam2") {
            std::cerr << "Invalid file format: " << format << std::endl;
            return false;
        }

        // Clear existing data
        for (auto& levelMap : levels_) {
            levelMap.clear();
        }
        totalTiles_ = 0;

        for (int lvl = 0; lvl < MAX_LEVELS; ++lvl) {
            std::string levelName = "level_" + std::to_string(lvl);
            cv::FileNode levelNode = fs[levelName];
            if (levelNode.empty()) continue;

            for (const auto& tileNode : levelNode) {
                int col, row;
                tileNode["col"] >> col;
                tileNode["row"] >> row;

                std::vector<uchar> buf;
                tileNode["data"] >> buf;

                cv::Mat pixels = cv::imdecode(buf, cv::IMREAD_COLOR);
                if (!pixels.empty()) {
                    uint64_t key = encodeKey(col, row);
                    TileData td;
                    td.pixels = pixels;
                    td.dirty = true;
                    levels_[lvl][key] = std::move(td);
                    totalTiles_++;
                }
            }
        }

        boundsDirty_ = true;
        fs.release();

        std::cout << "Project loaded: " << totalTiles_.load() << " tiles from " << path << std::endl;
        return true;
    } catch (const cv::Exception& e) {
        std::cerr << "Error loading project: " << e.what() << std::endl;
        return false;
    }
}

} // namespace wsi
