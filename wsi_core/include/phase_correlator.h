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

    // Coarse-to-fine: estimate at coarse resolution, then refine at higher resolution
    // using a crop around the estimated overlap region. Returns result in original pixel coords.
    RegistrationResult estimateCoarseToFine(const cv::Mat& reference, const cv::Mat& current,
                                             int refinePatchSize = 1024);

    // Check if a reference has been set
    bool hasReference() const { return !referenceDFT_.empty(); }

    // Get the processing scale factor (for scaling results back to original coords)
    double getProcessingScale() const { return referenceScale_; }

    // Store the original (unprocessed) reference for coarse-to-fine refinement
    void setReferenceWithOriginal(const cv::Mat& reference);
    bool hasOriginalReference() const { return !originalReference_.empty(); }

    // Coarse-to-fine against stored original reference
    RegistrationResult estimateCoarseToFineFromReference(const cv::Mat& current,
                                                          int refinePatchSize = 1024);

private:
    // Prepare frame: convert to gray, resize, apply Hanning window
    cv::Mat prepareFrame(const cv::Mat& frame, double& scale);

    // Compute cross-power spectrum and find peak
    RegistrationResult findTranslation(const cv::Mat& dft1, const cv::Mat& dft2);

    // Sub-pixel refinement using Gaussian peak fitting (more accurate than parabolic)
    cv::Point2d refineSubPixel(const cv::Mat& correlation, const cv::Point& peakLoc);

    // Calculate confidence (peak-to-sidelobe ratio)
    double calculateConfidence(const cv::Mat& correlation, const cv::Point& peakLoc);

    // Refine a coarse translation using high-resolution crops
    RegistrationResult refineTranslation(const cv::Mat& refGray, const cv::Mat& curGray,
                                          const cv::Point2d& coarseTranslation,
                                          int patchSize);

    cv::Mat hanningWindow_;
    cv::Mat referenceDFT_;
    cv::Mat originalReference_;     // Full-resolution grayscale reference for refinement
    cv::Mat confidenceMask_;    // Cached mask for confidence calculation (reused each frame)
    cv::Point cachedPeakLoc_{-1, -1};  // Track last peak location to invalidate mask
    cv::Ptr<cv::CLAHE> clahe_;          // Cached CLAHE for local contrast enhancement
    cv::Size processingSize_{512, 512};
    double confidenceThreshold_ = 0.20;
    double referenceScale_ = 1.0;     // kept for API compat — equals referenceScaleX_
    double referenceScaleX_ = 1.0;   // X scale: processingWidth  / originalWidth
    double referenceScaleY_ = 1.0;   // Y scale: processingHeight / originalHeight
};

} // namespace wsi
