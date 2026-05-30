#pragma once

#include <opencv2/core.hpp>
#include <shared_mutex>
#include <unordered_map>
#include <array>
#include <vector>
#include <functional>
#include <atomic>
#include <string>

namespace wsi {

struct TileCoord {
    int level = 0;
    int col = 0;
    int row = 0;

    bool operator==(const TileCoord& other) const {
        return level == other.level && col == other.col && row == other.row;
    }
};

class TilePyramid {
public:
    static constexpr int TILE_SIZE = 256;
    static constexpr int MAX_LEVELS = 8;

    TilePyramid();
    ~TilePyramid();

    // Insert a full-resolution image at pixel offset (worldX, worldY).
    // Splits into 256x256 tiles, applies feather blending, generates pyramid levels.
    // blurScore: Laplacian variance of this frame — tiles are only overwritten when the
    //            new frame is sharper (higher blurScore) than the previously stored frame.
    //            Pass 0.0 to disable the sharpness gate (always write).
    // Returns list of all modified tile coords (for GPU texture upload).
    std::vector<TileCoord> insertImage(const cv::Mat& image, int worldX, int worldY,
                                       double blurScore = 0.0);

    // Get a single tile (const reference, NO clone).
    // Returns empty Mat if tile doesn't exist.
    // WARNING: reference is only valid while the caller holds the pyramid mutex.
    const cv::Mat& getTile(int level, int col, int row) const;

    // Thread-safe copy: returns a cloned cv::Mat while holding the shared lock.
    // Use this in the render thread to avoid a dangling-reference race when the
    // stitcher thread causes the internal unordered_map to rehash (moving/freeing
    // TileData objects) between getTile() releasing the lock and the caller
    // finishing its read.
    cv::Mat getTileCopy(int level, int col, int row) const;
    bool hasTile(int level, int col, int row) const;

    // Query which tiles are visible in a viewport at given zoom.
    // Returns tile coords at the appropriate pyramid level.
    std::vector<TileCoord> queryVisible(
        double viewCenterX, double viewCenterY,
        double viewportW, double viewportH,
        double zoom) const;

    // Get bounding box at a given level (in tile grid coords)
    bool getBounds(int level, int& minCol, int& minRow, int& maxCol, int& maxRow) const;

    // Get world-pixel bounding box
    bool getWorldBounds(int& minX, int& minY, int& maxX, int& maxY) const;

    // Tile count (-1 = all levels)
    size_t tileCount(int level = -1) const;
    bool isEmpty() const { return totalTiles_.load() == 0; }
    int getTileSize() const { return TILE_SIZE; }

    // Clear all tiles
    void clear();

    // Save/Load (.pcam2 format)
    bool saveToFile(const std::string& path) const;
    bool loadFromFile(const std::string& path);

    // Iterate tiles in row-major order (for OME-TIFF export)
    using TileIterator = std::function<void(int col, int row, const cv::Mat& tile)>;
    void iterateTiles(int level, TileIterator callback) const;

    // Select best pyramid level for a given zoom factor
    static int selectLevel(double zoom);

    // Canvas region extraction — used for canvas-anchor position correction
    // Returns a BGR image of the canvas at (worldX, worldY) with given size.
    // Pixels outside the scanned area are black (zero).
    cv::Mat getCanvasRegion(int worldX, int worldY, int width, int height) const;

    // Returns fraction [0,1] of 256px tiles that exist in the given world region.
    // Used to decide whether canvas-anchor correlation is worth attempting.
    float getContentFraction(int worldX, int worldY, int width, int height) const;

private:
    struct TileData {
        cv::Mat pixels;         // TILE_SIZE x TILE_SIZE, CV_8UC3
        bool dirty = false;     // Needs GPU re-upload
        double blurScore = 0.0; // Sharpness (Laplacian variance) of best frame written here
    };

    // Encode col/row into single uint64 key
    static uint64_t encodeKey(int col, int row) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(col)) << 32)
             | static_cast<uint64_t>(static_cast<uint32_t>(row));
    }

    static void decodeKey(uint64_t key, int& col, int& row) {
        col = static_cast<int>(static_cast<uint32_t>(key >> 32));
        row = static_cast<int>(static_cast<uint32_t>(key & 0xFFFFFFFF));
    }

    // Internal: insert a region into level-0 tiles with feather blending
    std::vector<TileCoord> insertIntoLevel0(const cv::Mat& image, int worldX, int worldY,
                                            double blurScore);

public:
    // Compute frame-level gain correction by sampling ALL overlapping tiles.
    // Returns per-channel gains (BGR). Call before insertImage() to apply
    // uniform gain to the entire frame (avoids per-tile brightness inconsistency).
    cv::Scalar computeFrameGain(const cv::Mat& image, int worldX, int worldY) const;

private:
    // Internal: generate pyramid level N+1 from modified tiles at level N
    std::vector<TileCoord> generatePyramidLevel(int sourceLevel, const std::vector<TileCoord>& modifiedTiles);

    // Internal: blend source into existing tile at overlap
    void blendIntoTile(cv::Mat& tile, const cv::Mat& source,
                       int offsetInTileX, int offsetInTileY);

    // Get or create a tile at given level/col/row
    TileData& getOrCreateTile(int level, int col, int row);

    // Feather mask cache
    cv::Mat featherMask_;
    cv::Size lastMaskSize_;
    int featherBorder_ = 4;     // Near-zero feather: only 4px blend at frame edges (black→content).
                                // The 988px center of every frame is always hard-copied, never blended.
                                // Raising this (e.g. to 60) was the primary cause of cumulative blur:
                                // the 60px leading edge of each new frame blended over the sharp
                                // hard-copy content of the previous frame in the overlap zone.
    cv::Mat getFeatherMask(cv::Size size);

    // Circular FOV mask (set once after first FOV detection)
    cv::Mat fovMask_;
    cv::Mat combinedMask_;          // featherMask_ * fovMask_ (cached)
    cv::Size combinedMaskSize_;
public:
    // Set circular FOV alpha mask. Called once by StitcherPipeline after
    // first successful FOV crop. The mask is CV_32F, same size as cropped
    // frames, values 0.0 (black corners) to 1.0 (inside circle).
    void setFOVMask(const cv::Mat& mask);
private:

    // Per-level tile storage
    std::array<std::unordered_map<uint64_t, TileData>, MAX_LEVELS> levels_;

    // Bounds cache per level
    struct LevelBounds {
        int minCol = INT_MAX, minRow = INT_MAX;
        int maxCol = INT_MIN, maxRow = INT_MIN;
        bool valid = false;
    };
    mutable std::array<LevelBounds, MAX_LEVELS> boundsCache_;
    mutable bool boundsDirty_ = true;
    void updateBoundsCache() const;

    // Empty tile returned for missing tiles
    static const cv::Mat emptyTile_;

    std::atomic<size_t> totalTiles_{0};
    mutable std::shared_mutex mutex_;
};

} // namespace wsi
