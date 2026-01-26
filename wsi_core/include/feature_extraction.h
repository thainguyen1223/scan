#pragma once

#include <opencv2/opencv.hpp>
#include <vector>

namespace wsi {

// Feature detector types
enum class FeatureDetector {
    ORB,      // Fast, patent-free, binary descriptors
    AKAZE,    // Accelerated-KAZE, good for deformable objects
    SIFT,     // Scale-Invariant Feature Transform (float descriptors)
    AUTO      // Automatically select: ORB -> AKAZE -> SIFT fallback
};

// Feature extraction configuration
struct FeatureConfig {
    FeatureDetector detector = FeatureDetector::AUTO;
    int minKeypoints = 50;           // Minimum keypoints to accept
    int maxKeypoints = 5000;         // Maximum keypoints to retain
    float loweRatioThreshold = 0.75f; // Lowe's ratio test threshold
    bool useRatioTest = true;        // Enable Lowe's ratio test
    bool crossCheck = false;         // Enable cross-check matching
};

// Extract keypoints and descriptors using specified detector
// Returns true if descriptors were extracted.
bool extractFeatures(const cv::Mat& image,
                     std::vector<cv::KeyPoint>& keypoints,
                     cv::Mat& descriptors,
                     FeatureDetector detector = FeatureDetector::AUTO);

// Extract features with full configuration
bool extractFeatures(const cv::Mat& image,
                     std::vector<cv::KeyPoint>& keypoints,
                     cv::Mat& descriptors,
                     const FeatureConfig& config);

// Match descriptors between two images
// Uses Hamming distance for binary descriptors (ORB, AKAZE)
// Uses L2 distance for float descriptors (SIFT)
// Returns a vector of good matches (filtered by ratio test if enabled)
std::vector<cv::DMatch> matchFeatures(const cv::Mat& desc1,
                                      const cv::Mat& desc2,
                                      bool useSift = false);

// Match features with Lowe's ratio test
std::vector<cv::DMatch> matchFeaturesWithRatioTest(const cv::Mat& desc1,
                                                    const cv::Mat& desc2,
                                                    float ratioThreshold = 0.75f);

// Get the detector type used for given descriptors
FeatureDetector getDetectorType(const cv::Mat& descriptors);

} // namespace wsi
