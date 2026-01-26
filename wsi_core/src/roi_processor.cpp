// File: src/roi_processor.cpp
#include "roi_processor.h"
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <iostream>

namespace wsi {

ROIProcessor::ROIProcessor() = default;

cv::Mat ROIProcessor::preprocessImage(const cv::Mat& img) {
    cv::Mat result;

    // Resize for faster processing if image is large
    cv::Mat working;
    double scale = 1.0;
    if (img.cols > 2000 || img.rows > 2000) {
        scale = 2000.0 / std::max(img.cols, img.rows);
        cv::resize(img, working, cv::Size(), scale, scale, cv::INTER_AREA);
    } else {
        working = img.clone();
    }

    // Apply slight Gaussian blur to reduce noise
    cv::GaussianBlur(working, result, cv::Size(5, 5), 0);

    return result;
}

ROIProcessor::StainType ROIProcessor::autoDetectStain(const cv::Mat& img) {
    // Convert to HSV for color analysis
    cv::Mat hsv;
    cv::cvtColor(img, hsv, cv::COLOR_BGR2HSV);

    // Calculate color histograms
    std::vector<cv::Mat> channels;
    cv::split(hsv, channels);

    // Analyze hue distribution
    cv::Mat hueHist;
    int histSize = 180;
    float range[] = {0, 180};
    const float* ranges[] = {range};
    cv::calcHist(&channels[0], 1, nullptr, cv::Mat(), hueHist, 1, &histSize, ranges);
    cv::normalize(hueHist, hueHist, 0, 1, cv::NORM_MINMAX);

    // Check for H&E (pink/purple: hue around 0-20 and 140-180)
    float pinkPurple = 0;
    for (int i = 0; i < 20; i++) pinkPurple += hueHist.at<float>(i);
    for (int i = 140; i < 180; i++) pinkPurple += hueHist.at<float>(i);

    // Check for PAP (multi-color including green/blue: hue 80-130)
    float greenBlue = 0;
    for (int i = 80; i < 130; i++) greenBlue += hueHist.at<float>(i);

    if (pinkPurple > 0.3) return StainType::HE;
    if (greenBlue > 0.2) return StainType::PAP;

    return StainType::UNSTAINED;
}

cv::Mat ROIProcessor::detectTissueByColor(const cv::Mat& img) {
    StainType stain = (stainType_ == StainType::AUTO) ? autoDetectStain(img) : stainType_;

    cv::Mat hsv, mask;
    cv::cvtColor(img, hsv, cv::COLOR_BGR2HSV);

    switch (stain) {
        case StainType::HE:
            // H&E: Detect pink/purple tissue
            // Hue: 0-20 (pink) or 140-180 (purple)
            // Saturation: 20-255 (exclude white background)
            {
                cv::Mat mask1, mask2;
                cv::inRange(hsv, cv::Scalar(0, 20, 50), cv::Scalar(20, 255, 230), mask1);
                cv::inRange(hsv, cv::Scalar(140, 20, 50), cv::Scalar(180, 255, 230), mask2);
                mask = mask1 | mask2;
            }
            break;

        case StainType::PAP:
            // PAP: Multi-color, detect non-white regions
            cv::inRange(hsv, cv::Scalar(0, 15, 30), cv::Scalar(180, 255, 235), mask);
            break;

        case StainType::GIEMSA:
            // Giemsa: Blue/purple (hue 100-140)
            cv::inRange(hsv, cv::Scalar(100, 30, 50), cv::Scalar(140, 255, 230), mask);
            break;

        default:
            // Unstained: Use intensity-based detection
            return detectTissueByIntensity(img);
    }

    return mask;
}

cv::Mat ROIProcessor::detectTissueByIntensity(const cv::Mat& img) {
    cv::Mat gray;
    if (img.channels() == 3) {
        cv::cvtColor(img, gray, cv::COLOR_BGR2GRAY);
    } else {
        gray = img.clone();
    }

    // Adaptive threshold for varying illumination
    cv::Mat mask;

    // First, use Otsu to find global threshold
    cv::threshold(gray, mask, 0, 255, cv::THRESH_BINARY_INV | cv::THRESH_OTSU);

    // Also detect regions that are significantly darker than background
    // Assuming background is bright (white slide)
    double meanVal = cv::mean(gray)[0];
    if (meanVal > 200) {
        // Bright background - tissue is darker
        cv::Mat darkMask;
        cv::threshold(gray, darkMask, static_cast<int>(meanVal - 30), 255, cv::THRESH_BINARY_INV);
        mask = mask | darkMask;
    }

    return mask;
}

cv::Mat ROIProcessor::refineMask(const cv::Mat& mask) {
    cv::Mat result = mask.clone();

    // Morphological operations to clean up the mask
    cv::Mat kernel3 = cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(3, 3));
    cv::Mat kernel7 = cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(7, 7));

    // Remove small noise
    cv::morphologyEx(result, result, cv::MORPH_OPEN, kernel3);

    // Fill small holes
    cv::morphologyEx(result, result, cv::MORPH_CLOSE, kernel7);

    // Remove small connected components
    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(result.clone(), contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);

    // Find the largest contour area to set threshold
    double maxArea = 0;
    for (const auto& contour : contours) {
        double area = cv::contourArea(contour);
        if (area > maxArea) maxArea = area;
    }

    // Keep only contours that are at least 1% of the largest
    double minArea = maxArea * 0.01;
    result = cv::Mat::zeros(mask.size(), CV_8UC1);

    for (const auto& contour : contours) {
        if (cv::contourArea(contour) >= minArea) {
            cv::drawContours(result, std::vector<std::vector<cv::Point>>{contour},
                           0, cv::Scalar(255), cv::FILLED);
        }
    }

    return result;
}

bool ROIProcessor::detectROI(const cv::Mat& preview, ROIResult& result) {
    if (preview.empty()) {
        std::cerr << "ROIProcessor: Empty preview image" << std::endl;
        return false;
    }

    // Preprocess
    cv::Mat processed = preprocessImage(preview);

    // Calculate scale if image was resized
    double scale = static_cast<double>(processed.cols) / preview.cols;

    // Detect tissue using color or intensity
    cv::Mat tissueMask;
    if (processed.channels() == 3) {
        tissueMask = detectTissueByColor(processed);
    } else {
        tissueMask = detectTissueByIntensity(processed);
    }

    // Refine the mask
    tissueMask = refineMask(tissueMask);

    // Find contours
    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(tissueMask.clone(), contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);

    if (contours.empty()) {
        std::cerr << "ROIProcessor: No tissue detected" << std::endl;
        return false;
    }

    // Find the largest contour (main tissue region)
    size_t maxIdx = 0;
    double maxArea = 0;
    for (size_t i = 0; i < contours.size(); i++) {
        double area = cv::contourArea(contours[i]);
        if (area > maxArea) {
            maxArea = area;
            maxIdx = i;
        }
    }

    // Scale contour back to original coordinates
    std::vector<cv::Point> mainContour = contours[maxIdx];
    for (auto& pt : mainContour) {
        pt.x = static_cast<int>(pt.x / scale);
        pt.y = static_cast<int>(pt.y / scale);
    }

    // Calculate bounding box with margin
    cv::Rect bbox = cv::boundingRect(mainContour);
    int marginX = static_cast<int>(bbox.width * 0.05);
    int marginY = static_cast<int>(bbox.height * 0.05);

    bbox.x = std::max(0, bbox.x - marginX);
    bbox.y = std::max(0, bbox.y - marginY);
    bbox.width = std::min(preview.cols - bbox.x, bbox.width + 2 * marginX);
    bbox.height = std::min(preview.rows - bbox.y, bbox.height + 2 * marginY);

    // Scale mask back to original size
    cv::Mat originalMask;
    cv::resize(tissueMask, originalMask, preview.size(), 0, 0, cv::INTER_NEAREST);

    // Fill result
    result.boundingBox = bbox;
    result.tissueMask = originalMask;
    result.contour = mainContour;
    result.tissueArea = maxArea / (scale * scale);  // Scale area back
    result.coverageRatio = result.tissueArea / (preview.cols * preview.rows);

    std::cout << "ROIProcessor: Detected tissue region " << bbox
              << " (coverage: " << (result.coverageRatio * 100) << "%)" << std::endl;

    return true;
}

std::vector<ScanTile> ROIProcessor::generateScanTiles(const ROIResult& roi, const cv::Size& imageSize) {
    std::vector<ScanTile> tiles;

    // Calculate step size based on overlap
    int step = static_cast<int>(tileSize_ * (1.0 - overlap_));

    // Calculate grid dimensions
    int startX = roi.boundingBox.x;
    int startY = roi.boundingBox.y;
    int endX = roi.boundingBox.x + roi.boundingBox.width;
    int endY = roi.boundingBox.y + roi.boundingBox.height;

    int row = 0;
    for (int y = startY; y < endY; y += step) {
        int col = 0;
        for (int x = startX; x < endX; x += step) {
            ScanTile tile;

            // Calculate tile rectangle
            tile.rect.x = x;
            tile.rect.y = y;
            tile.rect.width = std::min(tileSize_, imageSize.width - x);
            tile.rect.height = std::min(tileSize_, imageSize.height - y);

            // Convert to stage coordinates
            tile.stageX = x * pixelToMm_;
            tile.stageY = y * pixelToMm_;

            // Grid position
            tile.row = row;
            tile.col = col;

            // Check tissue content in this tile
            cv::Rect safeRect = tile.rect & cv::Rect(0, 0, roi.tissueMask.cols, roi.tissueMask.rows);
            if (safeRect.width > 0 && safeRect.height > 0) {
                cv::Mat tileRegion = roi.tissueMask(safeRect);
                int tissuePixels = cv::countNonZero(tileRegion);
                tile.tissueRatio = static_cast<double>(tissuePixels) / (tile.rect.width * tile.rect.height);
            } else {
                tile.tissueRatio = 0;
            }

            // Mark tile for scanning if it has enough tissue
            tile.needsScan = (tile.tissueRatio >= minTissueRatio_);
            tile.isScanned = false;

            if (tile.needsScan) {
                tiles.push_back(tile);
            }

            col++;
        }
        row++;
    }

    std::cout << "ROIProcessor: Generated " << tiles.size() << " tiles to scan" << std::endl;

    return tiles;
}

bool ROIProcessor::containsTissue(const cv::Mat& region, double& tissueRatio) {
    if (region.empty()) {
        tissueRatio = 0;
        return false;
    }

    cv::Mat mask;
    if (region.channels() == 3) {
        mask = detectTissueByColor(region);
    } else {
        mask = detectTissueByIntensity(region);
    }

    int tissuePixels = cv::countNonZero(mask);
    tissueRatio = static_cast<double>(tissuePixels) / (region.cols * region.rows);

    return tissueRatio >= minTissueRatio_;
}

} // namespace wsi
