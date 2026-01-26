#pragma once

#include <opencv2/opencv.hpp>
#include <vector>

namespace wsi {

// Estimate motion between two frames using feature matches.
// Returns homography matrix (3x3) and a boolean indicating success.
bool estimateHomography(const cv::Mat& img1,
                        const cv::Mat& img2,
                        cv::Mat& homography,
                        double ransacReprojThreshold = 3.0,
                        double confidence = 0.99);

// Optional global alignment using bundle adjustment (placeholder).
// Takes a vector of homographies and refines them to reduce drift.
// Returns true if optimization succeeded.
bool bundleAdjustment(std::vector<cv::Mat>& homographies);

} // namespace wsi
