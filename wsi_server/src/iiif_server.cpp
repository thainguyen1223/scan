#include "iiif_server.h"
#include "tile_cache.h"
#include <httplib.h>
#include <opencv2/opencv.hpp>
#include <tiffio.h>
#include <thread>
#include <atomic>
#include <iostream>
#include <fstream>
#include <sstream>
#include <regex>
#include <filesystem>
#include <iomanip>

namespace wsi {

// Image information structure
struct ImageInfo {
    std::string id;
    std::string path;
    int width = 0;
    int height = 0;
    int tileWidth = 256;
    int tileHeight = 256;
    int numLevels = 1;
    std::vector<std::pair<int, int>> levelDimensions;  // width, height per level
    std::vector<bool> levelIsTiled;   // whether each level is tiled
    std::vector<uint16_t> levelCompression; // compression per level
    std::vector<uint16_t> levelDirectoryIndex; // actual TIFF directory for each pyramid level
    std::vector<std::pair<int, int>> levelTileSize; // per-level tile dimensions
    std::vector<double> levelScaleFactors; // actual scale factor for each level
};

// Thread-safe TIFF handle pool - avoids open/close per tile
class TiffHandlePool {
public:
    TIFF* acquire(const std::string& path) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto& pool = handles_[path];
        if (!pool.empty()) {
            TIFF* tif = pool.back();
            pool.pop_back();
            return tif;
        }
        return TIFFOpen(path.c_str(), "r");
    }

    void release(const std::string& path, TIFF* tif) {
        if (!tif) return;
        std::lock_guard<std::mutex> lock(mutex_);
        auto& pool = handles_[path];
        if (pool.size() < 8) { // Keep up to 8 handles per file (matches thread pool)
            pool.push_back(tif);
        } else {
            TIFFClose(tif);
        }
    }

    ~TiffHandlePool() {
        for (auto& [path, pool] : handles_) {
            for (auto* tif : pool) TIFFClose(tif);
        }
    }
private:
    std::mutex mutex_;
    std::unordered_map<std::string, std::vector<TIFF*>> handles_;
};

class IIIFServer::Impl {
public:
    Config config_;
    std::unique_ptr<httplib::Server> server_;
    std::unique_ptr<TileCache> cache_;
    TiffHandlePool tiffPool_;
    std::unordered_map<std::string, ImageInfo> images_;
    mutable std::mutex imagesMutex_;
    std::atomic<bool> running_{false};
    std::thread serverThread_;

    Impl() : cache_(std::make_unique<TileCache>(5000)) {} // 5000 tile cache

    ~Impl() {
        stop();
    }

    void stop() {
        if (running_ && server_) {
            server_->stop();
            running_ = false;
            if (serverThread_.joinable()) {
                serverThread_.join();
            }
        }
    }

    // Parse IIIF region parameter
    bool parseRegion(const std::string& region, const ImageInfo& info, int level,
                     int& x, int& y, int& w, int& h) {
        int levelWidth = info.levelDimensions[level].first;
        int levelHeight = info.levelDimensions[level].second;

        if (region == "full") {
            x = 0; y = 0;
            w = levelWidth;
            h = levelHeight;
            return true;
        }

        if (region == "square") {
            int size = std::min(levelWidth, levelHeight);
            x = (levelWidth - size) / 2;
            y = (levelHeight - size) / 2;
            w = h = size;
            return true;
        }

        // pct:x,y,w,h
        if (region.substr(0, 4) == "pct:") {
            float px, py, pw, ph;
            if (sscanf(region.c_str() + 4, "%f,%f,%f,%f", &px, &py, &pw, &ph) == 4) {
                x = static_cast<int>(px * levelWidth / 100);
                y = static_cast<int>(py * levelHeight / 100);
                w = static_cast<int>(pw * levelWidth / 100);
                h = static_cast<int>(ph * levelHeight / 100);
                return true;
            }
        }

        // x,y,w,h
        if (sscanf(region.c_str(), "%d,%d,%d,%d", &x, &y, &w, &h) == 4) {
            // Scale to level
            int scale = 1 << level;
            x /= scale;
            y /= scale;
            w /= scale;
            h /= scale;
            return true;
        }

        return false;
    }

    // Parse IIIF size parameter
    bool parseSize(const std::string& size, int regionW, int regionH,
                   int& outW, int& outH) {
        if (size == "max" || size == "full") {
            outW = regionW;
            outH = regionH;
            return true;
        }

        // ^w,h or w,h
        std::string sizeStr = size;
        bool upscale = false;
        if (sizeStr[0] == '^') {
            upscale = true;
            sizeStr = sizeStr.substr(1);
        }

        // w,
        if (sizeStr.back() == ',') {
            int w;
            if (sscanf(sizeStr.c_str(), "%d,", &w) == 1) {
                outW = w;
                outH = static_cast<int>(static_cast<double>(regionH) * w / regionW);
                return true;
            }
        }

        // ,h
        if (sizeStr[0] == ',') {
            int h;
            if (sscanf(sizeStr.c_str(), ",%d", &h) == 1) {
                outH = h;
                outW = static_cast<int>(static_cast<double>(regionW) * h / regionH);
                return true;
            }
        }

        // pct:n
        if (sizeStr.substr(0, 4) == "pct:") {
            float pct;
            if (sscanf(sizeStr.c_str() + 4, "%f", &pct) == 1) {
                outW = static_cast<int>(regionW * pct / 100);
                outH = static_cast<int>(regionH * pct / 100);
                return true;
            }
        }

        // w,h
        if (sscanf(sizeStr.c_str(), "%d,%d", &outW, &outH) == 2) {
            return true;
        }

        // !w,h (best fit)
        if (sizeStr[0] == '!') {
            int maxW, maxH;
            if (sscanf(sizeStr.c_str() + 1, "%d,%d", &maxW, &maxH) == 2) {
                double scale = std::min(
                    static_cast<double>(maxW) / regionW,
                    static_cast<double>(maxH) / regionH);
                outW = static_cast<int>(regionW * scale);
                outH = static_cast<int>(regionH * scale);
                return true;
            }
        }

        return false;
    }

    // Load image info from OME-TIFF / SVS
    bool loadImageInfo(const std::string& path, ImageInfo& info) {
        TIFF* tif = TIFFOpen(path.c_str(), "r");
        if (!tif) return false;

        info.path = path;
        info.numLevels = 0;

        // First pass: collect ALL TIFF directories
        struct DirInfo {
            uint16_t dirIndex;
            uint32_t width, height;
            bool isTiled;
            uint16_t compression;
            uint32_t tileW, tileH;
        };
        std::vector<DirInfo> allDirs;

        uint16_t dirIdx = 0;
        do {
            DirInfo d;
            d.dirIndex = dirIdx++;
            TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &d.width);
            TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &d.height);
            d.isTiled = TIFFIsTiled(tif) != 0;
            d.compression = 0;
            TIFFGetField(tif, TIFFTAG_COMPRESSION, &d.compression);
            d.tileW = 256; d.tileH = 256;
            if (d.isTiled) {
                TIFFGetField(tif, TIFFTAG_TILEWIDTH, &d.tileW);
                TIFFGetField(tif, TIFFTAG_TILELENGTH, &d.tileH);
            }
            allDirs.push_back(d);
        } while (TIFFReadDirectory(tif));

        TIFFClose(tif);

        if (allDirs.empty()) return false;

        // Level 0 is always the first (largest) directory
        auto& baseDir = allDirs[0];
        info.width = baseDir.width;
        info.height = baseDir.height;
        info.tileWidth = baseDir.tileW;
        info.tileHeight = baseDir.tileH;

        // Filter pyramid levels: must be tiled and dimensions roughly consistent
        // with being a downsample of the base image.
        // SVS files have associated images (label, macro, thumbnail) that are
        // either strip-based or have dimensions that don't fit the pyramid.
        for (auto& d : allDirs) {
            // For the base level, always include it even if strip-based
            if (info.numLevels == 0) {
                info.levelDimensions.emplace_back(d.width, d.height);
                info.levelIsTiled.push_back(d.isTiled);
                info.levelCompression.push_back(d.compression);
                info.levelDirectoryIndex.push_back(d.dirIndex);
                info.levelTileSize.emplace_back(d.tileW, d.tileH);
                info.levelScaleFactors.push_back(1.0);
                info.numLevels++;
                continue;
            }

            // Skip non-tiled directories (likely label/macro/thumbnail)
            if (!d.isTiled) continue;

            // The pyramid level must be smaller than the base and roughly
            // a power-of-2 downsample. Check if width is approximately
            // baseWidth / 2^n for some n.
            double scaleW = static_cast<double>(baseDir.width) / d.width;
            double scaleH = static_cast<double>(baseDir.height) / d.height;

            // Must be a downsample (scale > 1) and aspect ratio preserved
            if (scaleW < 1.5 || scaleH < 1.5) continue;
            double aspectDiff = std::abs(scaleW / scaleH - 1.0);
            if (aspectDiff > 0.3) continue; // Aspect ratio too different -> associated image

            // Must be smaller than previous pyramid level
            auto& prevDim = info.levelDimensions.back();
            if (d.width >= static_cast<uint32_t>(prevDim.first)) continue;

            double sf = (scaleW + scaleH) / 2.0;
            info.levelDimensions.emplace_back(d.width, d.height);
            info.levelIsTiled.push_back(d.isTiled);
            info.levelCompression.push_back(d.compression);
            info.levelDirectoryIndex.push_back(d.dirIndex);
            info.levelTileSize.emplace_back(d.tileW, d.tileH);
            info.levelScaleFactors.push_back(sf);
            info.numLevels++;
        }

        return info.numLevels > 0;
    }

    // Read tile from TIFF using handle pool.
    // Uses TIFFReadRGBATile for ALL tiled levels — handles every color format
    // (JPEG/YCbCr, LZW/RGB, Deflate, etc.) correctly and returns BGR for OpenCV.
    cv::Mat readTile(const ImageInfo& info, int level, int tileX, int tileY) {
        if (level < 0 || level >= info.numLevels) return cv::Mat();

        TIFF* tif = tiffPool_.acquire(info.path);
        if (!tif) return cv::Mat();

        // Go to correct TIFF directory (may differ from level index for SVS files)
        uint16_t dirIndex = info.levelDirectoryIndex[level];
        if (!TIFFSetDirectory(tif, dirIndex)) {
            std::cerr << "readTile: TIFFSetDirectory(" << dirIndex << ") failed\n";
            tiffPool_.release(info.path, tif);
            return cv::Mat();
        }

        int levelW = info.levelDimensions[level].first;
        int levelH = info.levelDimensions[level].second;

        // Re-read tile size from actual TIFF directory
        uint32_t lvlTileW = 256, lvlTileH = 256;
        TIFFGetField(tif, TIFFTAG_TILEWIDTH, &lvlTileW);
        TIFFGetField(tif, TIFFTAG_TILELENGTH, &lvlTileH);

        int x = tileX * static_cast<int>(lvlTileW);
        int y = tileY * static_cast<int>(lvlTileH);

        if (x >= levelW || y >= levelH) {
            tiffPool_.release(info.path, tif);
            return cv::Mat();
        }

        int w = std::min(static_cast<int>(lvlTileW), levelW - x);
        int h = std::min(static_cast<int>(lvlTileH), levelH - y);

        cv::Mat tile;

        if (TIFFIsTiled(tif)) {
            // TIFFReadRGBATile handles ALL compression and color formats:
            // JPEG/YCbCr, LZW/RGB, Deflate, uncompressed, etc.
            // Returns RGBA in bottom-up row order.
            std::vector<uint32_t> rgbaBuf(lvlTileW * lvlTileH);
            if (TIFFReadRGBATile(tif, x, y, rgbaBuf.data())) {
                tile = cv::Mat(static_cast<int>(lvlTileH), static_cast<int>(lvlTileW), CV_8UC3);
                for (int row = 0; row < static_cast<int>(lvlTileH); ++row) {
                    // Bottom-up → top-down flip
                    uint32_t* src = rgbaBuf.data() + (lvlTileH - 1 - row) * lvlTileW;
                    unsigned char* dst = tile.ptr<unsigned char>(row);
                    for (int col = 0; col < static_cast<int>(lvlTileW); ++col) {
                        uint32_t pixel = src[col];
                        dst[col * 3 + 0] = TIFFGetB(pixel);  // OpenCV Blue
                        dst[col * 3 + 1] = TIFFGetG(pixel);  // OpenCV Green
                        dst[col * 3 + 2] = TIFFGetR(pixel);  // OpenCV Red
                    }
                }
                // Crop edge tiles (garbage pixels beyond image boundary)
                if (w < static_cast<int>(lvlTileW) || h < static_cast<int>(lvlTileH)) {
                    tile = tile(cv::Rect(0, 0, w, h)).clone();
                }
            }
        } else {
            // Strip-based level: read using TIFFReadRGBAImageOriented
            // (handles all color formats, returns top-left oriented RGBA)
            std::vector<uint32_t> rgbaBuf(levelW * levelH);
            if (TIFFReadRGBAImageOriented(tif, levelW, levelH, rgbaBuf.data(), ORIENTATION_TOPLEFT)) {
                tile = cv::Mat(h, w, CV_8UC3);
                for (int row = 0; row < h; ++row) {
                    uint32_t* src = rgbaBuf.data() + (y + row) * levelW + x;
                    unsigned char* dst = tile.ptr<unsigned char>(row);
                    for (int col = 0; col < w; ++col) {
                        uint32_t pixel = src[col];
                        dst[col * 3 + 0] = TIFFGetB(pixel);
                        dst[col * 3 + 1] = TIFFGetG(pixel);
                        dst[col * 3 + 2] = TIFFGetR(pixel);
                    }
                }
            }
        }

        tiffPool_.release(info.path, tif);
        return tile;
    }

    // Generate info.json
    std::string generateInfoJson(const ImageInfo& info, const std::string& baseUrl) {
        std::ostringstream json;
        json << "{\n";
        json << "  \"@context\": \"http://iiif.io/api/image/3/context.json\",\n";
        json << "  \"id\": \"" << baseUrl << "/" << info.id << "\",\n";
        json << "  \"type\": \"ImageService3\",\n";
        json << "  \"protocol\": \"http://iiif.io/api/image\",\n";
        json << "  \"profile\": \"level2\",\n";
        json << "  \"width\": " << info.width << ",\n";
        json << "  \"height\": " << info.height << ",\n";

        // Tiles
        json << "  \"tiles\": [{\n";
        json << "    \"width\": " << info.tileWidth << ",\n";
        json << "    \"height\": " << info.tileHeight << ",\n";
        json << "    \"scaleFactors\": [";
        for (int i = 0; i < info.numLevels; ++i) {
            if (i > 0) json << ", ";
            // Use exact dimension ratio for scale factor (round to nearest int)
            double sf = static_cast<double>(info.width) / info.levelDimensions[i].first;
            int sfInt = std::max(1, static_cast<int>(std::round(sf)));
            json << sfInt;
        }
        json << "]\n";
        json << "  }],\n";

        // Sizes
        json << "  \"sizes\": [\n";
        for (int i = info.numLevels - 1; i >= 0; --i) {
            json << "    {\"width\": " << info.levelDimensions[i].first
                 << ", \"height\": " << info.levelDimensions[i].second << "}";
            if (i > 0) json << ",";
            json << "\n";
        }
        json << "  ],\n";

        // Rights and extra info
        json << "  \"extraFormats\": [\"jpg\", \"png\"],\n";
        json << "  \"extraQualities\": [\"default\", \"gray\"],\n";
        json << "  \"extraFeatures\": [\"regionByPx\", \"sizeByW\", \"sizeByH\", \"sizeByWh\", \"sizeByPct\"]\n";
        json << "}\n";

        return json.str();
    }

    void setupRoutes() {
        if (!server_) {
            server_ = std::make_unique<httplib::Server>();
        }

        // CORS middleware
        if (config_.enableCors) {
            server_->set_pre_routing_handler([this](const httplib::Request& req, httplib::Response& res) {
                res.set_header("Access-Control-Allow-Origin", config_.corsOrigin);
                res.set_header("Access-Control-Allow-Methods", "GET, OPTIONS");
                res.set_header("Access-Control-Allow-Headers", "Content-Type");

                if (req.method == "OPTIONS") {
                    res.status = 204;
                    return httplib::Server::HandlerResponse::Handled;
                }
                return httplib::Server::HandlerResponse::Unhandled;
            });
        }

        std::string basePath = config_.basePath;

        // Info.json endpoint
        server_->Get(basePath + R"(/([^/]+)/info\.json)", [this, basePath](const httplib::Request& req, httplib::Response& res) {
            std::string imageId = req.matches[1];

            std::lock_guard<std::mutex> lock(imagesMutex_);
            auto it = images_.find(imageId);
            if (it == images_.end()) {
                res.status = 404;
                res.set_content("{\"error\": \"Image not found\"}", "application/json");
                return;
            }

            std::string displayHost = (config_.host == "0.0.0.0") ? "localhost" : config_.host;
            std::string baseUrl = "http://" + displayHost + ":" + std::to_string(config_.port) + basePath;
            std::string json = generateInfoJson(it->second, baseUrl);

            res.set_header("Content-Type", "application/ld+json");
            res.set_header("Cache-Control", "public, max-age=3600");
            res.set_content(json, "application/ld+json");
        });

        // Image request endpoint: /{id}/{region}/{size}/{rotation}/{quality}.{format}
        server_->Get(basePath + R"(/([^/]+)/([^/]+)/([^/]+)/([^/]+)/([^/]+)\.([^/]+))",
            [this](const httplib::Request& req, httplib::Response& res) {
            std::string imageId = req.matches[1];
            std::string region = req.matches[2];
            std::string size = req.matches[3];
            std::string rotation = req.matches[4];
            std::string quality = req.matches[5];
            std::string format = req.matches[6];

            // Copy image info with short lock, then release mutex
            ImageInfo info;
            {
                std::lock_guard<std::mutex> lock(imagesMutex_);
                auto it = images_.find(imageId);
                if (it == images_.end()) {
                    res.status = 404;
                    return;
                }
                info = it->second;
            }

            // Parse region in full-image (level 0) coordinates
            int regionX = 0, regionY = 0, regionW = info.width, regionH = info.height;
            if (region == "full") {
                // defaults are correct
            } else if (region == "square") {
                int sz = std::min(info.width, info.height);
                regionX = (info.width - sz) / 2;
                regionY = (info.height - sz) / 2;
                regionW = regionH = sz;
            } else if (region.size() > 4 && region.substr(0, 4) == "pct:") {
                float px, py, pw, ph;
                if (sscanf(region.c_str() + 4, "%f,%f,%f,%f", &px, &py, &pw, &ph) == 4) {
                    regionX = static_cast<int>(px * info.width / 100);
                    regionY = static_cast<int>(py * info.height / 100);
                    regionW = static_cast<int>(pw * info.width / 100);
                    regionH = static_cast<int>(ph * info.height / 100);
                }
            } else {
                if (sscanf(region.c_str(), "%d,%d,%d,%d", &regionX, &regionY, &regionW, &regionH) != 4) {
                    res.status = 400;
                    res.set_content("{\"error\": \"Invalid region\"}", "application/json");
                    return;
                }
            }

            // Clamp region to image bounds
            regionW = std::min(regionW, info.width - regionX);
            regionH = std::min(regionH, info.height - regionY);
            if (regionW <= 0 || regionH <= 0) {
                res.status = 400;
                res.set_content("{\"error\": \"Region out of bounds\"}", "application/json");
                return;
            }

            // Parse target output size relative to the region
            int targetW = regionW, targetH = regionH;
            parseSize(size, regionW, regionH, targetW, targetH);

            // Select best pyramid level: pick the highest level (most downsampled)
            // whose resolution is still sufficient for the requested output
            double requestedSF = static_cast<double>(regionW) / std::max(targetW, 1);
            int level = 0;
            for (int l = 1; l < info.numLevels; ++l) {
                // Use exact dimension ratio for accurate level selection
                double levelSF = static_cast<double>(info.width) / info.levelDimensions[l].first;
                if (levelSF <= requestedSF * 1.01) {
                    level = l;
                } else {
                    break;
                }
            }

            // Convert region to level coordinates using EXACT dimension ratios.
            // We compute endpoints (x_end, y_end) instead of width directly
            // so that adjacent tiles share exact pixel boundaries (no overlap/gap).
            int levelW = info.levelDimensions[level].first;
            int levelH = info.levelDimensions[level].second;
            int x = static_cast<int>(static_cast<double>(regionX) * levelW / info.width);
            int y = static_cast<int>(static_cast<double>(regionY) * levelH / info.height);
            int x_end = static_cast<int>(static_cast<double>(regionX + regionW) * levelW / info.width);
            int y_end = static_cast<int>(static_cast<double>(regionY + regionH) * levelH / info.height);

            // Clamp endpoints to level dimensions
            x = std::max(0, std::min(x, levelW - 1));
            y = std::max(0, std::min(y, levelH - 1));
            x_end = std::max(x + 1, std::min(x_end, levelW));
            y_end = std::max(y + 1, std::min(y_end, levelH));
            int w = x_end - x;
            int h = y_end - y;

            // Use per-level tile size for compositing
            int lvlTileW = info.levelTileSize[level].first;
            int lvlTileH = info.levelTileSize[level].second;

            // Calculate tiles needed
            int startTileX = x / lvlTileW;
            int startTileY = y / lvlTileH;
            int endTileX = (x + w - 1) / lvlTileW;
            int endTileY = (y + h - 1) / lvlTileH;

            // Composite tiles
            cv::Mat composite = cv::Mat::zeros(
                (endTileY - startTileY + 1) * lvlTileH,
                (endTileX - startTileX + 1) * lvlTileW,
                CV_8UC3);

            for (int ty = startTileY; ty <= endTileY; ++ty) {
                for (int tx = startTileX; tx <= endTileX; ++tx) {
                    TileCache::TileKey key{imageId, level, tx, ty};
                    cv::Mat tile = cache_->get(key);

                    if (tile.empty()) {
                        tile = readTile(info, level, tx, ty);
                        if (!tile.empty()) {
                            cache_->put(key, tile);
                        }
                    }

                    if (!tile.empty()) {
                        // Ensure tile is 3-channel BGR for compositing
                        if (tile.channels() == 1) {
                            cv::cvtColor(tile, tile, cv::COLOR_GRAY2BGR);
                        } else if (tile.channels() == 4) {
                            cv::cvtColor(tile, tile, cv::COLOR_BGRA2BGR);
                        }
                        int destX = (tx - startTileX) * lvlTileW;
                        int destY = (ty - startTileY) * lvlTileH;
                        // Handle edge tiles that may be smaller
                        int copyW = std::min(tile.cols, composite.cols - destX);
                        int copyH = std::min(tile.rows, composite.rows - destY);
                        if (copyW > 0 && copyH > 0) {
                            cv::Rect roi(destX, destY, copyW, copyH);
                            tile(cv::Rect(0, 0, copyW, copyH)).copyTo(composite(roi));
                        }
                    }
                }
            }

            // Crop to exact region (with safety bounds)
            int cropX = x - startTileX * lvlTileW;
            int cropY = y - startTileY * lvlTileH;
            cropX = std::max(0, std::min(cropX, composite.cols - 1));
            cropY = std::max(0, std::min(cropY, composite.rows - 1));
            w = std::min(w, composite.cols - cropX);
            h = std::min(h, composite.rows - cropY);
            if (w <= 0 || h <= 0) {
                res.status = 400;
                return;
            }
            cv::Mat cropped = composite(cv::Rect(cropX, cropY, w, h)).clone();

            // Resize to requested output size if needed
            if (targetW != cropped.cols || targetH != cropped.rows) {
                int interp = (targetW < cropped.cols) ? cv::INTER_AREA : cv::INTER_LINEAR;
                cv::resize(cropped, cropped, cv::Size(targetW, targetH), 0, 0, interp);
            }

            // Apply rotation
            float angle = 0;
            if (rotation != "0" && rotation != "!0") {
                angle = std::stof(rotation.substr(rotation[0] == '!' ? 1 : 0));
            }
            if (angle != 0) {
                cv::Point2f center(cropped.cols / 2.0f, cropped.rows / 2.0f);
                cv::Mat rotMat = cv::getRotationMatrix2D(center, angle, 1.0);
                cv::warpAffine(cropped, cropped, rotMat, cropped.size());
            }

            // Apply quality
            if (quality == "gray") {
                cv::cvtColor(cropped, cropped, cv::COLOR_BGR2GRAY);
            }

            // Encode
            std::vector<uchar> buffer;
            std::string contentType;

            if (format == "jpg" || format == "jpeg") {
                std::vector<int> params = {cv::IMWRITE_JPEG_QUALITY, 90};
                cv::imencode(".jpg", cropped, buffer, params);
                contentType = "image/jpeg";
            } else if (format == "png") {
                std::vector<int> params = {cv::IMWRITE_PNG_COMPRESSION, 3};
                cv::imencode(".png", cropped, buffer, params);
                contentType = "image/png";
            } else if (format == "webp") {
                std::vector<int> params = {cv::IMWRITE_WEBP_QUALITY, 75};
                cv::imencode(".webp", cropped, buffer, params);
                contentType = "image/webp";
            } else {
                res.status = 400;
                res.set_content("{\"error\": \"Unsupported format\"}", "application/json");
                return;
            }

            res.set_header("Content-Type", contentType);
            res.set_header("Cache-Control", "public, max-age=86400");
            res.set_content(reinterpret_cast<const char*>(buffer.data()), buffer.size(), contentType);
        });

        // Serve static files (viewer)
        if (!config_.staticFilesDir.empty()) {
            auto ret = server_->set_mount_point("/", config_.staticFilesDir);
            if (!ret) {
                std::cerr << "Warning: Failed to mount static files from: " << config_.staticFilesDir << std::endl;
            } else {
                std::cout << "Mounted static files from: " << config_.staticFilesDir << std::endl;
            }
        }

        // Explicit fallback: serve index.html for "/"
        std::string webDir = config_.staticFilesDir;
        server_->Get("/", [webDir](const httplib::Request&, httplib::Response& res) {
            std::string indexPath = webDir + "/index.html";
            std::ifstream ifs(indexPath, std::ios::binary);
            if (ifs) {
                std::string content((std::istreambuf_iterator<char>(ifs)),
                                     std::istreambuf_iterator<char>());
                res.set_content(content, "text/html");
            } else {
                res.set_content(
                    "<html><body><h1>PathoCam IIIF Server</h1>"
                    "<p>Server is running. Static files not found at: " + indexPath + "</p>"
                    "<p><a href='/api/images'>View available images (JSON)</a></p>"
                    "</body></html>",
                    "text/html");
            }
        });

        // Health check
        server_->Get("/health", [](const httplib::Request&, httplib::Response& res) {
            res.set_content("{\"status\": \"ok\"}", "application/json");
        });

        // List images
        server_->Get("/api/images", [this](const httplib::Request&, httplib::Response& res) {
            std::lock_guard<std::mutex> lock(imagesMutex_);
            std::ostringstream json;
            json << "{\n  \"images\": [\n";
            bool first = true;
            for (const auto& [id, info] : images_) {
                if (!first) json << ",\n";
                json << "    {\"id\": \"" << id << "\", \"width\": " << info.width
                     << ", \"height\": " << info.height << "}";
                first = false;
            }
            json << "\n  ]\n}\n";
            res.set_content(json.str(), "application/json");
        });
    }
};

IIIFServer::IIIFServer() : impl_(std::make_unique<Impl>()) {}

IIIFServer::IIIFServer(const Config& config) : impl_(std::make_unique<Impl>()) {
    setConfig(config);
}

IIIFServer::~IIIFServer() = default;

void IIIFServer::setConfig(const Config& config) {
    impl_->config_ = config;
    impl_->cache_ = std::make_unique<TileCache>(config.tileCacheSize);
}

IIIFServer::Config IIIFServer::getConfig() const {
    return impl_->config_;
}

std::string IIIFServer::registerImage(const std::string& imagePath) {
    ImageInfo info;
    if (!impl_->loadImageInfo(imagePath, info)) {
        return "";
    }

    // Generate ID from filename
    std::filesystem::path p(imagePath);
    info.id = p.stem().string();

    // Ensure unique ID
    std::lock_guard<std::mutex> lock(impl_->imagesMutex_);
    std::string baseId = info.id;
    int counter = 1;
    while (impl_->images_.count(info.id)) {
        info.id = baseId + "_" + std::to_string(counter++);
    }

    impl_->images_[info.id] = info;

    std::cout << "Registered image: " << info.id << " (" << info.width << "x"
              << info.height << ", " << info.numLevels << " pyramid levels, tile "
              << info.tileWidth << "x" << info.tileHeight << ")" << std::endl;
    for (int i = 0; i < info.numLevels; ++i) {
        std::cout << "  Level " << i << ": " << info.levelDimensions[i].first << "x"
                  << info.levelDimensions[i].second << " (dir=" << info.levelDirectoryIndex[i]
                  << ", tile=" << info.levelTileSize[i].first << "x" << info.levelTileSize[i].second
                  << ", sf=" << std::fixed << std::setprecision(1) << info.levelScaleFactors[i]
                  << ")" << std::endl;
    }
    std::cout << std::defaultfloat;

    return info.id;
}

bool IIIFServer::unregisterImage(const std::string& imageId) {
    std::lock_guard<std::mutex> lock(impl_->imagesMutex_);
    auto it = impl_->images_.find(imageId);
    if (it == impl_->images_.end()) return false;

    impl_->cache_->clearImage(imageId);
    impl_->images_.erase(it);
    return true;
}

std::vector<std::string> IIIFServer::listImages() const {
    std::lock_guard<std::mutex> lock(impl_->imagesMutex_);
    std::vector<std::string> ids;
    for (const auto& [id, _] : impl_->images_) {
        ids.push_back(id);
    }
    return ids;
}

void IIIFServer::run() {
    impl_->setupRoutes();
    impl_->running_ = true;

    std::string displayHost = (impl_->config_.host == "0.0.0.0") ? "localhost" : impl_->config_.host;
    std::cout << "Server starting on http://" << displayHost
              << ":" << impl_->config_.port << "/" << std::endl;

    impl_->server_->listen(impl_->config_.host, impl_->config_.port);
    impl_->running_ = false;
}

void IIIFServer::start() {
    impl_->setupRoutes();
    impl_->running_ = true;

    impl_->serverThread_ = std::thread([this]() {
        std::string displayHost = (impl_->config_.host == "0.0.0.0") ? "localhost" : impl_->config_.host;
        std::cout << "Server starting on http://" << displayHost
                  << ":" << impl_->config_.port << "/" << std::endl;
        impl_->server_->listen(impl_->config_.host, impl_->config_.port);
        impl_->running_ = false;
    });
}

void IIIFServer::stop() {
    impl_->stop();
}

bool IIIFServer::isRunning() const {
    return impl_->running_;
}

std::string IIIFServer::getServerUrl() const {
    return "http://" + impl_->config_.host + ":" + std::to_string(impl_->config_.port);
}

} // namespace wsi
