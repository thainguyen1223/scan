#include "stitching_canvas.h"
#include <opencv2/imgproc.hpp>
#include <opencv2/imgcodecs.hpp>
#include <climits>
#include <fstream>
#include <iostream>

namespace wsi {

StitchingCanvas::StitchingCanvas(int tileSize) : tileSize_(tileSize) {}

StitchingCanvas::~StitchingCanvas() {}

void StitchingCanvas::insertTile(int level, const cv::Mat& warpedImg, int offsetX, int offsetY) {
    if (warpedImg.empty()) return;

    // Apply gain compensation if enabled
    cv::Mat processedImg = warpedImg;
    if (enableGainCompensation_) {
        double gain = calculateGainCompensation(warpedImg, offsetX, offsetY, level);
        if (std::abs(gain - 1.0) > 0.01) {
            processedImg = applyGainCompensation(warpedImg, gain);
        }
    }

    // Get cached feather mask for blending (soft edges)
    cv::Mat featherMask = getOrCreateFeatherMask(processedImg.size(), blendWidth_);

    // Determine tile coordinates covering the warped image
    int startTileX = offsetX / tileSize_;
    int startTileY = offsetY / tileSize_;
    int endTileX = (offsetX + processedImg.cols - 1) / tileSize_;
    int endTileY = (offsetY + processedImg.rows - 1) / tileSize_;

    for (int tx = startTileX; tx <= endTileX; ++tx) {
        for (int ty = startTileY; ty <= endTileY; ++ty) {
            // Tile bounds in canvas coordinates
            int tileStartX = tx * tileSize_;
            int tileStartY = ty * tileSize_;
            int tileEndX = tileStartX + tileSize_;
            int tileEndY = tileStartY + tileSize_;

            // Image bounds in canvas coordinates
            int imgStartX = offsetX;
            int imgStartY = offsetY;
            int imgEndX = offsetX + processedImg.cols;
            int imgEndY = offsetY + processedImg.rows;

            // Intersection in canvas coordinates
            int intersectStartX = std::max(tileStartX, imgStartX);
            int intersectStartY = std::max(tileStartY, imgStartY);
            int intersectEndX = std::min(tileEndX, imgEndX);
            int intersectEndY = std::min(tileEndY, imgEndY);

            int intersectW = intersectEndX - intersectStartX;
            int intersectH = intersectEndY - intersectStartY;

            if (intersectW <= 0 || intersectH <= 0) continue;

            // Source ROI in image coordinates
            int srcX = intersectStartX - imgStartX;
            int srcY = intersectStartY - imgStartY;
            cv::Rect srcRoi(srcX, srcY, intersectW, intersectH);

            // Destination ROI in tile coordinates
            int dstX = intersectStartX - tileStartX;
            int dstY = intersectStartY - tileStartY;
            cv::Rect dstRoi(dstX, dstY, intersectW, intersectH);

            // Validate ROIs
            if (srcX < 0 || srcY < 0 || srcX + intersectW > processedImg.cols || srcY + intersectH > processedImg.rows) continue;
            if (dstX < 0 || dstY < 0 || dstX + intersectW > tileSize_ || dstY + intersectH > tileSize_) continue;

            TileKey key = std::make_tuple(level, tx, ty);
            cv::Mat& tile = tiles_[key];
            if (tile.empty()) {
                tile = cv::Mat::zeros(tileSize_, tileSize_, processedImg.type());
            }

            // Apply blending
            if (enableBlending_) {
                cv::Mat srcRegion = processedImg(srcRoi);
                cv::Mat dstRegion = tile(dstRoi);
                cv::Mat maskRegion = featherMask(srcRoi);

                // Check if destination is empty (all black)
                cv::Scalar dstSum = cv::sum(dstRegion);
                bool dstEmpty = (dstSum[0] + dstSum[1] + dstSum[2]) < 1.0;

                if (dstEmpty) {
                    // Just copy if destination is empty
                    srcRegion.copyTo(dstRegion);
                } else if (enableMultiBandBlending_ && intersectW >= 32 && intersectH >= 32) {
                    // Use multi-band blending for larger regions
                    blendMultiBand(dstRegion, srcRegion, maskRegion, numBlendBands_);
                } else {
                    // Fast alpha blending for smaller regions
                    cv::Mat mask3ch;
                    cv::merge(std::vector<cv::Mat>{maskRegion, maskRegion, maskRegion}, mask3ch);

                    cv::Mat srcFloat, dstFloat;
                    srcRegion.convertTo(srcFloat, CV_32FC3);
                    dstRegion.convertTo(dstFloat, CV_32FC3);

                    cv::Mat result;
                    cv::multiply(srcFloat, mask3ch, srcFloat);
                    cv::subtract(cv::Scalar(1.0, 1.0, 1.0), mask3ch, mask3ch);
                    cv::multiply(dstFloat, mask3ch, dstFloat);
                    cv::add(srcFloat, dstFloat, result);

                    result.convertTo(dstRegion, CV_8UC3);
                }
            } else {
                // Simple copy without blending
                processedImg(srcRoi).copyTo(tile(dstRoi));
            }
        }
    }
}

cv::Mat StitchingCanvas::getOrCreateFeatherMask(cv::Size size, int borderWidth) {
    // Return cached mask if parameters match
    if (!cachedFeatherMask_.empty() &&
        cachedMaskSize_ == size &&
        cachedBlendWidth_ == borderWidth) {
        return cachedFeatherMask_;
    }

    // Create new mask
    cv::Mat mask(size, CV_32F, cv::Scalar(1.0f));

    if (borderWidth > 0) {
        // Create soft edges on all sides using vectorized operations for speed
        for (int y = 0; y < size.height; ++y) {
            float* rowPtr = mask.ptr<float>(y);
            for (int x = 0; x < size.width; ++x) {
                // Distance from edges
                int distLeft = x;
                int distRight = size.width - 1 - x;
                int distTop = y;
                int distBottom = size.height - 1 - y;

                int minDist = std::min({distLeft, distRight, distTop, distBottom});

                if (minDist < borderWidth) {
                    float alpha = static_cast<float>(minDist) / borderWidth;
                    // Smooth transition using cosine
                    rowPtr[x] = 0.5f * (1.0f - std::cos(alpha * 3.14159f));
                }
            }
        }
    }

    // Cache the mask
    cachedFeatherMask_ = mask;
    cachedMaskSize_ = size;
    cachedBlendWidth_ = borderWidth;

    return mask;
}

double StitchingCanvas::calculateGainCompensation(const cv::Mat& newTile, int offsetX, int offsetY, int level) {
    if (tiles_.empty()) {
        // First tile - set as reference
        cv::Scalar mean = cv::mean(newTile);
        referenceGain_ = (mean[0] + mean[1] + mean[2]) / 3.0;
        hasReferenceGain_ = true;
        return 1.0;
    }

    // Find overlapping region with existing tiles
    int startTileX = offsetX / tileSize_;
    int startTileY = offsetY / tileSize_;
    int endTileX = (offsetX + newTile.cols - 1) / tileSize_;
    int endTileY = (offsetY + newTile.rows - 1) / tileSize_;

    double totalOverlapMeanNew = 0;
    double totalOverlapMeanExisting = 0;
    int overlapCount = 0;

    for (int tx = startTileX; tx <= endTileX; ++tx) {
        for (int ty = startTileY; ty <= endTileY; ++ty) {
            TileKey key = std::make_tuple(level, tx, ty);
            auto it = tiles_.find(key);
            if (it == tiles_.end() || it->second.empty()) continue;

            const cv::Mat& existingTile = it->second;

            // Calculate intersection
            int tileStartX = tx * tileSize_;
            int tileStartY = ty * tileSize_;

            int intersectStartX = std::max(tileStartX, offsetX);
            int intersectStartY = std::max(tileStartY, offsetY);
            int intersectEndX = std::min(tileStartX + tileSize_, offsetX + newTile.cols);
            int intersectEndY = std::min(tileStartY + tileSize_, offsetY + newTile.rows);

            int intersectW = intersectEndX - intersectStartX;
            int intersectH = intersectEndY - intersectStartY;

            if (intersectW <= 10 || intersectH <= 10) continue;

            // ROIs for comparison
            cv::Rect newRoi(intersectStartX - offsetX, intersectStartY - offsetY, intersectW, intersectH);
            cv::Rect existingRoi(intersectStartX - tileStartX, intersectStartY - tileStartY, intersectW, intersectH);

            // Validate ROIs
            if (newRoi.x < 0 || newRoi.y < 0 || newRoi.x + newRoi.width > newTile.cols ||
                newRoi.y + newRoi.height > newTile.rows) continue;
            if (existingRoi.x < 0 || existingRoi.y < 0 || existingRoi.x + existingRoi.width > existingTile.cols ||
                existingRoi.y + existingRoi.height > existingTile.rows) continue;

            cv::Mat newRegion = newTile(newRoi);
            cv::Mat existingRegion = existingTile(existingRoi);

            // Check if existing region has content (not black)
            cv::Scalar existingSum = cv::sum(existingRegion);
            if (existingSum[0] + existingSum[1] + existingSum[2] < 100) continue;

            // Calculate mean brightness in overlap
            cv::Scalar newMean = cv::mean(newRegion);
            cv::Scalar existingMean = cv::mean(existingRegion);

            double newBrightness = (newMean[0] + newMean[1] + newMean[2]) / 3.0;
            double existingBrightness = (existingMean[0] + existingMean[1] + existingMean[2]) / 3.0;

            if (newBrightness > 10 && existingBrightness > 10) {
                totalOverlapMeanNew += newBrightness;
                totalOverlapMeanExisting += existingBrightness;
                overlapCount++;
            }
        }
    }

    if (overlapCount > 0 && totalOverlapMeanNew > 0) {
        double avgNew = totalOverlapMeanNew / overlapCount;
        double avgExisting = totalOverlapMeanExisting / overlapCount;

        // Calculate gain to match existing brightness
        double gain = avgExisting / avgNew;

        // Clamp gain to reasonable range to avoid extreme adjustments
        gain = std::max(0.7, std::min(1.4, gain));
        return gain;
    }

    return 1.0;
}

cv::Mat StitchingCanvas::applyGainCompensation(const cv::Mat& tile, double gain) {
    cv::Mat result;
    tile.convertTo(result, -1, gain, 0);
    return result;
}

void StitchingCanvas::blendMultiBand(cv::Mat& dst, const cv::Mat& src, const cv::Mat& mask, int numBands) {
    if (src.empty() || dst.empty() || mask.empty()) return;
    if (src.size() != dst.size() || src.size() != mask.size()) return;

    // Ensure minimum size for pyramid
    int minDim = std::min(src.cols, src.rows);
    int maxBands = static_cast<int>(std::log2(minDim)) - 2;
    numBands = std::min(numBands, std::max(1, maxBands));

    // Convert to float
    cv::Mat srcFloat, dstFloat;
    src.convertTo(srcFloat, CV_32FC3, 1.0 / 255.0);
    dst.convertTo(dstFloat, CV_32FC3, 1.0 / 255.0);

    // Build Laplacian pyramids
    std::vector<cv::Mat> srcPyr = buildLaplacianPyramid(srcFloat, numBands);
    std::vector<cv::Mat> dstPyr = buildLaplacianPyramid(dstFloat, numBands);

    // Build Gaussian pyramid for mask
    std::vector<cv::Mat> maskPyr = buildGaussianPyramid(mask, numBands);

    // Blend at each level
    std::vector<cv::Mat> blendedPyr(srcPyr.size());
    for (size_t i = 0; i < srcPyr.size(); ++i) {
        cv::Mat mask3ch;
        cv::merge(std::vector<cv::Mat>{maskPyr[i], maskPyr[i], maskPyr[i]}, mask3ch);

        // Ensure sizes match
        if (srcPyr[i].size() != dstPyr[i].size() || srcPyr[i].size() != mask3ch.size()) {
            cv::resize(mask3ch, mask3ch, srcPyr[i].size());
            if (dstPyr[i].size() != srcPyr[i].size()) {
                cv::resize(dstPyr[i], dstPyr[i], srcPyr[i].size());
            }
        }

        // Blend: result = src * mask + dst * (1 - mask)
        cv::Mat invMask;
        cv::subtract(cv::Scalar(1.0, 1.0, 1.0), mask3ch, invMask);

        cv::Mat srcWeighted, dstWeighted;
        cv::multiply(srcPyr[i], mask3ch, srcWeighted);
        cv::multiply(dstPyr[i], invMask, dstWeighted);

        blendedPyr[i] = srcWeighted + dstWeighted;
    }

    // Reconstruct from blended pyramid
    cv::Mat result = reconstructFromLaplacian(blendedPyr);

    // Convert back to 8-bit and copy to destination
    result.convertTo(dst, CV_8UC3, 255.0);
}

std::vector<cv::Mat> StitchingCanvas::buildLaplacianPyramid(const cv::Mat& img, int levels) {
    std::vector<cv::Mat> pyramid;
    std::vector<cv::Mat> gaussian = buildGaussianPyramid(img, levels);

    for (int i = 0; i < levels; ++i) {
        cv::Mat expanded;
        cv::pyrUp(gaussian[i + 1], expanded, gaussian[i].size());
        cv::Mat laplacian = gaussian[i] - expanded;
        pyramid.push_back(laplacian);
    }

    // Add the smallest Gaussian level
    pyramid.push_back(gaussian[levels]);

    return pyramid;
}

std::vector<cv::Mat> StitchingCanvas::buildGaussianPyramid(const cv::Mat& img, int levels) {
    std::vector<cv::Mat> pyramid;
    pyramid.push_back(img.clone());

    for (int i = 0; i < levels; ++i) {
        cv::Mat down;
        cv::pyrDown(pyramid.back(), down);
        pyramid.push_back(down);
    }

    return pyramid;
}

cv::Mat StitchingCanvas::reconstructFromLaplacian(const std::vector<cv::Mat>& pyramid) {
    if (pyramid.empty()) return cv::Mat();

    cv::Mat result = pyramid.back().clone();

    for (int i = static_cast<int>(pyramid.size()) - 2; i >= 0; --i) {
        cv::Mat expanded;
        cv::pyrUp(result, expanded, pyramid[i].size());
        result = expanded + pyramid[i];
    }

    // Clamp values to valid range
    cv::threshold(result, result, 0, 0, cv::THRESH_TOZERO);
    cv::threshold(result, result, 1.0, 1.0, cv::THRESH_TRUNC);

    return result;
}

cv::Mat StitchingCanvas::getTile(int level, int tileX, int tileY) {
    TileKey key = std::make_tuple(level, tileX, tileY);
    auto it = tiles_.find(key);
    if (it != tiles_.end()) {
        return it->second.clone();
    }
    // Return empty black tile if not present
    return cv::Mat::zeros(tileSize_, tileSize_, CV_8UC3);
}

cv::Mat StitchingCanvas::exportLevel(int level) const {
    // Determine bounding box of all tiles at this level
    int minX = INT_MAX, minY = INT_MAX, maxX = INT_MIN, maxY = INT_MIN;
    for (const auto& kv : tiles_) {
        int lvl, tx, ty;
        std::tie(lvl, tx, ty) = kv.first;
        if (lvl != level) continue;
        minX = std::min(minX, tx);
        minY = std::min(minY, ty);
        maxX = std::max(maxX, tx);
        maxY = std::max(maxY, ty);
    }
    if (minX == INT_MAX) return cv::Mat(); // No tiles
    
    int width = (maxX - minX + 1) * tileSize_;
    int height = (maxY - minY + 1) * tileSize_;
    
    // MEMORY SAFETY: For very large canvases, return downscaled version
    // This is handled by the caller (getPreviewWithOrigin) which knows the target size
    // Here we try to allocate full size, if it fails, we return smaller version
    const long long MAX_PIXELS = 20000LL * 20000LL;  // ~1.2GB for RGB
    long long totalPixels = static_cast<long long>(width) * height;
    
    double exportScale = 1.0;
    int exportWidth = width;
    int exportHeight = height;
    
    if (totalPixels > MAX_PIXELS) {
        // Need to downscale to fit in memory
        exportScale = std::sqrt(static_cast<double>(MAX_PIXELS) / totalPixels);
        exportWidth = static_cast<int>(width * exportScale);
        exportHeight = static_cast<int>(height * exportScale);
    }
    
    cv::Mat canvas;
    try {
        canvas = cv::Mat::zeros(exportHeight, exportWidth, CV_8UC3);
    } catch (...) {
        // Allocation failed, try smaller
        exportScale *= 0.5;
        exportWidth = static_cast<int>(width * exportScale);
        exportHeight = static_cast<int>(height * exportScale);
        try {
            canvas = cv::Mat::zeros(exportHeight, exportWidth, CV_8UC3);
        } catch (...) {
            return cv::Mat(); // Give up
        }
    }
    
    if (canvas.empty()) return cv::Mat();
    
    for (const auto& kv : tiles_) {
        int lvl, tx, ty;
        std::tie(lvl, tx, ty) = kv.first;
        if (lvl != level) continue;
        
        cv::Mat tile = kv.second;
        if (tile.empty()) continue;
        
        if (exportScale < 1.0) {
            // Downscale tile before placing
            cv::Mat scaledTile;
            int scaledTileW = static_cast<int>(tileSize_ * exportScale);
            int scaledTileH = static_cast<int>(tileSize_ * exportScale);
            if (scaledTileW < 1 || scaledTileH < 1) continue;
            cv::resize(tile, scaledTile, cv::Size(scaledTileW, scaledTileH), 0, 0, cv::INTER_AREA);
            
            int x = static_cast<int>((tx - minX) * tileSize_ * exportScale);
            int y = static_cast<int>((ty - minY) * tileSize_ * exportScale);
            
            // Ensure ROI stays within bounds
            int copyW = std::min(scaledTileW, exportWidth - x);
            int copyH = std::min(scaledTileH, exportHeight - y);
            if (copyW > 0 && copyH > 0 && x >= 0 && y >= 0) {
                scaledTile(cv::Rect(0, 0, copyW, copyH)).copyTo(
                    canvas(cv::Rect(x, y, copyW, copyH))
                );
            }
        } else {
            int x = (tx - minX) * tileSize_;
            int y = (ty - minY) * tileSize_;
            tile.copyTo(canvas(cv::Rect(x, y, tileSize_, tileSize_)));
        }
    }
    return canvas;
}

void StitchingCanvas::clear() {
    tiles_.clear();
    // Reset gain compensation state
    hasReferenceGain_ = false;
    referenceGain_ = 1.0;
}

bool StitchingCanvas::getBounds(int level, int& minX, int& minY, int& maxX, int& maxY) const {
    int minTileX = INT_MAX, minTileY = INT_MAX;
    int maxTileX = INT_MIN, maxTileY = INT_MIN;

    for (const auto& kv : tiles_) {
        int lvl, tx, ty;
        std::tie(lvl, tx, ty) = kv.first;
        if (lvl != level) continue;

        minTileX = std::min(minTileX, tx);
        minTileY = std::min(minTileY, ty);
        maxTileX = std::max(maxTileX, tx);
        maxTileY = std::max(maxTileY, ty);
    }

    if (minTileX == INT_MAX) return false;

    // Convert to pixel coordinates
    minX = minTileX * tileSize_;
    minY = minTileY * tileSize_;
    maxX = (maxTileX + 1) * tileSize_;
    maxY = (maxTileY + 1) * tileSize_;

    return true;
}

bool StitchingCanvas::saveToFile(const std::string& path) const {
    try {
        cv::FileStorage fs(path, cv::FileStorage::WRITE);
        if (!fs.isOpened()) {
            std::cerr << "Cannot open file for writing: " << path << std::endl;
            return false;
        }

        // Write header
        fs << "format" << "PathoCam";
        fs << "version" << 1;
        fs << "tileSize" << tileSize_;
        fs << "tileCount" << static_cast<int>(tiles_.size());

        // Write tiles
        fs << "tiles" << "[";
        for (const auto& kv : tiles_) {
            int level, tx, ty;
            std::tie(level, tx, ty) = kv.first;
            const cv::Mat& tile = kv.second;

            fs << "{";
            fs << "level" << level;
            fs << "x" << tx;
            fs << "y" << ty;

            // Encode tile as PNG for compression
            std::vector<uchar> buf;
            cv::imencode(".png", tile, buf);
            fs << "data" << buf;
            fs << "}";
        }
        fs << "]";

        fs.release();
        std::cout << "Project saved: " << tiles_.size() << " tiles to " << path << std::endl;
        return true;
    } catch (const cv::Exception& e) {
        std::cerr << "Error saving project: " << e.what() << std::endl;
        return false;
    }
}

bool StitchingCanvas::loadFromFile(const std::string& path) {
    try {
        cv::FileStorage fs(path, cv::FileStorage::READ);
        if (!fs.isOpened()) {
            std::cerr << "Cannot open file for reading: " << path << std::endl;
            return false;
        }

        // Verify format
        std::string format;
        fs["format"] >> format;
        if (format != "PathoCam") {
            std::cerr << "Invalid file format: " << format << std::endl;
            return false;
        }

        int version;
        fs["version"] >> version;
        if (version > 1) {
            std::cerr << "Unsupported file version: " << version << std::endl;
            return false;
        }

        // Clear existing tiles
        tiles_.clear();

        fs["tileSize"] >> tileSize_;

        // Read tiles
        cv::FileNode tilesNode = fs["tiles"];
        for (const auto& tileNode : tilesNode) {
            int level, tx, ty;
            tileNode["level"] >> level;
            tileNode["x"] >> tx;
            tileNode["y"] >> ty;

            std::vector<uchar> buf;
            tileNode["data"] >> buf;

            cv::Mat tile = cv::imdecode(buf, cv::IMREAD_COLOR);
            if (!tile.empty()) {
                TileKey key = std::make_tuple(level, tx, ty);
                tiles_[key] = tile;
            }
        }

        fs.release();
        std::cout << "Project loaded: " << tiles_.size() << " tiles from " << path << std::endl;
        return true;
    } catch (const cv::Exception& e) {
        std::cerr << "Error loading project: " << e.what() << std::endl;
        return false;
    }
}

} // namespace wsi
