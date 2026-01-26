#include "feature_extraction.h"
#include <opencv2/opencv.hpp>
#include <opencv2/features2d.hpp>
#include <algorithm>
#include <iostream>

// SIFT is in opencv_contrib xfeatures2d, but in OpenCV 4.4+ it moved to main features2d
#if CV_VERSION_MAJOR >= 4 && CV_VERSION_MINOR >= 4
    // SIFT is in cv:: namespace in OpenCV 4.4+
#else
    #include <opencv2/xfeatures2d.hpp>
    namespace cv {
        using SIFT = cv::xfeatures2d::SIFT;
    }
#endif

namespace wsi {

// Helper to extract with specific detector
static bool extractWithORB(const cv::Mat& image,
                           std::vector<cv::KeyPoint>& keypoints,
                           cv::Mat& descriptors,
                           int maxKeypoints) {
    cv::Ptr<cv::ORB> orb = cv::ORB::create(maxKeypoints);
    orb->detectAndCompute(image, cv::noArray(), keypoints, descriptors);
    return !descriptors.empty();
}

static bool extractWithAKAZE(const cv::Mat& image,
                             std::vector<cv::KeyPoint>& keypoints,
                             cv::Mat& descriptors,
                             int maxKeypoints) {
    cv::Ptr<cv::AKAZE> akaze = cv::AKAZE::create();
    akaze->detectAndCompute(image, cv::noArray(), keypoints, descriptors);

    // AKAZE doesn't have built-in max keypoints, so we sort by response and trim
    if (!descriptors.empty() && static_cast<int>(keypoints.size()) > maxKeypoints) {
        // Sort keypoints by response (strongest first)
        std::vector<std::pair<float, int>> responseIdx;
        for (size_t i = 0; i < keypoints.size(); ++i) {
            responseIdx.emplace_back(keypoints[i].response, static_cast<int>(i));
        }
        std::sort(responseIdx.begin(), responseIdx.end(),
                  [](const auto& a, const auto& b) { return a.first > b.first; });

        // Keep top maxKeypoints
        std::vector<cv::KeyPoint> filteredKp;
        cv::Mat filteredDesc;
        for (int i = 0; i < maxKeypoints && i < static_cast<int>(responseIdx.size()); ++i) {
            int idx = responseIdx[i].second;
            filteredKp.push_back(keypoints[idx]);
            filteredDesc.push_back(descriptors.row(idx));
        }
        keypoints = std::move(filteredKp);
        descriptors = filteredDesc;
    }

    return !descriptors.empty();
}

static bool extractWithSIFT(const cv::Mat& image,
                            std::vector<cv::KeyPoint>& keypoints,
                            cv::Mat& descriptors,
                            int maxKeypoints) {
    cv::Ptr<cv::SIFT> sift = cv::SIFT::create(maxKeypoints);
    sift->detectAndCompute(image, cv::noArray(), keypoints, descriptors);
    return !descriptors.empty();
}

FeatureDetector getDetectorType(const cv::Mat& descriptors) {
    if (descriptors.empty()) {
        return FeatureDetector::AUTO;
    }

    // SIFT has 128-dim float descriptors
    if (descriptors.type() == CV_32F && descriptors.cols == 128) {
        return FeatureDetector::SIFT;
    }

    // ORB has 32-byte (256-bit) binary descriptors
    if (descriptors.type() == CV_8U && descriptors.cols == 32) {
        return FeatureDetector::ORB;
    }

    // AKAZE has 61-byte (486-bit) binary descriptors by default
    if (descriptors.type() == CV_8U && descriptors.cols == 61) {
        return FeatureDetector::AKAZE;
    }

    // Default to ORB for other binary descriptors
    if (descriptors.type() == CV_8U) {
        return FeatureDetector::ORB;
    }

    return FeatureDetector::SIFT;
}

bool extractFeatures(const cv::Mat& image,
                     std::vector<cv::KeyPoint>& keypoints,
                     cv::Mat& descriptors,
                     FeatureDetector detector) {
    FeatureConfig config;
    config.detector = detector;
    return extractFeatures(image, keypoints, descriptors, config);
}

bool extractFeatures(const cv::Mat& image,
                     std::vector<cv::KeyPoint>& keypoints,
                     cv::Mat& descriptors,
                     const FeatureConfig& config) {
    keypoints.clear();
    descriptors = cv::Mat();

    // Convert to grayscale if needed
    cv::Mat gray;
    if (image.channels() > 1) {
        cv::cvtColor(image, gray, cv::COLOR_BGR2GRAY);
    } else {
        gray = image;
    }

    bool success = false;

    switch (config.detector) {
        case FeatureDetector::ORB:
            success = extractWithORB(gray, keypoints, descriptors, config.maxKeypoints);
            break;

        case FeatureDetector::AKAZE:
            success = extractWithAKAZE(gray, keypoints, descriptors, config.maxKeypoints);
            break;

        case FeatureDetector::SIFT:
            success = extractWithSIFT(gray, keypoints, descriptors, config.maxKeypoints);
            break;

        case FeatureDetector::AUTO:
        default:
            // Try ORB first (fastest)
            if (extractWithORB(gray, keypoints, descriptors, config.maxKeypoints)) {
                if (static_cast<int>(keypoints.size()) >= config.minKeypoints) {
                    return true;
                }
            }

            // Fallback to AKAZE (more robust for blurry/low-contrast images)
            if (extractWithAKAZE(gray, keypoints, descriptors, config.maxKeypoints)) {
                if (static_cast<int>(keypoints.size()) >= config.minKeypoints) {
                    return true;
                }
            }

            // Final fallback to SIFT (most robust, but slower)
            success = extractWithSIFT(gray, keypoints, descriptors, config.maxKeypoints);
            break;
    }

    return success && static_cast<int>(keypoints.size()) >= config.minKeypoints;
}

std::vector<cv::DMatch> matchFeaturesWithRatioTest(const cv::Mat& desc1,
                                                    const cv::Mat& desc2,
                                                    float ratioThreshold) {
    std::vector<cv::DMatch> goodMatches;

    if (desc1.empty() || desc2.empty()) {
        return goodMatches;
    }

    // Determine distance metric based on descriptor type
    int normType;
    if (desc1.type() == CV_8U) {
        // Binary descriptors (ORB, AKAZE)
        normType = cv::NORM_HAMMING;
    } else {
        // Float descriptors (SIFT)
        normType = cv::NORM_L2;
    }

    // Find 2 best matches for each descriptor (for ratio test)
    cv::BFMatcher matcher(normType);
    std::vector<std::vector<cv::DMatch>> knnMatches;
    matcher.knnMatch(desc1, desc2, knnMatches, 2);

    // Apply Lowe's ratio test
    for (const auto& match : knnMatches) {
        if (match.size() >= 2) {
            // Check if the best match is significantly better than second best
            if (match[0].distance < ratioThreshold * match[1].distance) {
                goodMatches.push_back(match[0]);
            }
        } else if (match.size() == 1) {
            // If only one match found, include it (no ratio test possible)
            goodMatches.push_back(match[0]);
        }
    }

    return goodMatches;
}

std::vector<cv::DMatch> matchFeatures(const cv::Mat& desc1,
                                      const cv::Mat& desc2,
                                      bool useSift) {
    // Use ratio test by default for better quality matches
    return matchFeaturesWithRatioTest(desc1, desc2, 0.75f);
}

} // namespace wsi
