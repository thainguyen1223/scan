#pragma once

#include <opencv2/opencv.hpp>
#include <string>
#include <list>
#include <unordered_map>
#include <mutex>

namespace wsi {

// LRU cache for image tiles
class TileCache {
public:
    struct TileKey {
        std::string imageId;
        int level;
        int x;
        int y;

        bool operator==(const TileKey& other) const {
            return imageId == other.imageId &&
                   level == other.level &&
                   x == other.x &&
                   y == other.y;
        }
    };

    struct TileKeyHash {
        size_t operator()(const TileKey& key) const {
            size_t h1 = std::hash<std::string>{}(key.imageId);
            size_t h2 = std::hash<int>{}(key.level);
            size_t h3 = std::hash<int>{}(key.x);
            size_t h4 = std::hash<int>{}(key.y);
            return h1 ^ (h2 << 1) ^ (h3 << 2) ^ (h4 << 3);
        }
    };

    explicit TileCache(size_t maxSize = 1000);
    ~TileCache();

    // Get tile from cache, returns empty Mat if not found
    cv::Mat get(const TileKey& key);

    // Put tile in cache
    void put(const TileKey& key, const cv::Mat& tile);

    // Check if tile exists
    bool contains(const TileKey& key);

    // Clear cache
    void clear();

    // Clear tiles for specific image
    void clearImage(const std::string& imageId);

    // Get cache statistics
    size_t size() const;
    size_t maxSize() const;
    size_t hits() const;
    size_t misses() const;
    double hitRate() const;

private:
    size_t maxSize_;
    mutable std::mutex mutex_;

    // LRU list - most recently used at front
    std::list<TileKey> lruList_;

    // Map from key to (iterator in lru list, tile data)
    std::unordered_map<TileKey, std::pair<std::list<TileKey>::iterator, cv::Mat>, TileKeyHash> cache_;

    // Statistics
    size_t hits_ = 0;
    size_t misses_ = 0;

    void evict();
};

} // namespace wsi
