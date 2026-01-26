#include "tile_cache.h"

namespace wsi {

TileCache::TileCache(size_t maxSize) : maxSize_(maxSize) {}

TileCache::~TileCache() = default;

cv::Mat TileCache::get(const TileKey& key) {
    std::lock_guard<std::mutex> lock(mutex_);

    auto it = cache_.find(key);
    if (it == cache_.end()) {
        misses_++;
        return cv::Mat();
    }

    hits_++;

    // Move to front of LRU list
    lruList_.erase(it->second.first);
    lruList_.push_front(key);
    it->second.first = lruList_.begin();

    return it->second.second.clone();
}

void TileCache::put(const TileKey& key, const cv::Mat& tile) {
    std::lock_guard<std::mutex> lock(mutex_);

    auto it = cache_.find(key);
    if (it != cache_.end()) {
        // Update existing entry
        lruList_.erase(it->second.first);
        lruList_.push_front(key);
        it->second.first = lruList_.begin();
        it->second.second = tile.clone();
        return;
    }

    // Evict if necessary
    while (cache_.size() >= maxSize_) {
        evict();
    }

    // Insert new entry
    lruList_.push_front(key);
    cache_[key] = {lruList_.begin(), tile.clone()};
}

bool TileCache::contains(const TileKey& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    return cache_.find(key) != cache_.end();
}

void TileCache::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    cache_.clear();
    lruList_.clear();
}

void TileCache::clearImage(const std::string& imageId) {
    std::lock_guard<std::mutex> lock(mutex_);

    auto it = lruList_.begin();
    while (it != lruList_.end()) {
        if (it->imageId == imageId) {
            cache_.erase(*it);
            it = lruList_.erase(it);
        } else {
            ++it;
        }
    }
}

size_t TileCache::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cache_.size();
}

size_t TileCache::maxSize() const {
    return maxSize_;
}

size_t TileCache::hits() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return hits_;
}

size_t TileCache::misses() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return misses_;
}

double TileCache::hitRate() const {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t total = hits_ + misses_;
    return total > 0 ? static_cast<double>(hits_) / total : 0.0;
}

void TileCache::evict() {
    if (lruList_.empty()) return;

    // Remove least recently used (back of list)
    const TileKey& key = lruList_.back();
    cache_.erase(key);
    lruList_.pop_back();
}

} // namespace wsi
