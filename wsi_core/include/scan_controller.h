// File: include/scan_controller.h
#pragma once
#include <fstream>
#include <filesystem>

#include "auto_stage.h"
#include "roi_processor.h"
#include "stitching_canvas.h"
#include <opencv2/opencv.hpp>
#include <vector>
#include <memory>
#include <functional>
#include <atomic>
#include <string>

namespace wsi {

// Forward declaration
class CameraAcquisition;

// Scan status enum
enum class ScanStatus {
    Idle,
    Initializing,
    DetectingROI,
    Planning,
    Scanning,
    Focusing,
    Paused,
    Completed,
    Failed,
    Cancelled
};

// Scan statistics
struct ScanStats {
    int totalTiles = 0;
    int scannedTiles = 0;
    int skippedTiles = 0;  // Tiles without tissue
    double elapsedSeconds = 0;
    double estimatedRemainingSeconds = 0;
    double coveragePercent = 0;
};

// Scan configuration
struct ScanConfig {
    double overlap = 0.3;          // Tile overlap (0-1)
    int tileSize = 512;            // Tile size in pixels
    // Tile export configuration
    std::string tileExportDir = "tiles";   // Export folder (relative path)
    bool enableTileExport = true;          // Enable/disable tile export

    bool enableAutoFocus = true;   // Auto-focus during scan
    int autoFocusInterval = 10;    // Auto-focus every N tiles
    bool useSerpentine = true;     // Use boustrophedon/serpentine pattern
    int settleTimeMs = 100;        // Stage settle time after move
    bool skipEmptyTiles = true;    // Skip tiles without tissue
    double minTissueRatio = 0.05;  // Minimum tissue ratio to scan
    bool enableRealTimeStitching = true;  // Stitch as we scan
    double pixelToMm = 0.001;      // Pixel to mm conversion factor
};

// Callback types
using ProgressCallback = std::function<void(int current, int total, const std::string& status)>;
using TileCapturedCallback = std::function<void(const cv::Mat& tile, int index, double x, double y)>;
using StatusCallback = std::function<void(ScanStatus status, const std::string& message)>;
using PreviewCallback = std::function<void(const cv::Mat& preview)>;

// Main scan controller class
class ScanController {
public:
    explicit ScanController(std::unique_ptr<StageInterface> stage);
    ~ScanController();

    // Configuration
    void setConfig(const ScanConfig& config);
    const ScanConfig& getConfig() const { return config_; }

    // Set camera for capture (optional - if not set, scan just moves stage)
    void setCamera(CameraAcquisition* camera) { camera_ = camera; }

    // Set canvas for real-time stitching
    void setCanvas(StitchingCanvas* canvas) { canvas_ = canvas; }

    // Initialization
    bool initialize();
    bool isInitialized() const { return initialized_; }

    // ROI detection from preview image
    bool detectROI(const cv::Mat& preview);
    const ROIResult& getROIResult() const { return roiResult_; }

    // Scan path planning
    bool planScanPath();
    const std::vector<ScanTile>& getScanTiles() const { return tiles_; }
    int getTileCount() const { return static_cast<int>(tiles_.size()); }

    // Generate preview of planned scan path
    cv::Mat generateScanPreview(const cv::Mat& background);

    // Main scan execution
    bool runScan();

    // Scan control
    void pauseScan();
    void resumeScan();
    void cancelScan();
    bool isPaused() const { return paused_; }
    bool isCancelled() const { return cancelled_; }

    // Status
    ScanStatus getStatus() const { return status_; }
    const ScanStats& getStats() const { return stats_; }
    std::string getStatusMessage() const { return statusMessage_; }

    // Callbacks
    void setProgressCallback(ProgressCallback cb) { progressCallback_ = std::move(cb); }
    void setTileCapturedCallback(TileCapturedCallback cb) { tileCapturedCallback_ = std::move(cb); }
    void setStatusCallback(StatusCallback cb) { statusCallback_ = std::move(cb); }
    void setPreviewCallback(PreviewCallback cb) { previewCallback_ = std::move(cb); }

    // Auto-focus
    bool autoFocus();
    double calculateFocusScore(const cv::Mat& img);

private:
    // Order tiles for serpentine (boustrophedon) scan pattern
    void applySerpentineOrder();

    // Capture a single tile
    cv::Mat captureTile();

    // Check if current position has tissue (for boundary detection)
    bool checkTissuePresent(const cv::Mat& tile);

    // Update statistics
    void updateStats();

    // Set status with message
    void setStatus(ScanStatus status, const std::string& message = "");

    // Stage
    std::unique_ptr<StageInterface> stage_;

    // Optional camera and canvas
    CameraAcquisition* camera_ = nullptr;
    StitchingCanvas* canvas_ = nullptr;

    // ROI processor
    ROIProcessor roiProcessor_;
    ROIResult roiResult_;

    // Scan tiles
    std::vector<ScanTile> tiles_;

    // Configuration
    ScanConfig config_;

    // State
    bool initialized_ = false;
    std::atomic<bool> paused_{false};
    std::atomic<bool> cancelled_{false};
    ScanStatus status_ = ScanStatus::Idle;
    std::string statusMessage_;
    ScanStats stats_;

    // Timing
    std::chrono::steady_clock::time_point scanStartTime_;

    // Callbacks
    ProgressCallback progressCallback_;
    TileCapturedCallback tileCapturedCallback_;
    StatusCallback statusCallback_;
    PreviewCallback previewCallback_;

    // Tile export logging
    std::ofstream tileLog_; // CSV log for exported tiles

    // Helper to export a captured tile
    void exportTile(const cv::Mat& img, int row, int col, double stageX, double stageY);

    int tilesSinceLastFocus_ = 0;
    double currentFocusZ_ = 0.0;
};

} // namespace wsi
