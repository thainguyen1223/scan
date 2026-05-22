#include "landingmed_importer.h"
#include "stitching_canvas.h"

#include <nlohmann/json.hpp>
#include <opencv2/imgcodecs.hpp>
#include <fstream>
#include <filesystem>
#include <algorithm>
#include <sstream>
#include <cctype>
#include <map>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace wsi {

LandingMedImporter::LandingMedImporter() = default;
LandingMedImporter::~LandingMedImporter() = default;

// Helper trim
static inline std::string trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace((unsigned char)s[a])) ++a;
    size_t b = s.size();
    while (b > a && std::isspace((unsigned char)s[b-1])) --b;
    return s.substr(a, b-a);
}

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

bool LandingMedImporter::parseScanTxt(const std::string& txtPath, const std::string& folderPath) {
    try {
        std::ifstream file(txtPath);
        if (!file.is_open()) {
            lastError_ = "Cannot open Scan.txt: " + txtPath;
            return false;
        }

        std::string line;
        bool inImages = false;
        std::map<std::string, std::string> header;
        std::map<std::string, int> rowMap;
        std::map<std::string, int> colMap;
        tiles_.clear();
        int idx = 0;

        while (std::getline(file, line)) {
            line = trim(line);
            if (line.empty()) continue;
            if (line.rfind(";", 0) == 0) continue; // comment
            if (!inImages) {
                if (line.size() > 0 && line.front() == '[') {
                    std::string sec = line;
                    std::transform(sec.begin(), sec.end(), sec.begin(), [](unsigned char c){ return std::tolower(c); });
                    if (sec == "[images]") {
                        inImages = true;
                        continue;
                    }
                }

                // parse key=value
                size_t eq = line.find('=');
                if (eq != std::string::npos) {
                    std::string key = trim(line.substr(0, eq));
                    std::string val = trim(line.substr(eq + 1));
                    header[key] = val;
                }
            }
            else {
                // Supported formats in [Images]:
                // 1) Row001x001=1942 + Col001x001=11 (LandingMed scanner style)
                // 2) id=filename,x,y or filename,x,y (fallback style)
                size_t eq = line.find('=');
                if (eq == std::string::npos) {
                    continue;
                }

                std::string key = trim(line.substr(0, eq));
                std::string val = trim(line.substr(eq + 1));

                if (key.rfind("Row", 0) == 0 && key.size() > 3) {
                    try {
                        rowMap[key.substr(3)] = std::stoi(val);
                    } catch(...) {
                    }
                    continue;
                }
                if (key.rfind("Col", 0) == 0 && key.size() > 3) {
                    try {
                        colMap[key.substr(3)] = std::stoi(val);
                    } catch(...) {
                    }
                    continue;
                }

                // Fallback parse: id=filename,x,y
                std::string left = val;
                std::vector<std::string> parts;
                std::stringstream ss(left);
                std::string token;
                while (std::getline(ss, token, ',')) {
                    parts.push_back(trim(token));
                }
                if (parts.size() < 3) {
                    continue;
                }

                std::string fname = parts[0];
                int x = 0, y = 0;
                try { x = std::stoi(parts[1]); } catch(...) { x = 0; }
                try { y = std::stoi(parts[2]); } catch(...) { y = 0; }

                LandingMedTile tile{};
                tile.index = idx++;
                tile.level = 0;
                tile.column = 0;
                tile.row = 0;
                tile.coreX = x;
                tile.coreY = y;
                int imgW = 1024, imgH = 1024;
                if (header.count("ImageWidth")) {
                    try { imgW = std::stoi(header["ImageWidth"]); } catch(...) {}
                }
                if (header.count("ImageHeight")) {
                    try { imgH = std::stoi(header["ImageHeight"]); } catch(...) {}
                }
                tile.coreWidth = imgW;
                tile.coreHeight = imgH;
                tile.imageWidth = imgW;
                tile.imageHeight = imgH;
                tile.imageName = fname;
                tile.blueBackground = 240.0;
                tile.greenBackground = 240.0;
                tile.redBackground = 240.0;

                tiles_.push_back(tile);
            }
        }

        // Build tiles from RowXXXxYYY + ColXXXxYYY if present
        if (!rowMap.empty() && !colMap.empty()) {
            tiles_.clear();
            idx = 0;

            int imgW = 1024, imgH = 1024;
            if (header.count("ImageWidth")) {
                try { imgW = std::stoi(header["ImageWidth"]); } catch(...) {}
            }
            if (header.count("ImageHeight")) {
                try { imgH = std::stoi(header["ImageHeight"]); } catch(...) {}
            }

            std::string filePattern = "IMG%1x%2.jpg";
            if (header.count("ImageFileName") && !header["ImageFileName"].empty()) {
                filePattern = header["ImageFileName"];
            }

            auto zeroPad3 = [](int n) {
                char buf[16];
                snprintf(buf, sizeof(buf), "%03d", n);
                return std::string(buf);
            };

            for (const auto& kv : rowMap) {
                const std::string& key = kv.first; // e.g., 001x001
                auto itCol = colMap.find(key);
                if (itCol == colMap.end()) {
                    continue;
                }

                // Parse row/col index from key
                size_t xpos = key.find('x');
                int rowIdx = 0;
                int colIdx = 0;
                if (xpos != std::string::npos) {
                    try { rowIdx = std::stoi(key.substr(0, xpos)); } catch(...) { rowIdx = 0; }
                    try { colIdx = std::stoi(key.substr(xpos + 1)); } catch(...) { colIdx = 0; }
                }

                std::string rowStr = zeroPad3(rowIdx);
                std::string colStr = zeroPad3(colIdx);
                std::string fname = filePattern;
                size_t p1 = fname.find("%1");
                if (p1 != std::string::npos) {
                    fname.replace(p1, 2, rowStr);
                }
                size_t p2 = fname.find("%2");
                if (p2 != std::string::npos) {
                    fname.replace(p2, 2, colStr);
                }

                LandingMedTile tile{};
                tile.index = idx++;
                tile.level = 0;
                tile.column = colIdx;
                tile.row = rowIdx;
                tile.coreX = itCol->second;
                tile.coreY = kv.second;
                tile.coreWidth = imgW;
                tile.coreHeight = imgH;
                tile.imageWidth = imgW;
                tile.imageHeight = imgH;
                tile.imageName = fname;
                tile.blueBackground = 240.0;
                tile.greenBackground = 240.0;
                tile.redBackground = 240.0;

                tiles_.push_back(tile);
            }
        }

        // populate scanInfo_
        if (header.count("ColumnCount")) {
            try { scanInfo_.columns = std::stoi(header["ColumnCount"]); } catch(...) { }
        }
        if (header.count("RowCount")) {
            try { scanInfo_.rows = std::stoi(header["RowCount"]); } catch(...) { }
        }
        if (header.count("ImageWidth")) {
            try { scanInfo_.cameraWidth = std::stoi(header["ImageWidth"]); } catch(...) { }
        }
        if (header.count("ImageHeight")) {
            try { scanInfo_.cameraHeight = std::stoi(header["ImageHeight"]); } catch(...) { }
        }
        if (header.count("ImagesPath")) {
            imagesSubfolder_ = header["ImagesPath"];
        }

        usedScanTxt_ = true;

        if (tiles_.empty()) {
            lastError_ = "No tiles parsed from Scan.txt";
            return false;
        }

        return true;
    }
    catch (const std::exception& e) {
        lastError_ = std::string("Error parsing Scan.txt: ") + e.what();
        return false;
    }
}

bool LandingMedImporter::loadTile(const std::string& blocksPath,
                                   const LandingMedTile& tile,
                                   StitchingCanvas& canvas) {
    // First try direct path: blocksPath / imageName (useful for raw scanner Images folder)
    fs::path tilePath = fs::path(blocksPath) / tile.imageName;
    if (!fs::exists(tilePath)) {
        // Construct path: Blocks/L{level:02d}/{imageName}
        char levelDir[8];
        snprintf(levelDir, sizeof(levelDir), "L%02d", tile.level);

        tilePath = fs::path(blocksPath) / levelDir / tile.imageName;

        if (!fs::exists(tilePath)) {
            // Try without leading zero in level directory
            char levelDir2[8];
            snprintf(levelDir2, sizeof(levelDir2), "L%d", tile.level);
            tilePath = fs::path(blocksPath) / levelDir2 / tile.imageName;

            if (!fs::exists(tilePath)) {
                return false;  // Skip missing tiles silently
            }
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
    fs::path dataFolder = folder / "Data";
    fs::path blocksJsonPath = dataFolder / "BlocksJson.json";
    fs::path blocksFolder = folder / "Blocks";

    if (mainJson.empty()) {
        // Try to detect scanner "Scan.txt" and parse coordinates directly
        fs::path scanTxt = folder / "Scan.txt";
        if (!fs::exists(scanTxt)) scanTxt = folder / "scan.txt";

        if (fs::exists(scanTxt)) {
            if (!parseScanTxt(scanTxt.string(), folderPath)) {
                return false;
            }

            // If ImagesPath provided, use it as blocksFolder
            if (!imagesSubfolder_.empty()) {
                blocksFolder = folder / imagesSubfolder_;
            } else {
                blocksFolder = folder;
            }
        }
        else {
            lastError_ = "No metadata JSON file found in folder";
            return false;
        }
    }
    else {
        // Parse metadata
        if (!parseMetadata(mainJson)) {
            return false;
        }

        // Find Data folder with BlocksJson.json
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
        if (!fs::exists(blocksFolder)) {
            blocksFolder = dataFolder / "Blocks";
        }
        if (!fs::exists(blocksFolder)) {
            lastError_ = "Blocks folder not found";
            return false;
        }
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
    fs::path dataFolder = folder / "Data";
    fs::path blocksJsonPath = dataFolder / "BlocksJson.json";
    fs::path blocksFolder = folder / "Blocks";

    if (mainJson.empty()) {
        // Try to detect scanner "Scan.txt" and parse coordinates directly
        fs::path scanTxt = folder / "Scan.txt";
        if (!fs::exists(scanTxt)) scanTxt = folder / "scan.txt";

        if (fs::exists(scanTxt)) {
            if (!parseScanTxt(scanTxt.string(), folderPath)) {
                return false;
            }

            // If ImagesPath provided, use it as blocksFolder
            if (!imagesSubfolder_.empty()) {
                blocksFolder = folder / imagesSubfolder_;
            } else {
                blocksFolder = folder;
            }
        }
        else {
            lastError_ = "No metadata JSON file found in folder";
            return false;
        }
    }
    else {
        // Parse metadata
        if (!parseMetadata(mainJson)) {
            return false;
        }

        // Find Data folder with BlocksJson.json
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
        if (!fs::exists(blocksFolder)) {
            blocksFolder = dataFolder / "Blocks";
        }
        if (!fs::exists(blocksFolder)) {
            lastError_ = "Blocks folder not found";
            return false;
        }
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
