// File: include/roi_processor.h
#pragma once
#include <opencv2/opencv.hpp>
#include <vector>
#include <functional>

namespace wsi {

// Structure to hold tile information with scan status
struct ScanTile {
    cv::Rect rect;           // Tile position in image coordinates
    double stageX;           // Stage X position (mm)
    double stageY;           // Stage Y position (mm)
    bool needsScan;          // Whether this tile contains tissue
    bool isScanned;          // Whether this tile has been scanned
    double tissueRatio;      // Percentage of tile containing tissue (0-1)
    int row;                 // Grid row index
    int col;                 // Grid column index
};

// ROI detection result
struct ROIResult {
    cv::Rect boundingBox;           // Overall bounding box of tissue
    cv::Mat tissueMask;             // Binary mask of tissue regions
    std::vector<cv::Point> contour; // Main tissue contour
    double tissueArea;              // Total tissue area in pixels
    double coverageRatio;           // Tissue coverage ratio
};

class ROIProcessor {
public:
    ROIProcessor();

    // Configuration
    void setTileSize(int size) { tileSize_ = size; }
    void setOverlap(double overlap) { overlap_ = overlap; }
    void setMinTissueRatio(double ratio) { minTissueRatio_ = ratio; }
    void setPixelToMm(double factor) { pixelToMm_ = factor; }

    // Detect ROI from a low-resolution preview image
    // Returns true if tissue is found
    bool detectROI(const cv::Mat& preview, ROIResult& result);

    // Generate scan tiles based on detected ROI
    // Only tiles with sufficient tissue content are marked for scanning
    std::vector<ScanTile> generateScanTiles(const ROIResult& roi, const cv::Size& imageSize);

    // Check if a specific region contains tissue (for boundary detection during scanning)
    bool containsTissue(const cv::Mat& region, double& tissueRatio);

    // Adaptive threshold for different staining types
    enum class StainType {
        HE,         // Hematoxylin & Eosin (pink/purple)
        PAP,        // Papanicolaou (multi-color)
        GIEMSA,     // Giemsa stain (blue/purple)
        UNSTAINED,  // Unstained/brightfield
        AUTO        // Auto-detect
    };
    void setStainType(StainType type) { stainType_ = type; }

    // Get current tile size
    int getTileSize() const { return tileSize_; }
    double getOverlap() const { return overlap_; }

private:
    cv::Mat preprocessImage(const cv::Mat& img);
    cv::Mat detectTissueByColor(const cv::Mat& img);
    cv::Mat detectTissueByIntensity(const cv::Mat& img);
    cv::Mat refineMask(const cv::Mat& mask);
    StainType autoDetectStain(const cv::Mat& img);

    int tileSize_ = 512;
    double overlap_ = 0.3;          // 30% overlap
    double minTissueRatio_ = 0.05;  // Minimum 5% tissue to scan a tile
    double pixelToMm_ = 0.001;      // Pixel to mm conversion factor
    StainType stainType_ = StainType::AUTO;
};

} // namespace wsi
