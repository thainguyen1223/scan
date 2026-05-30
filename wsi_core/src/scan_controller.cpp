// File: src/scan_controller.cpp
#include "scan_controller.h"
#include "preprocess.h"
#include <filesystem>
#include <fstream>
#include <sstream>

#include "camera_acquisition.h"
#include <iostream>
#include <thread>
#include <chrono>
#include <algorithm>
#include <cmath>
#include <map>

namespace wsi {

ScanController::ScanController(std::unique_ptr<StageInterface> stage)
    : stage_(std::move(stage)) {
    roiProcessor_.setTileSize(config_.tileSize);
    roiProcessor_.setOverlap(config_.overlap);
    roiProcessor_.setMinTissueRatio(config_.minTissueRatio);
    roiProcessor_.setPixelToMm(config_.pixelToMm);
}

ScanController::~ScanController() {
    cancelScan();
}

void ScanController::setConfig(const ScanConfig& config) {
    config_ = config;
    roiProcessor_.setTileSize(config_.tileSize);
    roiProcessor_.setOverlap(config_.overlap);
    roiProcessor_.setMinTissueRatio(config_.minTissueRatio);
    roiProcessor_.setPixelToMm(config_.pixelToMm);
}

bool ScanController::initialize() {
    setStatus(ScanStatus::Initializing, "Initializing stage...");

    if (!stage_) {
        setStatus(ScanStatus::Failed, "No stage configured");
        return false;
    }

    if (!stage_->initialize()) {
        setStatus(ScanStatus::Failed, "Stage initialization failed");
        return false;
    }

    // Home the stage
    if (!stage_->home()) {
        setStatus(ScanStatus::Failed, "Stage homing failed");
        return false;
    }

    initialized_ = true;
    setStatus(ScanStatus::Idle, "Ready");
    return true;
}

bool ScanController::detectROI(const cv::Mat& preview) {
    setStatus(ScanStatus::DetectingROI, "Detecting tissue region...");

    if (preview.empty()) {
        setStatus(ScanStatus::Failed, "Empty preview image");
        return false;
    }

    if (!roiProcessor_.detectROI(preview, roiResult_)) {
        setStatus(ScanStatus::Failed, "No tissue detected");
        return false;
    }

    std::cout << "ROI detected: " << roiResult_.boundingBox
              << " (coverage: " << (roiResult_.coverageRatio * 100) << "%)" << std::endl;

    setStatus(ScanStatus::Idle, "ROI detected");
    return true;
}

bool ScanController::planScanPath() {
    setStatus(ScanStatus::Planning, "Planning scan path...");

    if (roiResult_.tissueMask.empty()) {
        setStatus(ScanStatus::Failed, "No ROI detected - run detectROI first");
        return false;
    }

    // Generate tiles based on ROI
    tiles_ = roiProcessor_.generateScanTiles(roiResult_,
        cv::Size(roiResult_.tissueMask.cols, roiResult_.tissueMask.rows));

    if (tiles_.empty()) {
        setStatus(ScanStatus::Failed, "No tiles to scan");
        return false;
    }

    // Apply serpentine pattern if enabled
    if (config_.useSerpentine) {
        applySerpentineOrder();
    }

    stats_.totalTiles = static_cast<int>(tiles_.size());
    stats_.scannedTiles = 0;
    stats_.skippedTiles = 0;

    std::cout << "Scan path planned: " << tiles_.size() << " tiles" << std::endl;

    setStatus(ScanStatus::Idle, "Scan path ready");
    return true;
}

void ScanController::applySerpentineOrder() {
    if (tiles_.empty()) return;

    // Group tiles by row — copy values, never store pointers into tiles_
    // (pointers become dangling after tiles_ = std::move(ordered)).
    std::map<int, std::vector<ScanTile>> rows;
    for (const auto& tile : tiles_) {
        rows[tile.row].push_back(tile);
    }

    // Sort each row by physical column (ascending = left → right)
    for (auto& [row, rowTiles] : rows) {
        std::sort(rowTiles.begin(), rowTiles.end(),
            [](const ScanTile& a, const ScanTile& b) {
                return a.col < b.col;   // physical grid column, matches stageX
            });
    }

    // Rebuild in boustrophedon/snake order.
    // std::map iterates keys ascending, so rows are processed top → bottom.
    // Even rows (0-indexed ordinal): left → right
    // Odd  rows (0-indexed ordinal): right → left
    tiles_.clear();
    tiles_.reserve(rows.size() * (rows.empty() ? 1 : rows.begin()->second.size()));

    bool forward = true;
    for (auto& [row, rowTiles] : rows) {
        if (forward) {
            for (auto& tile : rowTiles)
                tiles_.push_back(tile);
        } else {
            for (auto it = rowTiles.rbegin(); it != rowTiles.rend(); ++it)
                tiles_.push_back(*it);
        }
        forward = !forward;
    }
}

cv::Mat ScanController::generateScanPreview(const cv::Mat& background) {
    cv::Mat preview;
    if (background.channels() == 1) {
        cv::cvtColor(background, preview, cv::COLOR_GRAY2BGR);
    } else {
        preview = background.clone();
    }

    // Draw ROI bounding box
    cv::rectangle(preview, roiResult_.boundingBox, cv::Scalar(0, 255, 0), 2);

    // Draw tiles
    for (size_t i = 0; i < tiles_.size(); i++) {
        const auto& tile = tiles_[i];

        cv::Scalar color;
        if (tile.isScanned) {
            color = cv::Scalar(0, 255, 0);  // Green - scanned
        } else if (!tile.needsScan) {
            color = cv::Scalar(128, 128, 128);  // Gray - skipped
        } else {
            // Color based on tissue ratio
            int intensity = static_cast<int>(tile.tissueRatio * 255);
            color = cv::Scalar(0, intensity, 255 - intensity);  // Red to Yellow gradient
        }

        cv::rectangle(preview, tile.rect, color, 1);

        // Draw scan order number
        if (tile.needsScan && !tile.isScanned) {
            cv::putText(preview, std::to_string(i + 1),
                cv::Point(tile.rect.x + 5, tile.rect.y + 20),
                cv::FONT_HERSHEY_SIMPLEX, 0.4, cv::Scalar(255, 255, 255), 1);
        }
    }

    // Draw current position marker if scanning
    if (status_ == ScanStatus::Scanning && stage_) {
        auto pos = stage_->getPosition();
        int px = static_cast<int>(pos.x / config_.pixelToMm);
        int py = static_cast<int>(pos.y / config_.pixelToMm);
        cv::circle(preview, cv::Point(px, py), 10, cv::Scalar(0, 0, 255), 2);
        cv::circle(preview, cv::Point(px, py), 3, cv::Scalar(0, 0, 255), -1);
    }

    return preview;
}




// Helper to export a captured tile to PNG and log coordinates
void ScanController::exportTile(const cv::Mat& img, int row, int col, double stageX, double stageY) {
    if (!config_.enableTileExport) return;
    try {
        std::filesystem::create_directories(config_.tileExportDir);
        std::ostringstream filename;
        filename << "tile_r" << row << "_c" << col << ".png";
        std::string filepath = config_.tileExportDir + "/" + filename.str();
        cv::imwrite(filepath, img);
        if (tileLog_.is_open()) {
            tileLog_ << filename.str() << "," << stageX << "," << stageY << "\n";
            tileLog_.flush();
        }
    } catch (const std::exception& e) {
        std::cerr << "Export tile error: " << e.what() << std::endl;
    }
}

bool ScanController::runScan() {
    if (!initialized_) {
        setStatus(ScanStatus::Failed, "Not initialized");
        return false;
    }

    if (tiles_.empty()) {
        setStatus(ScanStatus::Failed, "No scan path planned");
        return false;
    }

    setStatus(ScanStatus::Scanning, "Starting scan...");
    cancelled_ = false;
    paused_ = false;
    // Open tile export log if enabled
    if (config_.enableTileExport) {
        std::filesystem::create_directories(config_.tileExportDir);
        std::string csvPath = config_.tileExportDir + "/tiles.csv";
        tileLog_.open(csvPath, std::ios::out | std::ios::app);
        if (tileLog_.is_open()) {
            tileLog_ << "filename,stageX,stageY\n";
        }
    }

    scanStartTime_ = std::chrono::steady_clock::now();
    stats_.scannedTiles = 0;
    stats_.skippedTiles = 0;
    tilesSinceLastFocus_ = 0;

    for (size_t i = 0; i < tiles_.size(); i++) {
        // Check for cancel
        if (cancelled_) {
            setStatus(ScanStatus::Cancelled, "Scan cancelled by user");
            return false;
        }

        // Check for pause
        while (paused_ && !cancelled_) {
            setStatus(ScanStatus::Paused, "Scan paused");
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (cancelled_) {
            setStatus(ScanStatus::Cancelled, "Scan cancelled by user");
            return false;
        }

        auto& tile = tiles_[i];

        // Skip tiles marked as not needing scan (no tissue)
        if (config_.skipEmptyTiles && !tile.needsScan) {
            stats_.skippedTiles++;
            tile.isScanned = true;
            continue;
        }

        // Update status
        setStatus(ScanStatus::Scanning,
            "Scanning tile " + std::to_string(i + 1) + "/" + std::to_string(tiles_.size()));

        // Move stage to tile position
        if (!stage_->moveTo(tile.stageX, tile.stageY)) {
            std::cerr << "Failed to move stage to " << tile.stageX << "," << tile.stageY << std::endl;
            setStatus(ScanStatus::Failed, "Stage movement failed");
            return false;
        }

        // Wait for stage to settle
        stage_->waitForMove();
        std::this_thread::sleep_for(std::chrono::milliseconds(config_.settleTimeMs));

        // Auto-focus if enabled
        if (config_.enableAutoFocus && tilesSinceLastFocus_ >= config_.autoFocusInterval) {
            setStatus(ScanStatus::Focusing, "Auto-focusing...");
            if (autoFocus()) {
                tilesSinceLastFocus_ = 0;
            }
        }

        // Capture tile
        cv::Mat captured = captureTile();
        if (!captured.empty()) {
            // Apply sharpening for scan quality
            captured = wsi::sharpenForScan(captured);
            // Check if tile actually has tissue (real-time boundary detection)
            double tissueRatio = 0;
            bool hasTissue = roiProcessor_.containsTissue(captured, tissueRatio);

            if (config_.skipEmptyTiles && !hasTissue) {
                std::cout << "Tile " << i << " has no tissue (ratio: " << tissueRatio
                         << "), skipping" << std::endl;
                stats_.skippedTiles++;
                tile.isScanned = true;
                continue;
            }

            // Export tile if enabled
            exportTile(captured, tile.row, tile.col, tile.stageX, tile.stageY);
            // Add to canvas for real-time stitching
            if (config_.enableRealTimeStitching && canvas_) {
                canvas_->insertTile(0, captured, tile.rect.x, tile.rect.y);
            }

            // Notify via callback
            if (tileCapturedCallback_) {
                tileCapturedCallback_(captured, static_cast<int>(i), tile.stageX, tile.stageY);
            }

            tile.isScanned = true;
            stats_.scannedTiles++;
            tilesSinceLastFocus_++;
        }

        // Update statistics
        updateStats();

        // Progress callback
        if (progressCallback_) {
            progressCallback_(static_cast<int>(i + 1), static_cast<int>(tiles_.size()),
                statusMessage_);
        }

        // Generate and send preview periodically
        if (previewCallback_ && (i % 10 == 0 || i == tiles_.size() - 1)) {
            if (canvas_) {
                cv::Mat preview = canvas_->exportLevel(0);
                if (!preview.empty()) {
                    previewCallback_(preview);
                }
            }
        }
    }

    setStatus(ScanStatus::Completed, "Scan completed");
    std::cout << "Scan completed: " << stats_.scannedTiles << " tiles scanned, "
              << stats_.skippedTiles << " skipped" << std::endl;
    // Close tile export log if open
    if (tileLog_.is_open()) {
        tileLog_.close();
    }

    return true;
}

void ScanController::pauseScan() {
    paused_ = true;
}

void ScanController::resumeScan() {
    paused_ = false;
}

void ScanController::cancelScan() {
    cancelled_ = true;
    if (stage_) {
        stage_->stop();
    }
}

cv::Mat ScanController::captureTile() {
    if (!camera_) {
        // Return empty mat if no camera - for testing
        return cv::Mat();
    }

    // Capture frame from camera
    return camera_->getCurrentFrame();
}

bool ScanController::checkTissuePresent(const cv::Mat& tile) {
    double tissueRatio = 0;
    return roiProcessor_.containsTissue(tile, tissueRatio);
}

bool ScanController::autoFocus() {
    if (!stage_ || !camera_) return false;

    const int numSteps = 11;  // Number of Z positions to try
    const double stepSize = 0.05;  // 50 microns per step
    const double range = stepSize * (numSteps - 1) / 2;

    double startZ = stage_->getPosition().z;
    double bestZ = startZ;
    double bestScore = 0;

    // Search through Z positions
    for (int i = 0; i < numSteps; i++) {
        double z = startZ - range + i * stepSize;

        if (!stage_->moveToZ(z)) continue;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));

        cv::Mat frame = camera_->getCurrentFrame();
        if (frame.empty()) continue;

        double score = calculateFocusScore(frame);
        if (score > bestScore) {
            bestScore = score;
            bestZ = z;
        }
    }

    // Move to best focus position
    currentFocusZ_ = bestZ;
    return stage_->moveToZ(bestZ);
}

double ScanController::calculateFocusScore(const cv::Mat& img) {
    cv::Mat gray;
    if (img.channels() == 3) {
        cv::cvtColor(img, gray, cv::COLOR_BGR2GRAY);
    } else {
        gray = img;
    }

    // Use Laplacian variance as focus measure
    cv::Mat laplacian;
    cv::Laplacian(gray, laplacian, CV_64F);

    cv::Scalar mean, stddev;
    cv::meanStdDev(laplacian, mean, stddev);

    return stddev[0] * stddev[0];  // Variance of Laplacian
}

void ScanController::updateStats() {
    auto now = std::chrono::steady_clock::now();
    stats_.elapsedSeconds = std::chrono::duration<double>(now - scanStartTime_).count();

    if (stats_.scannedTiles > 0) {
        double avgTimePerTile = stats_.elapsedSeconds / stats_.scannedTiles;
        int remainingTiles = stats_.totalTiles - stats_.scannedTiles - stats_.skippedTiles;
        stats_.estimatedRemainingSeconds = avgTimePerTile * remainingTiles;
    }

    stats_.coveragePercent = 100.0 * (stats_.scannedTiles + stats_.skippedTiles) / stats_.totalTiles;
}

void ScanController::setStatus(ScanStatus status, const std::string& message) {
    status_ = status;
    statusMessage_ = message;

    if (statusCallback_) {
        statusCallback_(status, message);
    }

    std::cout << "[ScanController] " << message << std::endl;
}

} // namespace wsi
