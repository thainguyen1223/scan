#pragma once

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

namespace wsi {

struct RegistrationResult {
    cv::Point2d translation{0, 0};  // Sub-pixel translation (dx, dy)
    double confidence = 0.0;         // 0..1, peak sharpness
    bool valid = false;
};

class PhaseCorrelator {
public:
    PhaseCorrelator();

    // Configure processing size (smaller = faster, less precise)
    void setProcessingSize(int width, int height);

    // Confidence threshold for valid results
    void setConfidenceThreshold(double threshold);

    // Estimate translation between two frames
    RegistrationResult estimate(const cv::Mat& reference, const cv::Mat& current);

    // Pre-compute reference DFT (call once when reference changes)
    void setReference(const cv::Mat& reference);

    // Estimate against pre-computed reference (faster, only 1 DFT)
    RegistrationResult estimateFromReference(const cv::Mat& current);

    // Check if a reference has been set
    bool hasReference() const { return !referenceDFT_.empty(); }

    // Get the processing scale factor (for scaling results back to original coords)
    double getProcessingScale() const { return referenceScale_; }

private:
    // Prepare frame: convert to gray, resize, apply Hanning window
    cv::Mat prepareFrame(const cv::Mat& frame, double& scale);

    // Compute cross-power spectrum and find peak
    RegistrationResult findTranslation(const cv::Mat& dft1, const cv::Mat& dft2);

    // Sub-pixel refinement using parabolic interpolation
    cv::Point2d refineSubPixel(const cv::Mat& correlation, const cv::Point& peakLoc);

    // Calculate confidence (peak-to-sidelobe ratio)
    double calculateConfidence(const cv::Mat& correlation, const cv::Point& peakLoc);

    cv::Mat hanningWindow_;
    cv::Mat referenceDFT_;
    cv::Mat confidenceMask_;    // Cached mask for confidence calculation (reused each frame)
    cv::Point cachedPeakLoc_{-1, -1};  // Track last peak location to invalidate mask
    cv::Ptr<cv::CLAHE> clahe_;          // Cached CLAHE for local contrast enhancement
    cv::Size processingSize_{1024, 1024};
    double confidenceThreshold_ = 0.20;
    double referenceScale_ = 1.0;
};

} // namespace wsi
