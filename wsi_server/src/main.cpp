#include "iiif_server.h"
#include <iostream>
#include <string>
#include <algorithm>
#include <filesystem>

void printUsage(const char* programName) {
    std::cout << "ABT Scanner IIIF Tile Server\n\n";
    std::cout << "Usage: " << programName << " [options] <image_files...>\n\n";
    std::cout << "Options:\n";
    std::cout << "  -p, --port <port>      Server port (default: 9090)\n";
    std::cout << "  -h, --host <host>      Server host (default: 0.0.0.0)\n";
    std::cout << "  -d, --dir <directory>  Directory containing OME-TIFF images\n";
    std::cout << "  -w, --web <directory>  Static files directory (default: ./web)\n";
    std::cout << "  -c, --cache <size>     Tile cache size (default: 1000)\n";
    std::cout << "  --help                 Show this help message\n\n";
    std::cout << "Example:\n";
    std::cout << "  " << programName << " -p 9090 slide1.ome.tiff slide2.ome.tiff\n";
    std::cout << "  " << programName << " -d /path/to/images\n";
}

int main(int argc, char* argv[]) {
    wsi::IIIFServer::Config config;
    std::vector<std::string> imageFiles;
    std::string imagesDir;

    // Parse arguments
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];

        if (arg == "--help") {
            printUsage(argv[0]);
            return 0;
        } else if ((arg == "-p" || arg == "--port") && i + 1 < argc) {
            config.port = std::stoi(argv[++i]);
        } else if ((arg == "-h" || arg == "--host") && i + 1 < argc) {
            config.host = argv[++i];
        } else if ((arg == "-d" || arg == "--dir") && i + 1 < argc) {
            imagesDir = argv[++i];
        } else if ((arg == "-w" || arg == "--web") && i + 1 < argc) {
            config.staticFilesDir = argv[++i];
        } else if ((arg == "-c" || arg == "--cache") && i + 1 < argc) {
            config.tileCacheSize = std::stoi(argv[++i]);
        } else if (arg[0] != '-') {
            imageFiles.push_back(arg);
        }
    }

    // Load images from directory if specified
    if (!imagesDir.empty()) {
        for (const auto& entry : std::filesystem::directory_iterator(imagesDir)) {
            if (entry.is_regular_file()) {
                std::string ext = entry.path().extension().string();
                // Convert to lowercase for comparison
                std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
                if (ext == ".tiff" || ext == ".tif" || ext == ".svs" ||
                    ext == ".ome.tiff") {
                    imageFiles.push_back(entry.path().string());
                }
            }
        }
    }

    if (imageFiles.empty()) {
        // Try default directory: wsi_core/test (relative to exe or project root)
        std::vector<std::string> defaultDirs = {
            "D:\\Backup\\DELL\\ABT\\PathoCam\\wsi_core\\test",
            "..\\..\\wsi_core\\test",
            ".\\wsi_core\\test"
        };

        for (const auto& dir : defaultDirs) {
            if (std::filesystem::exists(dir) && std::filesystem::is_directory(dir)) {
                std::cout << "Scanning default directory: " << dir << std::endl;
                for (const auto& entry : std::filesystem::directory_iterator(dir)) {
                    if (entry.is_regular_file()) {
                        std::string ext = entry.path().extension().string();
                        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
                        if (ext == ".tiff" || ext == ".tif" || ext == ".svs" ||
                            ext == ".ome.tiff") {
                            imageFiles.push_back(entry.path().string());
                        }
                    }
                }
                if (!imageFiles.empty()) break;
            }
        }
    }

    if (imageFiles.empty()) {
        std::cerr << "Error: No image files found.\n\n";
        printUsage(argv[0]);
        return 1;
    }

    // Auto-detect web directory if default "./web" doesn't exist
    if (config.staticFilesDir == "./web" && !std::filesystem::exists(config.staticFilesDir)) {
        // Get directory of the executable
        std::filesystem::path exePath = std::filesystem::canonical(argv[0]).parent_path();

        std::vector<std::string> webDirCandidates = {
            (exePath / "web").string(),
            (exePath / ".." / ".." / "wsi_server" / "web").string(),     // build_tmp/wsi_server/Release -> project root
            (exePath / ".." / "wsi_server" / "web").string(),
            "wsi_server/web",
            "D:\\Backup\\DELL\\ABT\\PathoCam\\wsi_server\\web",
        };

        for (const auto& candidate : webDirCandidates) {
            if (std::filesystem::exists(candidate) && std::filesystem::is_directory(candidate)) {
                config.staticFilesDir = std::filesystem::canonical(candidate).string();
                std::cout << "Web directory: " << config.staticFilesDir << std::endl;
                break;
            }
        }
    }

    // Create and configure server
    wsi::IIIFServer server(config);

    // Register images
    std::cout << "Loading images...\n";
    for (const auto& file : imageFiles) {
        std::string id = server.registerImage(file);
        if (id.empty()) {
            std::cerr << "Warning: Failed to load " << file << std::endl;
        }
    }

    auto images = server.listImages();
    if (images.empty()) {
        std::cerr << "Error: No valid images loaded.\n";
        return 1;
    }

    // For display purposes, show localhost instead of 0.0.0.0
    std::string displayHost = (config.host == "0.0.0.0") ? "localhost" : config.host;

    std::cout << "\nRegistered " << images.size() << " image(s).\n";
    std::cout << "Viewer URL: http://" << displayHost << ":" << config.port << "/\n";
    std::cout << "IIIF Base:  http://" << displayHost << ":" << config.port << config.basePath << "/\n\n";

    for (const auto& id : images) {
        std::cout << "  - " << id << ": " << config.basePath << "/" << id << "/info.json\n";
    }

    std::cout << "\nStarting server... Press Ctrl+C to stop.\n";

    // Run server (blocking)
    server.run();

    return 0;
}
