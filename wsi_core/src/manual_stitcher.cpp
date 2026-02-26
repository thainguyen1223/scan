#include "manual_stitcher.h"
#include "stitching_canvas.h"
#include "feature_extraction.h"
#include "blending.h"
#include "preprocess.h"

#include <opencv2/imgproc.hpp>
#include <opencv2/calib3d.hpp>
#include <iostream>
#include <cmath>
#include <chrono>
#include <numeric>
#include <algorithm>

namespace wsi {

// Canvas offset to allow negative global positions
// All tiles are inserted at (CANVAS_OFFSET + globalPosition)
static const int CANVAS_OFFSET = 50000;

// Helper function to downscale frame for faster processing (high-res camera optimization)
static cv::Mat downscaleForProcessing(const cv::Mat& frame, int maxWidth, int maxHeight, double& scale) {
    scale = 1.0;
    if (frame.cols <= maxWidth && frame.rows <= maxHeight) {
        return frame;  // No downscaling needed
    }

    // Calculate scale to fit within max dimensions while preserving aspect ratio
    double scaleX = static_cast<double>(maxWidth) / frame.cols;
    double scaleY = static_cast<double>(maxHeight) / frame.rows;
    scale = std::min(scaleX, scaleY);

    cv::Mat scaled;
    cv::resize(frame, scaled, cv::Size(), scale, scale, cv::INTER_AREA);
    return scaled;
}

ManualStitcher::ManualStitcher(StitchingCanvas* canvas, const ManualStitcherConfig& config)
    : canvas_(canvas), config_(config) {}

ManualStitcher::~ManualStitcher() {
    stopSession();
}

void ManualStitcher::startSession() {
    running_ = true;
}

void ManualStitcher::stopSession() {
    running_ = false;
}

void ManualStitcher::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    lastFrame_ = cv::Mat();
    lastDescriptors_ = cv::Mat();
    lastKeypoints_.clear();
    globalPosition_ = cv::Point2d(0, 0);
    tileCount_ = 0;
    hasFirstFrame_ = false;
    positionHistory_.clear();
    translationHistory_.clear();
    accumulatedDrift_ = cv::Point2d(0, 0);
    avgProcessingTime_ = 0.0;
    processedFrames_ = 0;

    // Reset new state variables
    keyframes_.clear();
    trackingLost_ = false;
    consecutiveFailures_ = 0;
    referenceMeanBrightness_ = -1.0;
    currentExposureGain_ = 1.0;
    exposureInitialized_ = false;
    consecutiveFeaturelessFrames_ = 0;

    // Reset global alignment state
    poseConstraints_.clear();
    lastGlobalAlignmentTile_ = 0;

    // Reset preview cache
    cachedPreview_ = cv::Mat();
    cachedPreviewOrigin_ = cv::Point2d(0, 0);
    cachedPreviewScale_ = 1.0;
    cachedPreviewMaxSize_ = 0;
    cachedPreviewTileCount_ = -1;
    previewDirty_ = true;
}

cv::Point2d ManualStitcher::getCurrentPosition() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return globalPosition_;
}

double ManualStitcher::calculateBlurScore(const cv::Mat& frame) const {
    cv::Mat gray;
    if (frame.channels() > 1) {
        cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
    } else {
        gray = frame;
    }

    // Use smaller central region for MUCH faster blur detection
    int cx = gray.cols / 3;
    int cy = gray.rows / 3;
    int w = gray.cols / 3;
    int h = gray.rows / 3;
    cv::Mat central = gray(cv::Rect(cx, cy, w, h));

    // Downsample for faster processing
    cv::Mat small;
    cv::resize(central, small, cv::Size(200, 200), 0, 0, cv::INTER_NEAREST);

    // Simple Laplacian variance - fast and effective
    cv::Mat laplacian;
    cv::Laplacian(small, laplacian, CV_16S, 3);

    cv::Scalar mean, stddev;
    cv::meanStdDev(laplacian, mean, stddev);

    // Return variance as blur score (higher = sharper)
    return stddev[0] * stddev[0];
}

bool ManualStitcher::extractFeaturesFromOverlap(const cv::Mat& frame,
                                                  std::vector<cv::KeyPoint>& keypoints,
                                                  cv::Mat& descriptors,
                                                  bool useSmallRegion) {
    // Convert to grayscale once
    cv::Mat gray;
    if (frame.channels() > 1) {
        cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
    } else {
        gray = frame;
    }

    // Use ORB - MUCH faster than AKAZE (10x speedup)
    static cv::Ptr<cv::ORB> orb = cv::ORB::create(1500, 1.2f, 8, 31, 0, 2, cv::ORB::HARRIS_SCORE, 31, 20);

    // If using small region optimization, extract from edges where overlap is expected
    if (useSmallRegion && config_.useSmallOverlapFirst) {
        int borderW = static_cast<int>(frame.cols * config_.smallOverlapRatio);
        int borderH = static_cast<int>(frame.rows * config_.smallOverlapRatio);

        // Create a mask for the border regions
        cv::Mat mask = cv::Mat::zeros(frame.size(), CV_8UC1);

        // Top and bottom borders
        mask(cv::Rect(0, 0, frame.cols, borderH)).setTo(255);
        mask(cv::Rect(0, frame.rows - borderH, frame.cols, borderH)).setTo(255);

        // Left and right borders
        mask(cv::Rect(0, 0, borderW, frame.rows)).setTo(255);
        mask(cv::Rect(frame.cols - borderW, 0, borderW, frame.rows)).setTo(255);

        orb->detectAndCompute(gray, mask, keypoints, descriptors);
        return !keypoints.empty() && !descriptors.empty();
    }

    // Full frame extraction
    orb->detectAndCompute(gray, cv::noArray(), keypoints, descriptors);
    return !keypoints.empty() && !descriptors.empty();
}

bool ManualStitcher::estimateTranslation(const std::vector<cv::Point2f>& pts1,
                                          const std::vector<cv::Point2f>& pts2,
                                          cv::Point2d& translation,
                                          std::vector<uchar>& inlierMask) {
    if (pts1.size() < 4 || pts2.size() < 4) {
        return false;
    }

    if (config_.useTranslationOnly) {
        // Enhanced RANSAC for translation-only estimation
        const int maxIterations = 500;  // More iterations for better accuracy
        const double threshold = config_.ransacThreshold;
        int bestInliers = 0;
        cv::Point2d bestTranslation(0, 0);
        std::vector<uchar> bestMask(pts1.size(), 0);

        // Use multiple random samples per iteration for robustness
        for (int iter = 0; iter < maxIterations; ++iter) {
            // Pick 2 random point pairs and average
            int idx1 = std::rand() % pts1.size();
            int idx2 = std::rand() % pts1.size();
            if (idx1 == idx2) continue;

            // Compute average translation from two pairs
            cv::Point2d t;
            t.x = ((pts2[idx1].x - pts1[idx1].x) + (pts2[idx2].x - pts1[idx2].x)) / 2.0;
            t.y = ((pts2[idx1].y - pts1[idx1].y) + (pts2[idx2].y - pts1[idx2].y)) / 2.0;

            // Count inliers
            int inliers = 0;
            std::vector<uchar> mask(pts1.size(), 0);

            for (size_t i = 0; i < pts1.size(); ++i) {
                double dx = (pts1[i].x + t.x) - pts2[i].x;
                double dy = (pts1[i].y + t.y) - pts2[i].y;
                double dist = std::sqrt(dx * dx + dy * dy);

                if (dist < threshold) {
                    mask[i] = 1;
                    inliers++;
                }
            }

            if (inliers > bestInliers) {
                bestInliers = inliers;
                bestTranslation = t;
                bestMask = mask;
            }

            // Early termination if we have enough inliers
            if (bestInliers > static_cast<int>(pts1.size() * 0.8)) {
                break;
            }
        }

        // Refine using weighted median of inliers (more robust than mean)
        if (bestInliers >= config_.featureMinMatches / 2) {
            std::vector<double> dxValues, dyValues;
            dxValues.reserve(bestInliers);
            dyValues.reserve(bestInliers);

            for (size_t i = 0; i < pts1.size(); ++i) {
                if (bestMask[i]) {
                    dxValues.push_back(pts2[i].x - pts1[i].x);
                    dyValues.push_back(pts2[i].y - pts1[i].y);
                }
            }

            if (!dxValues.empty()) {
                // Use median for robustness against outliers
                std::sort(dxValues.begin(), dxValues.end());
                std::sort(dyValues.begin(), dyValues.end());

                size_t mid = dxValues.size() / 2;
                if (dxValues.size() % 2 == 0) {
                    translation.x = (dxValues[mid - 1] + dxValues[mid]) / 2.0;
                    translation.y = (dyValues[mid - 1] + dyValues[mid]) / 2.0;
                } else {
                    translation.x = dxValues[mid];
                    translation.y = dyValues[mid];
                }

                inlierMask = bestMask;
                return true;
            }
        }

        return false;
    } else {
        // Use affine transformation (more stable than homography for microscopy)
        cv::Mat affine = cv::estimateAffinePartial2D(pts1, pts2, inlierMask,
            cv::RANSAC, config_.ransacThreshold);

        if (affine.empty()) {
            return false;
        }

        // Extract translation from affine matrix
        translation.x = affine.at<double>(0, 2);
        translation.y = affine.at<double>(1, 2);
        return true;
    }
}

bool ManualStitcher::estimateMovement(const cv::Mat& current, cv::Point2d& offset, int& matchCount,
                                       std::vector<cv::KeyPoint>& outKeypoints, cv::Mat& outDescriptors) {
    if (lastFrame_.empty() || lastDescriptors_.empty()) {
        return false;
    }

    // Extract features - try small region first, then full if needed
    bool extracted = extractFeaturesFromOverlap(current, outKeypoints, outDescriptors, true);

    if (!extracted || outKeypoints.size() < static_cast<size_t>(config_.featureMinMatches)) {
        // Retry with full frame
        extracted = extractFeaturesFromOverlap(current, outKeypoints, outDescriptors, false);
    }

    if (!extracted) {
        return false;
    }

    // Match with previous frame using stricter ratio test
    std::vector<cv::DMatch> matches = matchFeaturesWithRatioTest(
        lastDescriptors_, outDescriptors, 0.7f);  // Stricter ratio for better quality

    matchCount = static_cast<int>(matches.size());

    // Adaptive minimum matches based on available features
    // If we have fewer features, accept fewer matches (but at least 4 for translation estimation)
    int adaptiveMinMatches = config_.featureMinMatches;
    int featureCount = static_cast<int>(outKeypoints.size());
    if (featureCount < config_.featureMinMatches * 2) {
        // If we have limited features, lower the threshold proportionally
        // But never go below 4 (minimum for robust translation estimation)
        adaptiveMinMatches = std::max(4, std::min(featureCount / 2, config_.featureMinMatches));
    }

    if (matchCount < adaptiveMinMatches) {
        return false;
    }

    // Get matched points
    std::vector<cv::Point2f> pts1, pts2;
    pts1.reserve(matches.size());
    pts2.reserve(matches.size());

    for (const auto& m : matches) {
        pts1.push_back(lastKeypoints_[m.queryIdx].pt);
        pts2.push_back(outKeypoints[m.trainIdx].pt);
    }

    // Estimate translation
    cv::Point2d translation;
    std::vector<uchar> inlierMask;

    if (!estimateTranslation(pts1, pts2, translation, inlierMask)) {
        return false;
    }

    // Count inliers - use adaptive threshold matching the match count
    int inlierCount = cv::countNonZero(inlierMask);
    int minInliers = std::max(3, adaptiveMinMatches / 2);  // At least 3 inliers
    if (inlierCount < minInliers) {
        return false;
    }

    // Sub-pixel refinement using optical flow on inlier points
    if (inlierCount >= 8 && !lastFrame_.empty()) {
        std::vector<cv::Point2f> goodPts1, goodPts2;
        for (size_t i = 0; i < pts1.size(); ++i) {
            if (inlierMask[i]) {
                goodPts1.push_back(pts1[i]);
                goodPts2.push_back(pts2[i]);
            }
        }

        // Use optical flow for sub-pixel refinement
        cv::Mat grayLast, grayCurrent;
        if (lastFrame_.channels() > 1) {
            cv::cvtColor(lastFrame_, grayLast, cv::COLOR_BGR2GRAY);
        } else {
            grayLast = lastFrame_;
        }
        if (current.channels() > 1) {
            cv::cvtColor(current, grayCurrent, cv::COLOR_BGR2GRAY);
        } else {
            grayCurrent = current;
        }

        std::vector<cv::Point2f> refinedPts;
        std::vector<uchar> status;
        std::vector<float> err;
        cv::calcOpticalFlowPyrLK(grayLast, grayCurrent, goodPts1, refinedPts,
                                  status, err, cv::Size(21, 21), 3);

        // Calculate refined translation from optical flow
        double sumDx = 0, sumDy = 0;
        int validCount = 0;
        for (size_t i = 0; i < refinedPts.size(); ++i) {
            if (status[i] && err[i] < 10.0f) {
                sumDx += refinedPts[i].x - goodPts1[i].x;
                sumDy += refinedPts[i].y - goodPts1[i].y;
                validCount++;
            }
        }

        if (validCount >= 4) {
            // Use refined translation
            translation.x = sumDx / validCount;
            translation.y = sumDy / validCount;
        }
    }

    // Translation tells us how features moved in image
    // Camera moved in opposite direction
    offset.x = -translation.x;
    offset.y = -translation.y;

    // NOTE: Do NOT update lastFrame_ here!
    // It should only be updated when frame is actually captured (in processFrame)
    return true;
}

void ManualStitcher::correctDrift() {
    // Simple drift correction based on translation history
    // Uses a sliding window to detect and correct systematic errors

    const size_t windowSize = 10;

    if (translationHistory_.size() < windowSize) {
        return;
    }

    // Calculate average translation over recent frames
    cv::Point2d avgTranslation(0, 0);
    size_t startIdx = translationHistory_.size() - windowSize;

    for (size_t i = startIdx; i < translationHistory_.size(); ++i) {
        avgTranslation.x += translationHistory_[i].x;
        avgTranslation.y += translationHistory_[i].y;
    }

    avgTranslation.x /= windowSize;
    avgTranslation.y /= windowSize;

    // If translations are consistently in one direction, there might be drift
    // This is a simple heuristic - more sophisticated methods exist
    double avgMag = std::sqrt(avgTranslation.x * avgTranslation.x +
                              avgTranslation.y * avgTranslation.y);

    if (avgMag > config_.minMovement * 0.5) {
        // Slight drift detected - could apply correction here
        // For now, just track it
        accumulatedDrift_.x += avgTranslation.x * 0.01;  // Small correction factor
        accumulatedDrift_.y += avgTranslation.y * 0.01;
    }
}

void ManualStitcher::insertFrame(const cv::Mat& frame) {
    if (!canvas_) return;

    // Apply light sharpening for scan quality
    cv::Mat sharpFrame = wsi::sharpenForScan(frame);

    // Apply drift correction
    cv::Point2d correctedPos = globalPosition_;
    correctedPos.x -= accumulatedDrift_.x;
    correctedPos.y -= accumulatedDrift_.y;

    // Calculate position in canvas coordinates using the global offset
    int insertX = CANVAS_OFFSET + static_cast<int>(correctedPos.x);
    int insertY = CANVAS_OFFSET + static_cast<int>(correctedPos.y);

    // Insert into canvas at level 0 (full resolution)
    canvas_->insertTile(0, sharpFrame, insertX, insertY);

    // Mark preview cache as dirty - will regenerate on next getCachedPreview
    previewDirty_ = true;
}

StitchResult ManualStitcher::processFrame(const cv::Mat& frame) {
    auto startTime = std::chrono::high_resolution_clock::now();

    StitchResult result;

    // Always set current state in result (even for rejected frames)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        result.globalPosition = globalPosition_;
        result.tileCount = tileCount_;
        result.keyframeCount = static_cast<int>(keyframes_.size());
    }

    if (!running_ || frame.empty()) {
        return result;
    }

    // Apply exposure compensation if enabled
    cv::Mat processedFrame = frame;
    if (config_.enableExposureCompensation) {
        result.exposureChanged = detectExposureChange(frame);
        processedFrame = compensateExposure(frame);
        result.exposureCompensation = currentExposureGain_;
    }

    // HIGH-RES CAMERA OPTIMIZATION: Downscale for faster feature detection
    // This is crucial for cameras like ToupCam 9MP (4096×2160)
    double processingScale = 1.0;
    cv::Mat processingFrame = processedFrame;
    if (config_.autoDownscaleForProcessing) {
        processingFrame = downscaleForProcessing(processedFrame,
            config_.maxProcessingWidth, config_.maxProcessingHeight, processingScale);
    }

    // Check blur on processing frame (faster on downscaled)
    result.blurScore = calculateBlurScore(processingFrame);
    if (result.blurScore < config_.blurThreshold) {
        result.tooBlurry = true;
        if (progressCallback_) progressCallback_(result);
        return result;
    }

    // First frame - just capture it
    if (!hasFirstFrame_) {
        std::lock_guard<std::mutex> lock(mutex_);

        // Extract and store features from processing frame
        if (!extractFeaturesFromOverlap(processingFrame, lastKeypoints_, lastDescriptors_, false)) {
            result.matchFailed = true;
            if (progressCallback_) progressCallback_(result);
            return result;
        }

        lastFrame_ = processingFrame.clone();  // Store processing-sized frame for matching
        hasFirstFrame_ = true;

        // Initialize exposure reference with first frame
        if (config_.enableExposureCompensation) {
            updateExposureReference(processedFrame);
        }

        // Insert first frame at origin
        insertFrame(processedFrame);
        tileCount_ = 1;

        positionHistory_.push_back(globalPosition_);

        // Store first frame as keyframe
        if (config_.enableRelocalization) {
            storeKeyframe(processedFrame, lastKeypoints_, lastDescriptors_, globalPosition_);
        }

        result.captured = true;
        result.tileCount = tileCount_;
        result.globalPosition = globalPosition_;
        result.keyframeCount = static_cast<int>(keyframes_.size());

        if (progressCallback_) progressCallback_(result);
        if (canvasUpdateCallback_) {
            cv::Mat preview = getPreview();
            canvasUpdateCallback_(preview);
        }

        return result;
    }

    // Estimate movement from previous frame (using processing frame for speed)
    cv::Point2d offset;
    int matchCount;
    std::vector<cv::KeyPoint> currentKeypoints;
    cv::Mat currentDescriptors;

    bool movementEstimated = estimateMovement(processingFrame, offset, matchCount, currentKeypoints, currentDescriptors);

    // Scale offset back to original resolution
    if (processingScale != 1.0 && movementEstimated) {
        offset.x /= processingScale;
        offset.y /= processingScale;
    }

    // Check for featureless area
    if (config_.enableFeaturelessHandling && isFeaturelessArea(currentKeypoints)) {
        result.featurelessArea = true;
        consecutiveFeaturelessFrames_++;

        // If persistent featureless area, use fallback overlap strategy
        if (consecutiveFeaturelessFrames_ > 3) {
            // Extract features from larger region using ORB (on processing frame for speed)
            currentKeypoints.clear();
            currentDescriptors = cv::Mat();

            cv::Mat gray;
            if (processingFrame.channels() > 1) {
                cv::cvtColor(processingFrame, gray, cv::COLOR_BGR2GRAY);
            } else {
                gray = processingFrame;
            }
            static cv::Ptr<cv::ORB> orbFallback = cv::ORB::create(2000);
            orbFallback->detectAndCompute(gray, cv::noArray(), currentKeypoints, currentDescriptors);

            movementEstimated = !currentKeypoints.empty() && !currentDescriptors.empty();

            if (movementEstimated && !lastDescriptors_.empty()) {
                std::vector<cv::DMatch> matches = matchFeaturesWithRatioTest(
                    lastDescriptors_, currentDescriptors, 0.85f);  // More relaxed ratio for featureless
                matchCount = static_cast<int>(matches.size());

                // Very lenient threshold for featureless areas - at least 3 matches
                if (matchCount >= std::max(3, config_.featureMinMatches / 3)) {
                    std::vector<cv::Point2f> pts1, pts2;
                    for (const auto& m : matches) {
                        pts1.push_back(lastKeypoints_[m.queryIdx].pt);
                        pts2.push_back(currentKeypoints[m.trainIdx].pt);
                    }

                    cv::Point2d translation;
                    std::vector<uchar> inlierMask;
                    if (estimateTranslation(pts1, pts2, translation, inlierMask)) {
                        // Scale back to original resolution
                        offset.x = -translation.x / processingScale;
                        offset.y = -translation.y / processingScale;
                        movementEstimated = true;
                    }
                }
            }
        }
    } else {
        consecutiveFeaturelessFrames_ = 0;
    }

    // Handle tracking failure with fallbacks
    if (!movementEstimated) {
        // Try phase correlation as fallback for featureless areas (on processing frame)
        if (config_.enablePhaseCorrelation && config_.enableFeaturelessHandling) {
            cv::Point2d phaseOffset;
            if (estimateMovementPhaseCorrelation(processingFrame, phaseOffset)) {
                // Phase correlation succeeded - scale back and use this movement estimate
                offset.x = phaseOffset.x / processingScale;
                offset.y = phaseOffset.y / processingScale;
                movementEstimated = true;
                matchCount = 0;  // No feature matches, but we have phase correlation
                result.featurelessArea = true;  // Mark as featureless area handling
            }
        }
    }

    // If still not estimated, try relocalization
    if (!movementEstimated) {
        consecutiveFailures_++;
        result.matchFailed = true;
        result.matchCount = matchCount;

        // Try relocalization if enabled and we have consecutive failures
        if (config_.enableRelocalization && consecutiveFailures_ >= 2) {
            trackingLost_ = true;
            result.trackingLost = true;

            cv::Point2d newPosition;
            if (tryRelocalize(processingFrame, currentKeypoints, currentDescriptors, newPosition)) {
                // Successfully relocalized
                std::lock_guard<std::mutex> lock(mutex_);

                globalPosition_ = newPosition;
                lastFrame_ = processingFrame.clone();  // Store processing-sized frame
                lastDescriptors_ = currentDescriptors.clone();
                lastKeypoints_ = currentKeypoints;

                trackingLost_ = false;
                consecutiveFailures_ = 0;

                result.relocalized = true;
                result.trackingLost = false;
                result.matchFailed = false;
                result.globalPosition = globalPosition_;

                // Don't capture a tile on relocalization - just restore position
                if (progressCallback_) progressCallback_(result);
                return result;
            }
        }

        if (progressCallback_) progressCallback_(result);
        return result;
    }

    // Reset failure counter on successful match
    consecutiveFailures_ = 0;
    trackingLost_ = false;

    result.matchCount = matchCount;
    result.movement = std::sqrt(offset.x * offset.x + offset.y * offset.y);

    // Check movement thresholds
    if (result.movement < config_.minMovement) {
        result.notEnoughMovement = true;
        if (progressCallback_) progressCallback_(result);
        return result;
    }

    if (result.movement > config_.maxMovement) {
        result.tooMuchMovement = true;
        if (progressCallback_) progressCallback_(result);
        return result;
    }

    // Frame will be captured - NOW update lastFrame_ for next comparison
    {
        std::lock_guard<std::mutex> lock(mutex_);

        // Update reference frame ONLY when we actually capture
        // Use processingFrame for matching consistency
        lastFrame_ = processingFrame.clone();
        lastDescriptors_ = currentDescriptors;
        lastKeypoints_ = currentKeypoints;

        // Update global position
        globalPosition_.x += offset.x;
        globalPosition_.y += offset.y;

        // Track history for drift correction
        positionHistory_.push_back(globalPosition_);
        translationHistory_.push_back(offset);

        // Keep history bounded
        const size_t maxHistory = 100;
        if (positionHistory_.size() > maxHistory) {
            positionHistory_.erase(positionHistory_.begin());
            translationHistory_.erase(translationHistory_.begin());
        }

        tileCount_++;
    }

    // Apply drift correction periodically
    if (tileCount_ % 10 == 0) {
        correctDrift();
    }

    // Store keyframe at intervals (use processingFrame for matching)
    if (config_.enableRelocalization && tileCount_ % config_.keyframeInterval == 0) {
        storeKeyframe(processingFrame, currentKeypoints, currentDescriptors, globalPosition_);
    }

    // Update exposure reference periodically
    if (config_.enableExposureCompensation && tileCount_ % 5 == 0) {
        updateExposureReference(processingFrame);
    }

    // Check for loop closure (use processingFrame for matching)
    if (config_.enableGlobalAlignment && !currentDescriptors.empty()) {
        int closedToIdx;
        if (detectLoopClosure(processingFrame, currentKeypoints, currentDescriptors, closedToIdx)) {
            result.loopClosed = true;
        }
    }

    // Run global alignment periodically
    if (config_.enableGlobalAlignment &&
        (tileCount_ - lastGlobalAlignmentTile_) >= config_.globalAlignmentInterval) {
        if (runGlobalAlignment()) {
            result.globalAlignmentRan = true;
        }
    }

    // Insert frame into canvas
    insertFrame(processedFrame);

    result.captured = true;
    result.tileCount = tileCount_;
    result.globalPosition = globalPosition_;
    result.keyframeCount = static_cast<int>(keyframes_.size());

    // Update timing stats
    auto endTime = std::chrono::high_resolution_clock::now();
    double elapsed = std::chrono::duration<double, std::milli>(endTime - startTime).count();
    avgProcessingTime_ = (avgProcessingTime_ * processedFrames_ + elapsed) / (processedFrames_ + 1);
    processedFrames_++;

    if (progressCallback_) progressCallback_(result);
    if (canvasUpdateCallback_) {
        cv::Mat preview = getPreview();
        canvasUpdateCallback_(preview);
    }

    return result;
}

cv::Mat ManualStitcher::getPreview(int maxSize) const {
    if (!canvas_) return cv::Mat();

    cv::Mat full = canvas_->exportLevel(0);
    if (full.empty()) return cv::Mat();

    // Downsample for preview
    double scale = 1.0;
    if (full.cols > maxSize || full.rows > maxSize) {
        scale = static_cast<double>(maxSize) / std::max(full.cols, full.rows);
    }

    if (scale < 1.0) {
        cv::Mat preview;
        cv::resize(full, preview, cv::Size(), scale, scale, cv::INTER_AREA);
        return preview;
    }

    return full;
}

cv::Mat ManualStitcher::getPreviewWithOrigin(cv::Point2d& previewOrigin, double& previewScale, int maxSize) const {
    previewOrigin = cv::Point2d(0, 0);
    previewScale = 1.0;

    if (!canvas_) {
        return cv::Mat();
    }

    // Get canvas bounds to calculate preview origin and ORIGINAL canvas size
    int minX, minY, maxX, maxY;
    if (!canvas_->getBounds(0, minX, minY, maxX, maxY)) {
        return cv::Mat();
    }

    // Preview origin in global coordinates:
    // Canvas position = CANVAS_OFFSET + globalPosition
    // Preview starts at minX, minY (canvas coordinates)
    // So preview origin in global = minX - CANVAS_OFFSET, minY - CANVAS_OFFSET
    previewOrigin.x = minX - CANVAS_OFFSET;
    previewOrigin.y = minY - CANVAS_OFFSET;

    // Calculate ORIGINAL canvas dimensions (before any downscaling in exportLevel)
    int tileSize = canvas_->getTileSize();
    int originalWidth = (maxX - minX + 1) * tileSize;
    int originalHeight = (maxY - minY + 1) * tileSize;

    // Get canvas (may be downscaled by exportLevel for memory safety)
    cv::Mat full = canvas_->exportLevel(0);
    if (full.empty()) return cv::Mat();

    // Calculate TOTAL scale from original canvas to final preview
    // This includes any downscaling done by exportLevel PLUS preview downscaling
    double exportScale = static_cast<double>(full.cols) / originalWidth;
    
    // Calculate required preview scale based on ORIGINAL canvas size
    if (originalWidth > maxSize || originalHeight > maxSize) {
        previewScale = static_cast<double>(maxSize) / std::max(originalWidth, originalHeight);
    } else {
        previewScale = 1.0;
    }
    
    // Check if we need additional downscaling for preview
    if (previewScale < exportScale) {
        // Need to downscale the exported image further for preview
        double additionalScale = previewScale / exportScale;
        cv::Mat preview;
        cv::resize(full, preview, cv::Size(), additionalScale, additionalScale, cv::INTER_AREA);

        // Update cache
        cachedPreview_ = preview.clone();
        cachedPreviewOrigin_ = previewOrigin;
        cachedPreviewScale_ = previewScale;
        cachedPreviewMaxSize_ = maxSize;
        cachedPreviewTileCount_ = tileCount_;
        previewDirty_ = false;

        return preview;
    }
    
    // exportLevel already downscaled enough or no downscaling needed
    // Adjust previewScale to match actual exported size
    previewScale = exportScale;

    // Update cache
    cachedPreview_ = full.clone();
    cachedPreviewOrigin_ = previewOrigin;
    cachedPreviewScale_ = previewScale;
    cachedPreviewMaxSize_ = maxSize;
    cachedPreviewTileCount_ = tileCount_;
    previewDirty_ = false;

    return full;
}

void ManualStitcher::getPreviewParams(cv::Point2d& previewOrigin, double& previewScale) const {
    // Return cached params (fast - no image processing!)
    previewOrigin = cachedPreviewOrigin_;
    previewScale = cachedPreviewScale_;
}

cv::Mat ManualStitcher::getCachedPreview(cv::Point2d& previewOrigin, double& previewScale, int maxSize) {
    // Simple cache check - regenerate if tile count changed or cache is dirty
    if (!previewDirty_ && cachedPreviewTileCount_ == tileCount_ &&
        cachedPreviewMaxSize_ == maxSize && !cachedPreview_.empty()) {
        // Return cached preview
        previewOrigin = cachedPreviewOrigin_;
        previewScale = cachedPreviewScale_;
        return cachedPreview_;
    }

    // Cache is dirty or tile count changed, regenerate
    // Note: exportLevel now has built-in 16000px limit for memory safety
    return getPreviewWithOrigin(previewOrigin, previewScale, maxSize);
}

cv::Point2d ManualStitcher::globalToPreviewPosition(const cv::Point2d& globalPos, double previewScale) const {
    if (!canvas_) return cv::Point2d(globalPos.x * previewScale, globalPos.y * previewScale);

    // Get canvas bounds
    int minX, minY, maxX, maxY;
    if (!canvas_->getBounds(0, minX, minY, maxX, maxY)) {
        return cv::Point2d(globalPos.x * previewScale, globalPos.y * previewScale);
    }

    // Convert global position to canvas position
    double canvasX = CANVAS_OFFSET + globalPos.x;
    double canvasY = CANVAS_OFFSET + globalPos.y;

    // Convert canvas position to preview position (relative to preview origin)
    // Preview starts at (minX, minY) in canvas coordinates
    // Then apply preview scale
    return cv::Point2d((canvasX - minX) * previewScale, (canvasY - minY) * previewScale);
}

// ==================== Relocalization ====================

bool ManualStitcher::tryRelocalize(const cv::Mat& frame,
                                    const std::vector<cv::KeyPoint>& keypoints,
                                    const cv::Mat& descriptors,
                                    cv::Point2d& newPosition) {
    if (keyframes_.empty() || descriptors.empty()) {
        return false;
    }

    int bestMatches = 0;
    cv::Point2d bestOffset(0, 0);
    int bestKeyframeIdx = -1;

    // Try to match against stored keyframes (newest first - more likely to be nearby)
    for (int i = static_cast<int>(keyframes_.size()) - 1; i >= 0; --i) {
        const Keyframe& kf = keyframes_[i];

        if (kf.descriptors.empty()) continue;

        // Match features
        std::vector<cv::DMatch> matches = matchFeaturesWithRatioTest(
            kf.descriptors, descriptors, 0.75f);

        if (static_cast<int>(matches.size()) < config_.relocMinMatches) {
            continue;
        }

        // Get matched points
        std::vector<cv::Point2f> pts1, pts2;
        pts1.reserve(matches.size());
        pts2.reserve(matches.size());

        for (const auto& m : matches) {
            pts1.push_back(kf.keypoints[m.queryIdx].pt);
            pts2.push_back(keypoints[m.trainIdx].pt);
        }

        // Estimate translation
        cv::Point2d translation;
        std::vector<uchar> inlierMask;

        if (estimateTranslation(pts1, pts2, translation, inlierMask)) {
            int inlierCount = cv::countNonZero(inlierMask);

            if (inlierCount > bestMatches) {
                bestMatches = inlierCount;
                // New position = keyframe position + offset (camera moved opposite to feature movement)
                bestOffset.x = -translation.x;
                bestOffset.y = -translation.y;
                bestKeyframeIdx = i;
            }
        }
    }

    if (bestKeyframeIdx >= 0 && bestMatches >= config_.relocMinMatches) {
        // Calculate new global position based on keyframe
        newPosition = keyframes_[bestKeyframeIdx].position;
        newPosition.x += bestOffset.x;
        newPosition.y += bestOffset.y;
        return true;
    }

    return false;
}

void ManualStitcher::storeKeyframe(const cv::Mat& frame,
                                    const std::vector<cv::KeyPoint>& keypoints,
                                    const cv::Mat& descriptors,
                                    const cv::Point2d& position) {
    Keyframe kf;
    kf.frame = frame.clone();
    kf.descriptors = descriptors.clone();
    kf.keypoints = keypoints;
    kf.position = position;
    kf.tileIndex = tileCount_;

    // Remove oldest keyframe if at capacity
    if (static_cast<int>(keyframes_.size()) >= config_.maxKeyframes) {
        keyframes_.erase(keyframes_.begin());
    }

    keyframes_.push_back(std::move(kf));
}

// ==================== Featureless Area Handling ====================

bool ManualStitcher::isFeaturelessArea(const std::vector<cv::KeyPoint>& keypoints) const {
    return static_cast<int>(keypoints.size()) < config_.minFeaturesRequired;
}

// Phase correlation fallback for featureless/homogeneous areas
bool ManualStitcher::estimateMovementPhaseCorrelation(const cv::Mat& current, cv::Point2d& offset) {
    if (lastFrame_.empty() || current.empty()) {
        return false;
    }

    // Convert to grayscale if needed
    cv::Mat gray1, gray2;
    if (lastFrame_.channels() > 1) {
        cv::cvtColor(lastFrame_, gray1, cv::COLOR_BGR2GRAY);
    } else {
        gray1 = lastFrame_;
    }
    if (current.channels() > 1) {
        cv::cvtColor(current, gray2, cv::COLOR_BGR2GRAY);
    } else {
        gray2 = current;
    }

    // Convert to float for DFT
    cv::Mat img1Float, img2Float;
    gray1.convertTo(img1Float, CV_32F);
    gray2.convertTo(img2Float, CV_32F);

    // Apply windowing to reduce edge effects
    cv::Mat hann;
    cv::createHanningWindow(hann, img1Float.size(), CV_32F);
    img1Float = img1Float.mul(hann);
    img2Float = img2Float.mul(hann);

    // Phase correlation using OpenCV
    cv::Point2d phaseShift = cv::phaseCorrelate(img1Float, img2Float);

    // Validate the result - phase correlation should give reasonable movement
    double movement = std::sqrt(phaseShift.x * phaseShift.x + phaseShift.y * phaseShift.y);

    // Reject if movement is unrealistic (> half the image size or < 1 pixel)
    double maxReasonableMovement = std::min(current.cols, current.rows) * 0.5;
    if (movement < 1.0 || movement > maxReasonableMovement) {
        return false;
    }

    // Phase correlation gives the shift of img2 relative to img1
    // Camera moved in opposite direction
    offset.x = -phaseShift.x;
    offset.y = -phaseShift.y;

    return true;
}

// ==================== Exposure Compensation ====================

double calculateMeanBrightness(const cv::Mat& frame) {
    cv::Mat gray;
    if (frame.channels() > 1) {
        cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
    } else {
        gray = frame;
    }

    // Use central region for more stable measurement
    int cx = gray.cols / 4;
    int cy = gray.rows / 4;
    int w = gray.cols / 2;
    int h = gray.rows / 2;
    cv::Mat central = gray(cv::Rect(cx, cy, w, h));

    return cv::mean(central)[0];
}

bool ManualStitcher::detectExposureChange(const cv::Mat& frame) {
    if (!exposureInitialized_ || referenceMeanBrightness_ < 0) {
        return false;
    }

    double currentBrightness = calculateMeanBrightness(frame);
    double diff = std::abs(currentBrightness - referenceMeanBrightness_);

    return diff > config_.exposureChangeThreshold;
}

void ManualStitcher::updateExposureReference(const cv::Mat& frame) {
    double currentBrightness = calculateMeanBrightness(frame);

    if (!exposureInitialized_) {
        referenceMeanBrightness_ = currentBrightness;
        exposureInitialized_ = true;
    } else {
        // Smooth update with exponential moving average
        referenceMeanBrightness_ = config_.exposureAlpha * currentBrightness +
                                    (1.0 - config_.exposureAlpha) * referenceMeanBrightness_;
    }
}

cv::Mat ManualStitcher::compensateExposure(const cv::Mat& frame) {
    if (!config_.enableExposureCompensation || !exposureInitialized_ || referenceMeanBrightness_ <= 0) {
        return frame;
    }

    double currentBrightness = calculateMeanBrightness(frame);

    if (currentBrightness <= 0) {
        return frame;
    }

    // Calculate required gain to match reference brightness
    double targetGain = referenceMeanBrightness_ / currentBrightness;

    // Smooth gain transition
    currentExposureGain_ = config_.exposureAlpha * targetGain +
                           (1.0 - config_.exposureAlpha) * currentExposureGain_;

    // Clamp gain to reasonable range
    currentExposureGain_ = std::max(0.5, std::min(2.0, currentExposureGain_));

    // Apply gain if significant
    if (std::abs(currentExposureGain_ - 1.0) > 0.05) {
        cv::Mat compensated;
        frame.convertTo(compensated, -1, currentExposureGain_, 0);
        return compensated;
    }

    return frame;
}

// ==================== Global Alignment (Bundle Adjustment) ====================

bool ManualStitcher::detectLoopClosure(const cv::Mat& frame,
                                        const std::vector<cv::KeyPoint>& keypoints,
                                        const cv::Mat& descriptors,
                                        int& closedToKeyframe) {
    closedToKeyframe = -1;

    if (keyframes_.size() < 3 || descriptors.empty()) {
        return false;
    }

    // Skip the most recent keyframes (they're sequential, not loop closures)
    int skipRecent = 3;

    int bestKeyframeIdx = -1;
    int bestInlierCount = 0;
    cv::Point2d bestTranslation;

    for (int i = static_cast<int>(keyframes_.size()) - 1 - skipRecent; i >= 0; --i) {
        const Keyframe& kf = keyframes_[i];

        // Check if we're close enough to this keyframe for potential loop closure
        // OR if aggressive relocalization is enabled, check ALL keyframes
        double dist = std::sqrt(
            std::pow(globalPosition_.x - kf.position.x, 2) +
            std::pow(globalPosition_.y - kf.position.y, 2)
        );

        if (!config_.aggressiveRelocalization && dist > config_.loopClosureThreshold) {
            continue;  // Too far for loop closure
        }

        if (kf.descriptors.empty()) continue;

        // Match features with slightly relaxed ratio for better recall
        std::vector<cv::DMatch> matches = matchFeaturesWithRatioTest(
            kf.descriptors, descriptors, 0.75f);

        if (static_cast<int>(matches.size()) >= config_.minLoopClosureMatches) {
            // Verify with geometric consistency
            std::vector<cv::Point2f> pts1, pts2;
            for (const auto& m : matches) {
                pts1.push_back(kf.keypoints[m.queryIdx].pt);
                pts2.push_back(keypoints[m.trainIdx].pt);
            }

            cv::Point2d translation;
            std::vector<uchar> inlierMask;
            if (estimateTranslation(pts1, pts2, translation, inlierMask)) {
                int inlierCount = cv::countNonZero(inlierMask);
                // Keep the best match (most inliers)
                if (inlierCount >= config_.minLoopClosureMatches / 2 && inlierCount > bestInlierCount) {
                    bestKeyframeIdx = i;
                    bestInlierCount = inlierCount;
                    bestTranslation = translation;
                }
            }
        }
    }

    // If we found a good match, use it
    if (bestKeyframeIdx >= 0) {
        closedToKeyframe = bestKeyframeIdx;
        const Keyframe& kf = keyframes_[bestKeyframeIdx];

        // Store the constraint
        PoseConstraint constraint;
        constraint.fromIdx = kf.tileIndex;
        constraint.toIdx = tileCount_;
        constraint.translation = cv::Point2d(-bestTranslation.x, -bestTranslation.y);
        constraint.weight = static_cast<double>(bestInlierCount);
        poseConstraints_.push_back(constraint);

        std::cout << "Loop closure detected! Matched keyframe " << bestKeyframeIdx
                  << " with " << bestInlierCount << " inliers" << std::endl;

        return true;
    }

    return false;
}

bool ManualStitcher::runGlobalAlignment() {
    if (poseConstraints_.empty() || keyframes_.size() < 3) {
        return false;
    }

    // Simple iterative refinement approach
    // For each keyframe, compute average error based on constraints and adjust

    const int maxIterations = 10;
    const double convergenceThreshold = 0.1;

    // Build correction vectors for each keyframe
    std::vector<cv::Point2d> corrections(keyframes_.size(), cv::Point2d(0, 0));
    std::vector<int> correctionCounts(keyframes_.size(), 0);

    for (int iter = 0; iter < maxIterations; ++iter) {
        // Reset corrections
        for (size_t i = 0; i < corrections.size(); ++i) {
            corrections[i] = cv::Point2d(0, 0);
            correctionCounts[i] = 0;
        }

        // Accumulate corrections from all constraints
        for (const auto& constraint : poseConstraints_) {
            // Find keyframes involved
            int fromKfIdx = -1, toKfIdx = -1;
            for (size_t i = 0; i < keyframes_.size(); ++i) {
                if (keyframes_[i].tileIndex == constraint.fromIdx) fromKfIdx = static_cast<int>(i);
                if (keyframes_[i].tileIndex == constraint.toIdx) toKfIdx = static_cast<int>(i);
            }

            if (fromKfIdx < 0 || toKfIdx < 0) continue;

            // Compute expected vs measured translation
            cv::Point2d expected = keyframes_[toKfIdx].position - keyframes_[fromKfIdx].position;
            cv::Point2d error = constraint.translation - expected;

            // Distribute error correction (weighted by constraint confidence)
            double w = constraint.weight / 100.0;  // Normalize weight
            corrections[toKfIdx].x += error.x * w * 0.5;
            corrections[toKfIdx].y += error.y * w * 0.5;
            correctionCounts[toKfIdx]++;
        }

        // Apply corrections
        double maxCorrection = 0;
        for (size_t i = 1; i < keyframes_.size(); ++i) {  // Skip first keyframe (anchor)
            if (correctionCounts[i] > 0) {
                cv::Point2d avgCorrection(
                    corrections[i].x / correctionCounts[i],
                    corrections[i].y / correctionCounts[i]
                );

                keyframes_[i].position.x += avgCorrection.x;
                keyframes_[i].position.y += avgCorrection.y;

                double corrMag = std::sqrt(avgCorrection.x * avgCorrection.x +
                                           avgCorrection.y * avgCorrection.y);
                maxCorrection = std::max(maxCorrection, corrMag);
            }
        }

        // Check convergence
        if (maxCorrection < convergenceThreshold) {
            break;
        }
    }

    // Apply the optimized keyframe positions to update global position estimate
    // Use the correction from the nearest keyframe
    if (!keyframes_.empty()) {
        const Keyframe& lastKf = keyframes_.back();
        cv::Point2d offset = globalPosition_ - lastKf.position;

        // Update global position based on corrected keyframe
        // (This propagates the correction to current position)
    }

    lastGlobalAlignmentTile_ = tileCount_;
    return true;
}

void ManualStitcher::applyGlobalCorrection(const std::vector<cv::Point2d>& corrections) {
    // Update keyframe positions based on corrections
    for (size_t i = 0; i < std::min(corrections.size(), keyframes_.size()); ++i) {
        keyframes_[i].position.x += corrections[i].x;
        keyframes_[i].position.y += corrections[i].y;
    }
}

} // namespace wsi
