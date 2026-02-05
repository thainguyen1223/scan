#pragma once

#include <opencv2/opencv.hpp>
#include <unordered_map>
#include <utility>
#include <string>

namespace wsi {

// Simple tile identifier (level, x, y)
using TileKey = std::tuple<int, int, int>;

// Hash function for TileKey to use in unordered_map
struct TileKeyHash {
    std::size_t operator()(const TileKey& k) const noexcept {
        auto h1 = std::hash<int>{}(std::get<0>(k));
        auto h2 = std::hash<int>{}(std::get<1>(k));
        auto h3 = std::hash<int>{}(std::get<2>(k));
        return h1 ^ (h2 << 1) ^ (h3 << 2);
    }
};

// Stitching canvas that stores tiles at multiple pyramid levels.
class StitchingCanvas {
public:
    StitchingCanvas(int tileSize = 256);
    ~StitchingCanvas();

    // Insert a warped image into the canvas at the given pyramid level.
    // `offsetX` and `offsetY` are pixel coordinates of the top‑left corner
    // of the warped image in the canvas coordinate system.
    void insertTile(int level, const cv::Mat& warpedImg, int offsetX, int offsetY);

    // Retrieve a tile (creates empty tile if not present).
    cv::Mat getTile(int level, int tileX, int tileY);

    // Export the whole canvas at a given level as a single image (for testing).
    cv::Mat exportLevel(int level) const;

    // Save canvas to file (.pcam format)
    bool saveToFile(const std::string& path) const;

    // Load canvas from file (.pcam format)
    bool loadFromFile(const std::string& path);

    // Clear all tiles
    void clear();

    // Get tile count
    size_t getTileCount() const { return tiles_.size(); }

    // Check if canvas is empty
    bool isEmpty() const { return tiles_.empty(); }

    // Get tile size
    int getTileSize() const { return tileSize_; }

    // Get bounds of tiles at given level (returns bounding box in pixel coordinates)
    // Returns false if no tiles at level
    bool getBounds(int level, int& minX, int& minY, int& maxX, int& maxY) const;

    // Blending settings
    void setBlendingEnabled(bool enabled) { enableBlending_ = enabled; }
    bool isBlendingEnabled() const { return enableBlending_; }
    void setBlendWidth(int width) { blendWidth_ = width; }
    int getBlendWidth() const { return blendWidth_; }

    // Gain compensation settings (brightness equalization)
    void setGainCompensationEnabled(bool enabled) { enableGainCompensation_ = enabled; }
    bool isGainCompensationEnabled() const { return enableGainCompensation_; }

    // Multi-band blending for seamless color transitions
    void setMultiBandBlendingEnabled(bool enabled) { enableMultiBandBlending_ = enabled; }
    bool isMultiBandBlendingEnabled() const { return enableMultiBandBlending_; }
    void setNumBlendBands(int bands) { numBlendBands_ = std::max(1, std::min(6, bands)); }
    int getNumBlendBands() const { return numBlendBands_; }

private:
    // Create feather mask for alpha blending (cached for performance)
    cv::Mat getOrCreateFeatherMask(cv::Size size, int borderWidth);

    // Calculate gain to match brightness with existing tiles
    double calculateGainCompensation(const cv::Mat& newTile, int offsetX, int offsetY, int level);

    // Apply gain compensation to tile
    cv::Mat applyGainCompensation(const cv::Mat& tile, double gain);

    // Multi-band blending using Laplacian pyramids
    void blendMultiBand(cv::Mat& dst, const cv::Mat& src, const cv::Mat& mask, int numBands);

    // Build Laplacian pyramid
    std::vector<cv::Mat> buildLaplacianPyramid(const cv::Mat& img, int levels);

    // Build Gaussian pyramid
    std::vector<cv::Mat> buildGaussianPyramid(const cv::Mat& img, int levels);

    // Reconstruct image from Laplacian pyramid
    cv::Mat reconstructFromLaplacian(const std::vector<cv::Mat>& pyramid);

    int tileSize_;
    std::unordered_map<TileKey, cv::Mat, TileKeyHash> tiles_;

    // Blending parameters
    bool enableBlending_ = true;
    int blendWidth_ = 100;  // Wide blend zone for ToupView-like seamless transitions

    // Gain compensation (brightness equalization)
    bool enableGainCompensation_ = true;
    double referenceGain_ = 1.0;
    bool hasReferenceGain_ = false;

    // Multi-band blending
    bool enableMultiBandBlending_ = true;
    int numBlendBands_ = 4;  // Number of pyramid levels

    // Cached feather mask
    cv::Mat cachedFeatherMask_;
    cv::Size cachedMaskSize_;
    int cachedBlendWidth_ = 0;
};

} // namespace wsi
