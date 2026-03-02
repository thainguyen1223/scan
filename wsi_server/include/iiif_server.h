#pragma once

#include <string>
#include <memory>
#include <functional>
#include <unordered_map>

namespace wsi {

// IIIF Image API 3.0 server
class IIIFServer {
public:
    struct Config {
        int port = 9090;
        std::string host = "0.0.0.0";
        std::string basePath = "/iiif";
        std::string imagesDir = "./images";
        int tileCacheSize = 1000;          // Max tiles in memory cache
        int maxConcurrentRequests = 10;
        bool enableCors = true;
        std::string corsOrigin = "*";
        bool enableCompression = true;
        std::string staticFilesDir = "./web";
    };

    IIIFServer();
    explicit IIIFServer(const Config& config);
    ~IIIFServer();

    // Configure server
    void setConfig(const Config& config);
    Config getConfig() const;

    // Register an image for serving
    // Returns image ID
    std::string registerImage(const std::string& imagePath);

    // Unregister an image
    bool unregisterImage(const std::string& imageId);

    // List registered images
    std::vector<std::string> listImages() const;

    // Start server (blocking)
    void run();

    // Start server in background
    void start();

    // Stop server
    void stop();

    // Check if running
    bool isRunning() const;

    // Get server URL
    std::string getServerUrl() const;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace wsi
