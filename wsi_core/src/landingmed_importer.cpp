#include "landingmed_importer.h"
#include "stitching_canvas.h"

#include <nlohmann/json.hpp>
#include <opencv2/imgcodecs.hpp>
#include <fstream>
#include <filesystem>
#include <algorithm>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace wsi {

LandingMedImporter::LandingMedImporter() = default;
LandingMedImporter::~LandingMedImporter() = default;

std::string LandingMedImporter::findMainJson(const std::string& folderPath) {
    fs::path folder(folderPath);

    // Look for YFB-*.json or similar named files
    for (const auto& entry : fs::directory_iterator(folder)) {
        if (entry.is_regular_file()) {
            std::string filename = entry.path().filename().string();
            std::string ext = entry.path().extension().string();

            // Check for main JSON file (e.g., YFB-T001.json)
            if (ext == ".json" && filename.find("Blocks") == std::string::npos) {
                // Skip BlocksJson.json
                return entry.path().string();
            }
        }
    }

    return "";
}

bool LandingMedImporter::parseMetadata(const std::string& jsonPath) {
    try {
        std::ifstream file(jsonPath);
        if (!file.is_open()) {
            lastError_ = "Cannot open metadata file: " + jsonPath;
            return false;
        }

        json root = json::parse(file);

        // Parse SampleBasicJson which is stored as escaped string
        std::string sampleBasicStr = root.value("SampleBasicJson", "");
        if (sampleBasicStr.empty()) {
            lastError_ = "SampleBasicJson not found in metadata";
            return false;
        }

        json sampleBasic = json::parse(sampleBasicStr);

        scanInfo_.sampleId = sampleBasic.value("SampleId", "");
        scanInfo_.sampleType = sampleBasic.value("SampleType", "");

        // Parse Scaninformation
        if (sampleBasic.contains("Scaninformation")) {
            json scanInfo = sampleBasic["Scaninformation"];

            scanInfo_.columns = scanInfo.value("Columns", 0);
            scanInfo_.rows = scanInfo.value("Rows", 0);
            scanInfo_.fieldCount = scanInfo.value("FieldCount", 0);
            scanInfo_.blockLevelCount = scanInfo.value("BlockLevelCount", 8);

            // Parse block dimensions arrays
            if (scanInfo.contains("BlockColumns") && scanInfo["BlockColumns"].is_array()) {
                for (const auto& val : scanInfo["BlockColumns"]) {
                    scanInfo_.blockColumns.push_back(val.get<int>());
                }
            }
            if (scanInfo.contains("BlockRows") && scanInfo["BlockRows"].is_array()) {
                for (const auto& val : scanInfo["BlockRows"]) {
                    scanInfo_.blockRows.push_back(val.get<int>());
                }
            }

            scanInfo_.blockCoreSizeWidth = scanInfo.value("BlockCoreSizeWidth", 1024.0);
            scanInfo_.blockCoreSizeHeight = scanInfo.value("BlockCoreSizeHeight", 1024.0);
            scanInfo_.overviewWidth = scanInfo.value("OverViewSizeWidth", 0.0);
            scanInfo_.overviewHeight = scanInfo.value("OverViewSizeHeight", 0.0);

            // Stitching parameters (affine transform)
            scanInfo_.stitchingParamsA = scanInfo.value("PriorStitchingParametersA", 1.0);
            scanInfo_.stitchingParamsB = scanInfo.value("PriorStitchingParametersB", 0.0);
            scanInfo_.stitchingParamsC = scanInfo.value("PriorStitchingParametersC", 0.0);
            scanInfo_.stitchingParamsD = scanInfo.value("PriorStitchingParametersD", 1.0);

            // Camera resolution
            std::string camRes = scanInfo.value("ColorCameraResolution", "2448,2048");
            size_t commaPos = camRes.find(',');
            if (commaPos != std::string::npos) {
                scanInfo_.cameraWidth = std::stoi(camRes.substr(0, commaPos));
                scanInfo_.cameraHeight = std::stoi(camRes.substr(commaPos + 1));
            }
        }

        return true;
    }
    catch (const json::exception& e) {
        lastError_ = std::string("JSON parse error: ") + e.what();
        return false;
    }
    catch (const std::exception& e) {
        lastError_ = std::string("Error parsing metadata: ") + e.what();
        return false;
    }
}

bool LandingMedImporter::parseBlocksJson(const std::string& jsonPath) {
    try {
        std::ifstream file(jsonPath);
        if (!file.is_open()) {
            lastError_ = "Cannot open BlocksJson file: " + jsonPath;
            return false;
        }

        json root = json::parse(file);

        if (!root.is_array()) {
            lastError_ = "BlocksJson is not an array";
            return false;
        }

        tiles_.clear();
        tiles_.reserve(root.size());

        for (const auto& item : root) {
            LandingMedTile tile;
            tile.index = item.value("Index", 0);
            tile.level = item.value("Level", 0);
            tile.column = item.value("Coloumn", 0);  // Note: typo in original format
            tile.row = item.value("Row", 0);
            tile.coreX = item.value("CoreX", 0);
            tile.coreY = item.value("CoreY", 0);
            tile.coreWidth = item.value("CoreWidth", 1024);
            tile.coreHeight = item.value("CoreHeight", 1024);
            tile.imageX = item.value("ImageX", 0);
            tile.imageY = item.value("ImageY", 0);
            tile.imageWidth = item.value("ImageWidth", 1024);
            tile.imageHeight = item.value("ImageHeight", 1024);
            tile.imageName = item.value("ImageName", "");
            tile.blueBackground = item.value("BlueBackGround", 240.0);
            tile.greenBackground = item.value("GreedBackGround", 240.0);  // Note: typo
            tile.redBackground = item.value("RedBackGround", 240.0);

            tiles_.push_back(tile);
        }

        return true;
    }
    catch (const json::exception& e) {
        lastError_ = std::string("JSON parse error in BlocksJson: ") + e.what();
        return false;
    }
    catch (const std::exception& e) {
        lastError_ = std::string("Error parsing BlocksJson: ") + e.what();
        return false;
    }
}

bool LandingMedImporter::loadTile(const std::string& blocksPath,
                                   const LandingMedTile& tile,
                                   StitchingCanvas& canvas) {
    // Construct path: Blocks/L{level:02d}/{imageName}
    char levelDir[8];
    snprintf(levelDir, sizeof(levelDir), "L%02d", tile.level);

    fs::path tilePath = fs::path(blocksPath) / levelDir / tile.imageName;

    if (!fs::exists(tilePath)) {
        // Try without leading zero in level directory
        char levelDir2[8];
        snprintf(levelDir2, sizeof(levelDir2), "L%d", tile.level);
        tilePath = fs::path(blocksPath) / levelDir2 / tile.imageName;

        if (!fs::exists(tilePath)) {
            return false;  // Skip missing tiles silently
        }
    }

    cv::Mat img = cv::imread(tilePath.string(), cv::IMREAD_COLOR);
    if (img.empty()) {
        return false;
    }

    // Insert into canvas at the correct position
    // The coreX/coreY are pixel coordinates in the final stitched image
    canvas.insertTile(tile.level, img, tile.coreX, tile.coreY);

    return true;
}

bool LandingMedImporter::import(const std::string& folderPath, StitchingCanvas& canvas) {
    fs::path folder(folderPath);

    if (!fs::exists(folder) || !fs::is_directory(folder)) {
        lastError_ = "Folder does not exist: " + folderPath;
        return false;
    }

    // Find main JSON file
    std::string mainJson = findMainJson(folderPath);
    if (mainJson.empty()) {
        lastError_ = "No metadata JSON file found in folder";
        return false;
    }

    // Parse metadata
    if (!parseMetadata(mainJson)) {
        return false;
    }

    // Find Data folder with BlocksJson.json
    fs::path dataFolder = folder / "Data";
    fs::path blocksJsonPath = dataFolder / "BlocksJson.json";

    if (!fs::exists(blocksJsonPath)) {
        // Try without Data subfolder
        blocksJsonPath = folder / "BlocksJson.json";
    }

    if (!fs::exists(blocksJsonPath)) {
        lastError_ = "BlocksJson.json not found";
        return false;
    }

    // Parse blocks JSON
    if (!parseBlocksJson(blocksJsonPath.string())) {
        return false;
    }

    // Find Blocks folder
    fs::path blocksFolder = folder / "Blocks";
    if (!fs::exists(blocksFolder)) {
        blocksFolder = dataFolder / "Blocks";
    }
    if (!fs::exists(blocksFolder)) {
        lastError_ = "Blocks folder not found";
        return false;
    }

    // Clear canvas before importing
    canvas.clear();

    // Sort tiles by level, then by row, then by column for efficient loading
    std::sort(tiles_.begin(), tiles_.end(), [](const LandingMedTile& a, const LandingMedTile& b) {
        if (a.level != b.level) return a.level < b.level;
        if (a.row != b.row) return a.row < b.row;
        return a.column < b.column;
    });

    // Load all tiles
    int totalTiles = static_cast<int>(tiles_.size());
    int loadedTiles = 0;

    for (int i = 0; i < totalTiles; ++i) {
        if (loadTile(blocksFolder.string(), tiles_[i], canvas)) {
            loadedTiles++;
        }

        if (progressCallback_) {
            progressCallback_(i + 1, totalTiles);
        }
    }

    if (loadedTiles == 0) {
        lastError_ = "No tiles were loaded successfully";
        return false;
    }

    return true;
}

bool LandingMedImporter::importBaseLevel(const std::string& folderPath, StitchingCanvas& canvas) {
    fs::path folder(folderPath);

    if (!fs::exists(folder) || !fs::is_directory(folder)) {
        lastError_ = "Folder does not exist: " + folderPath;
        return false;
    }

    // Find main JSON file
    std::string mainJson = findMainJson(folderPath);
    if (mainJson.empty()) {
        lastError_ = "No metadata JSON file found in folder";
        return false;
    }

    // Parse metadata
    if (!parseMetadata(mainJson)) {
        return false;
    }

    // Find Data folder with BlocksJson.json
    fs::path dataFolder = folder / "Data";
    fs::path blocksJsonPath = dataFolder / "BlocksJson.json";

    if (!fs::exists(blocksJsonPath)) {
        blocksJsonPath = folder / "BlocksJson.json";
    }

    if (!fs::exists(blocksJsonPath)) {
        lastError_ = "BlocksJson.json not found";
        return false;
    }

    // Parse blocks JSON
    if (!parseBlocksJson(blocksJsonPath.string())) {
        return false;
    }

    // Find Blocks folder
    fs::path blocksFolder = folder / "Blocks";
    if (!fs::exists(blocksFolder)) {
        blocksFolder = dataFolder / "Blocks";
    }
    if (!fs::exists(blocksFolder)) {
        lastError_ = "Blocks folder not found";
        return false;
    }

    // Clear canvas before importing
    canvas.clear();

    // Filter only level 0 tiles
    std::vector<LandingMedTile> level0Tiles;
    for (const auto& tile : tiles_) {
        if (tile.level == 0) {
            level0Tiles.push_back(tile);
        }
    }

    // Sort by row, then by column
    std::sort(level0Tiles.begin(), level0Tiles.end(), [](const LandingMedTile& a, const LandingMedTile& b) {
        if (a.row != b.row) return a.row < b.row;
        return a.column < b.column;
    });

    // Load level 0 tiles
    int totalTiles = static_cast<int>(level0Tiles.size());
    int loadedTiles = 0;

    for (int i = 0; i < totalTiles; ++i) {
        if (loadTile(blocksFolder.string(), level0Tiles[i], canvas)) {
            loadedTiles++;
        }

        if (progressCallback_) {
            progressCallback_(i + 1, totalTiles);
        }
    }

    if (loadedTiles == 0) {
        lastError_ = "No tiles were loaded successfully";
        return false;
    }

    return true;
}

} // namespace wsi
