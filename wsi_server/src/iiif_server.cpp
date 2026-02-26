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

    // Load image info from OME-TIFF
    bool loadImageInfo(const std::string& path, ImageInfo& info) {
        TIFF* tif = TIFFOpen(path.c_str(), "r");
        if (!tif) return false;

        info.path = path;
        info.numLevels = 0;

        // Count directories (pyramid levels)
        do {
            uint32_t width, height;
            TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &width);
            TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &height);

            if (info.numLevels == 0) {
                info.width = width;
                info.height = height;

                // Try to get tile size
                uint32_t tileW, tileH;
                if (TIFFGetField(tif, TIFFTAG_TILEWIDTH, &tileW) &&
                    TIFFGetField(tif, TIFFTAG_TILELENGTH, &tileH)) {
                    info.tileWidth = tileW;
                    info.tileHeight = tileH;
                }
            }

            // Record per-level info
            info.levelDimensions.emplace_back(width, height);
            info.levelIsTiled.push_back(TIFFIsTiled(tif) != 0);
            uint16_t comp = 0;
            TIFFGetField(tif, TIFFTAG_COMPRESSION, &comp);
            info.levelCompression.push_back(comp);
            info.numLevels++;

        } while (TIFFReadDirectory(tif));

        TIFFClose(tif);
        return info.numLevels > 0;
    }

    // Read tile from TIFF using handle pool
    cv::Mat readTile(const ImageInfo& info, int level, int tileX, int tileY) {
        TIFF* tif = tiffPool_.acquire(info.path);
        if (!tif) return cv::Mat();

        // Go to correct directory (level)
        TIFFSetDirectory(tif, static_cast<uint16_t>(level));

        int levelW = info.levelDimensions[level].first;
        int levelH = info.levelDimensions[level].second;

        // Use level-specific tile size
        uint32_t lvlTileW = info.tileWidth, lvlTileH = info.tileHeight;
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

        // Check if tiled TIFF
        if (TIFFIsTiled(tif)) {
            // Check compression type and photometric
            uint16_t compression = 0, photometric = 0;
            TIFFGetField(tif, TIFFTAG_COMPRESSION, &compression);
            TIFFGetField(tif, TIFFTAG_PHOTOMETRIC, &photometric);

            // For JPEG-compressed YCbCr tiles, use TIFFReadRGBATile for correct color
            if (compression == COMPRESSION_JPEG || photometric == PHOTOMETRIC_YCBCR) {
                std::vector<uint32_t> rgbaBuf(lvlTileW * lvlTileH);
                if (TIFFReadRGBATile(tif, x, y, rgbaBuf.data())) {
                    tile = cv::Mat(static_cast<int>(lvlTileH), static_cast<int>(lvlTileW), CV_8UC3);
                    for (int row = 0; row < static_cast<int>(lvlTileH); ++row) {
                        uint32_t* src = rgbaBuf.data() + (lvlTileH - 1 - row) * lvlTileW;
                        unsigned char* dst = tile.ptr<unsigned char>(row);
                        for (int col = 0; col < static_cast<int>(lvlTileW); ++col) {
                            uint32_t pixel = src[col];
                            dst[col * 3 + 0] = TIFFGetB(pixel);
                            dst[col * 3 + 1] = TIFFGetG(pixel);
                            dst[col * 3 + 2] = TIFFGetR(pixel);
                        }
                    }
                    if (w < static_cast<int>(lvlTileW) || h < static_cast<int>(lvlTileH)) {
                        tile = tile(cv::Rect(0, 0, w, h)).clone();
                    }
                }
            } else {
                TIFFSetField(tif, TIFFTAG_JPEGCOLORMODE, JPEGCOLORMODE_RGB);
                tsize_t tileSize = TIFFTileSize(tif);
                std::vector<unsigned char> buffer(tileSize);

                if (TIFFReadTile(tif, buffer.data(), x, y, 0, 0) > 0) {
                    uint16_t samplesPerPixel = 3;
                    TIFFGetField(tif, TIFFTAG_SAMPLESPERPIXEL, &samplesPerPixel);
                    int type = (samplesPerPixel == 3) ? CV_8UC3 : CV_8UC1;
                    tile = cv::Mat(static_cast<int>(lvlTileH), static_cast<int>(lvlTileW), type, buffer.data()).clone();
                    if (w < static_cast<int>(lvlTileW) || h < static_cast<int>(lvlTileH)) {
                        tile = tile(cv::Rect(0, 0, w, h)).clone();
                    }
                }
            }
        } else {
            uint16_t samplesPerPixel = 3;
            TIFFGetField(tif, TIFFTAG_SAMPLESPERPIXEL, &samplesPerPixel);
            int type = (samplesPerPixel == 3) ? CV_8UC3 : CV_8UC1;
            tile = cv::Mat(h, w, type);
            tsize_t scanlineSize = TIFFScanlineSize(tif);
            std::vector<unsigned char> scanline(scanlineSize);
            for (int row = 0; row < h; ++row) {
                if (TIFFReadScanline(tif, scanline.data(), y + row) > 0) {
                    memcpy(tile.ptr(row), scanline.data() + x * samplesPerPixel, w * samplesPerPixel);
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
            json << (1 << i);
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
            // whose scale factor does not exceed the requested downsampling
            double requestedSF = static_cast<double>(regionW) / std::max(targetW, 1);
            int level = 0;
            for (int l = 1; l < info.numLevels; ++l) {
                if ((1 << l) <= requestedSF * 1.01) {
                    level = l;
                } else {
                    break;
                }
            }

            // Convert region to level coordinates
            int scale = 1 << level;
            int x = regionX / scale;
            int y = regionY / scale;
            int w = regionW / scale;
            int h = regionH / scale;

            // Clamp to level dimensions
            int levelW = info.levelDimensions[level].first;
            int levelH = info.levelDimensions[level].second;
            w = std::min(w, levelW - x);
            h = std::min(h, levelH - y);
            if (w <= 0 || h <= 0) {
                res.status = 400;
                return;
            }

            // Calculate tiles needed
            int startTileX = x / info.tileWidth;
            int startTileY = y / info.tileHeight;
            int endTileX = (x + w - 1) / info.tileWidth;
            int endTileY = (y + h - 1) / info.tileHeight;

            // Composite tiles
            cv::Mat composite = cv::Mat::zeros(
                (endTileY - startTileY + 1) * info.tileHeight,
                (endTileX - startTileX + 1) * info.tileWidth,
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
                        int destX = (tx - startTileX) * info.tileWidth;
                        int destY = (ty - startTileY) * info.tileHeight;
                        cv::Rect roi(destX, destY, tile.cols, tile.rows);
                        tile.copyTo(composite(roi));
                    }
                }
            }

            // Crop to exact region
            int cropX = x - startTileX * info.tileWidth;
            int cropY = y - startTileY * info.tileHeight;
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
                std::vector<int> params = {cv::IMWRITE_JPEG_QUALITY, 75};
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
              << info.height << ", " << info.numLevels << " levels)" << std::endl;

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
    std::cout << "IIIF Server starting on http://" << displayHost
              << ":" << impl_->config_.port << impl_->config_.basePath << std::endl;

    impl_->server_->listen(impl_->config_.host, impl_->config_.port);
    impl_->running_ = false;
}

void IIIFServer::start() {
    impl_->setupRoutes();
    impl_->running_ = true;

    impl_->serverThread_ = std::thread([this]() {
        std::string displayHost = (impl_->config_.host == "0.0.0.0") ? "localhost" : impl_->config_.host;
        std::cout << "IIIF Server starting on http://" << displayHost
                  << ":" << impl_->config_.port << impl_->config_.basePath << std::endl;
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
