#pragma once

#include <string>
#include <vector>
#include <opencv2/opencv.hpp>

namespace wsi {

class StitchingCanvas;

// Structure to hold LandingMed tile metadata
struct LandingMedTile {
    int index;
    int level;
    int column;
    int row;
    int coreX;
    int coreY;
    int coreWidth;
    int coreHeight;
    int imageX;
    int imageY;
    int imageWidth;
    int imageHeight;
    std::string imageName;
    double blueBackground;
    double greenBackground;
    double redBackground;
};

// Structure to hold LandingMed scan information
struct LandingMedScanInfo {
    std::string sampleId;
    std::string sampleType;
    int columns;
    int rows;
    int fieldCount;
    int blockLevelCount;
    std::vector<int> blockColumns;
    std::vector<int> blockRows;
    double blockCoreSizeWidth;
    double blockCoreSizeHeight;
    double overviewWidth;
    double overviewHeight;
    double stitchingParamsA;
    double stitchingParamsB;
    double stitchingParamsC;
    double stitchingParamsD;
    int cameraWidth;
    int cameraHeight;
};

// LandingMed format importer for PathoCam
// Reads YFB-T001 format and imports into StitchingCanvas
class LandingMedImporter {
public:
    LandingMedImporter();
    ~LandingMedImporter();

    // Import a LandingMed folder (containing YFB-*.json and Blocks folder)
    // Returns true on success
    bool import(const std::string& folderPath, StitchingCanvas& canvas);

    // Import only the base level (L00) for faster preview
    bool importBaseLevel(const std::string& folderPath, StitchingCanvas& canvas);

    // Get scan information after parsing
    const LandingMedScanInfo& getScanInfo() const { return scanInfo_; }

    // Get list of tiles (populated after parsing metadata)
    const std::vector<LandingMedTile>& getTiles() const { return tiles_; }

    // Get last error message
    const std::string& getLastError() const { return lastError_; }

    // Progress callback type: (currentTile, totalTiles)
    using ProgressCallback = std::function<void(int, int)>;

    // Set progress callback for import operation
    void setProgressCallback(ProgressCallback callback) { progressCallback_ = callback; }

private:
    // Parse YFB-*.json metadata file
    bool parseMetadata(const std::string& jsonPath);

    // Parse BlocksJson.json tile coordinates
    bool parseBlocksJson(const std::string& jsonPath);

    // Parse Scan.txt (or similar) produced by scanner to build tiles list
    bool parseScanTxt(const std::string& txtPath, const std::string& folderPath);

    // Load and insert a single tile into canvas
    bool loadTile(const std::string& blocksPath, const LandingMedTile& tile, StitchingCanvas& canvas);

    // Find the main JSON file in folder
    std::string findMainJson(const std::string& folderPath);

    LandingMedScanInfo scanInfo_;
    std::vector<LandingMedTile> tiles_;
    std::string lastError_;
    ProgressCallback progressCallback_;
    // If a raw scanner TXT is used, this stores the images subfolder name (e.g., "Images")
    std::string imagesSubfolder_;
    // Whether the last parse used a Scan.txt (raw scanner folder)
    bool usedScanTxt_ = false;
};

} // namespace wsi
