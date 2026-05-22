#pragma once

#include <opencv2/opencv.hpp>
#include <string>

namespace wsi {

// ==================== Flat-field Correction ====================

// Apply flat‑field correction using a precomputed gain map.
// `gainMap` should be same size as `input` and contain per‑pixel gain values.
cv::Mat applyFlatField(const cv::Mat& input, const cv::Mat& gainMap);

// Compute gain map from a flat-field (uniform illumination) reference image.
// The gain map normalizes each pixel to the mean intensity.
// `flatFieldImage` should be captured with uniform white/gray background.
cv::Mat computeGainMap(const cv::Mat& flatFieldImage);

// Create gain map by averaging multiple flat-field frames (for noise reduction)
cv::Mat computeGainMapFromFrames(const std::vector<cv::Mat>& flatFieldFrames);

// Save/load gain map to/from file
bool saveGainMap(const cv::Mat& gainMap, const std::string& path);
cv::Mat loadGainMap(const std::string& path);

// ==================== Dark-field Correction ====================

// Compute dark-field (black reference) from frames captured with lens cap on
cv::Mat computeDarkField(const std::vector<cv::Mat>& darkFrames);

// Apply dark-field subtraction and flat-field correction in one step
// corrected = (input - darkField) * gainMap
cv::Mat applyFullCorrection(const cv::Mat& input, const cv::Mat& darkField, const cv::Mat& gainMap);

// ==================== Vignette Correction ====================

// Estimate vignette pattern from a single flat-field image using polynomial fitting
cv::Mat estimateVignette(const cv::Mat& flatFieldImage, int polynomialOrder = 4);

// Apply vignette correction using radial polynomial model
cv::Mat correctVignette(const cv::Mat& input, const cv::Mat& vignetteMap);

// ==================== Circular FOV Cropping ====================

// Detect the circular microscope field of view and return its bounding rectangle.
// This removes the black borders around the circular eyepiece image.
// Returns empty Rect if detection fails (frame is used as-is).
// `brightnessThreshold` - pixels above this value are considered part of the FOV.
// `marginPixels` - extra pixels to keep around the detected circle.
cv::Rect detectCircularFOV(const cv::Mat& frame, int brightnessThreshold = 25, int marginPixels = 80, int marginPixelsX = 250);

// Crop frame to the circular FOV bounding rectangle.
// If cachedROI is provided and non-empty, uses it directly (fast path).
// Otherwise detects the FOV and updates cachedROI.
cv::Mat cropToFOV(const cv::Mat& frame, cv::Rect& cachedROI, int brightnessThreshold = 25, int marginPixels = 80, int marginPixelsX = 250);

// Generate a soft circular alpha mask for the cropped FOV frame.
// The mask is 1.0 inside the circle, fades to 0.0 at the circle edge
// over `softBorder` pixels using smoothstep, and is 0.0 in the corners.
// This prevents circular FOV black corners from causing seam artifacts.
cv::Mat generateCircularFOVMask(cv::Size frameSize, int softBorder = 50);

// ==================== Sharpening ====================

// Apply unsharp mask for subtle sharpening (microscopy-optimized defaults).
// `sigma`   – Gaussian blur radius (controls halo size, 1.0-3.0).
// `amount`  – Strength of sharpening (0.0 = none, 1.0 = strong).
// `threshold` – Minimum difference to sharpen (noise gate, 0-255).
cv::Mat unsharpMask(const cv::Mat& input, double sigma = 1.5, double amount = 0.5, int threshold = 2);

// Sharpen frame for scan quality (stronger unsharp mask tuned for pathology).
cv::Mat sharpenForScan(const cv::Mat& input);

// Sharpen for final SVS/TIFF export (compensates for JPEG compression softening).
cv::Mat sharpenForExport(const cv::Mat& input);

// ==================== Quality Metrics ====================

// Compute Laplacian variance to estimate blur. Returns a double; lower means blurrier.
double computeLaplacianVariance(const cv::Mat& gray);

// Calculate illumination uniformity score (0-100, higher is better)
double calculateUniformityScore(const cv::Mat& image);

// ==================== Calibration Manager ====================

class FlatFieldCalibration {
public:
    FlatFieldCalibration() = default;

    // Calibration workflow
    void addFlatFieldFrame(const cv::Mat& frame);
    void addDarkFrame(const cv::Mat& frame);
    void clearFrames();

    // Compute calibration from collected frames
    bool computeCalibration();

    // Apply calibration to a frame
    cv::Mat apply(const cv::Mat& input) const;

    // Check if calibration is valid
    bool isValid() const { return hasCalibration_; }

    // Get calibration info
    int getFlatFieldFrameCount() const { return static_cast<int>(flatFieldFrames_.size()); }
    int getDarkFrameCount() const { return static_cast<int>(darkFrames_.size()); }
    double getUniformityScore() const { return uniformityScore_; }

    // Save/load calibration
    bool save(const std::string& path) const;
    bool load(const std::string& path);

private:
    std::vector<cv::Mat> flatFieldFrames_;
    std::vector<cv::Mat> darkFrames_;
    cv::Mat gainMap_;
    cv::Mat darkField_;
    bool hasCalibration_ = false;
    double uniformityScore_ = 0.0;
    cv::Size calibrationSize_;
};

} // namespace wsi
