#include "preprocess.h"
#include <fstream>
#include <cmath>

namespace wsi {

// ==================== Flat-field Correction ====================

cv::Mat applyFlatField(const cv::Mat& input, const cv::Mat& gainMap) {
    if (gainMap.empty()) {
        return input.clone();
    }

    // Resize gain map if needed
    cv::Mat resizedGain = gainMap;
    if (gainMap.size() != input.size()) {
        cv::resize(gainMap, resizedGain, input.size(), 0, 0, cv::INTER_LINEAR);
    }

    // Convert input to float for multiplication
    cv::Mat inputFloat;
    input.convertTo(inputFloat, CV_32F);

    cv::Mat corrected;
    cv::multiply(inputFloat, resizedGain, corrected);

    // Clip and convert back to original type
    cv::Mat result;
    corrected.convertTo(result, input.type());
    return result;
}

cv::Mat computeGainMap(const cv::Mat& flatFieldImage) {
    if (flatFieldImage.empty()) {
        return cv::Mat();
    }

    // Convert to grayscale if needed
    cv::Mat gray;
    if (flatFieldImage.channels() > 1) {
        cv::cvtColor(flatFieldImage, gray, cv::COLOR_BGR2GRAY);
    } else {
        gray = flatFieldImage;
    }

    // Convert to float
    cv::Mat floatImage;
    gray.convertTo(floatImage, CV_32F);

    // Apply Gaussian blur to reduce noise
    cv::Mat blurred;
    cv::GaussianBlur(floatImage, blurred, cv::Size(31, 31), 0);

    // Calculate mean intensity
    double meanIntensity = cv::mean(blurred)[0];

    if (meanIntensity < 1.0) {
        meanIntensity = 1.0;  // Prevent division by zero
    }

    // Compute gain map: gain = meanIntensity / pixelValue
    cv::Mat gainMap;
    cv::divide(meanIntensity, blurred, gainMap);

    // Clamp extreme values
    cv::threshold(gainMap, gainMap, 2.0, 2.0, cv::THRESH_TRUNC);
    cv::threshold(gainMap, gainMap, 0.5, 0.5, cv::THRESH_TOZERO);

    return gainMap;
}

cv::Mat computeGainMapFromFrames(const std::vector<cv::Mat>& flatFieldFrames) {
    if (flatFieldFrames.empty()) {
        return cv::Mat();
    }

    if (flatFieldFrames.size() == 1) {
        return computeGainMap(flatFieldFrames[0]);
    }

    // Average all frames
    cv::Mat sum;
    flatFieldFrames[0].convertTo(sum, CV_32F);

    for (size_t i = 1; i < flatFieldFrames.size(); ++i) {
        cv::Mat temp;
        flatFieldFrames[i].convertTo(temp, CV_32F);
        sum += temp;
    }

    sum /= static_cast<float>(flatFieldFrames.size());

    cv::Mat averaged;
    sum.convertTo(averaged, flatFieldFrames[0].type());

    return computeGainMap(averaged);
}

bool saveGainMap(const cv::Mat& gainMap, const std::string& path) {
    if (gainMap.empty()) {
        return false;
    }

    // Save as OpenCV FileStorage for precision
    cv::FileStorage fs(path, cv::FileStorage::WRITE);
    if (!fs.isOpened()) {
        return false;
    }

    fs << "gainMap" << gainMap;
    fs << "rows" << gainMap.rows;
    fs << "cols" << gainMap.cols;
    fs.release();
    return true;
}

cv::Mat loadGainMap(const std::string& path) {
    cv::FileStorage fs(path, cv::FileStorage::READ);
    if (!fs.isOpened()) {
        return cv::Mat();
    }

    cv::Mat gainMap;
    fs["gainMap"] >> gainMap;
    fs.release();
    return gainMap;
}

// ==================== Dark-field Correction ====================

cv::Mat computeDarkField(const std::vector<cv::Mat>& darkFrames) {
    if (darkFrames.empty()) {
        return cv::Mat();
    }

    // Average all dark frames
    cv::Mat sum;
    darkFrames[0].convertTo(sum, CV_32F);

    for (size_t i = 1; i < darkFrames.size(); ++i) {
        cv::Mat temp;
        darkFrames[i].convertTo(temp, CV_32F);
        sum += temp;
    }

    sum /= static_cast<float>(darkFrames.size());

    cv::Mat darkField;
    sum.convertTo(darkField, darkFrames[0].type());
    return darkField;
}

cv::Mat applyFullCorrection(const cv::Mat& input, const cv::Mat& darkField, const cv::Mat& gainMap) {
    cv::Mat corrected = input.clone();

    // Subtract dark field
    if (!darkField.empty()) {
        cv::Mat resizedDark = darkField;
        if (darkField.size() != input.size()) {
            cv::resize(darkField, resizedDark, input.size(), 0, 0, cv::INTER_LINEAR);
        }
        cv::subtract(corrected, resizedDark, corrected);
    }

    // Apply flat-field correction
    if (!gainMap.empty()) {
        corrected = applyFlatField(corrected, gainMap);
    }

    return corrected;
}

// ==================== Vignette Correction ====================

cv::Mat estimateVignette(const cv::Mat& flatFieldImage, int polynomialOrder) {
    if (flatFieldImage.empty()) {
        return cv::Mat();
    }

    cv::Mat gray;
    if (flatFieldImage.channels() > 1) {
        cv::cvtColor(flatFieldImage, gray, cv::COLOR_BGR2GRAY);
    } else {
        gray = flatFieldImage;
    }

    cv::Mat floatImage;
    gray.convertTo(floatImage, CV_32F);

    // Apply strong blur to get vignette pattern
    cv::Mat blurred;
    int kernelSize = std::min(gray.cols, gray.rows) / 4;
    if (kernelSize % 2 == 0) kernelSize++;
    cv::GaussianBlur(floatImage, blurred, cv::Size(kernelSize, kernelSize), 0);

    // Normalize by center value (assumed brightest for vignette)
    float centerVal = blurred.at<float>(blurred.rows / 2, blurred.cols / 2);
    if (centerVal < 1.0f) centerVal = 1.0f;

    cv::Mat vignetteMap;
    cv::divide(centerVal, blurred, vignetteMap);

    // Clamp extreme values
    cv::threshold(vignetteMap, vignetteMap, 2.0, 2.0, cv::THRESH_TRUNC);

    return vignetteMap;
}

cv::Mat correctVignette(const cv::Mat& input, const cv::Mat& vignetteMap) {
    return applyFlatField(input, vignetteMap);
}

// ==================== Sharpening ====================

cv::Mat unsharpMask(const cv::Mat& input, double sigma, double amount, int threshold) {
    if (input.empty()) return input.clone();

    cv::Mat blurred;
    int ksize = static_cast<int>(std::ceil(sigma * 3)) | 1;  // odd kernel
    cv::GaussianBlur(input, blurred, cv::Size(ksize, ksize), sigma);

    cv::Mat sharpened;
    if (threshold == 0) {
        // Simple: sharpened = input + amount * (input - blurred)
        cv::addWeighted(input, 1.0 + amount, blurred, -amount, 0, sharpened);
    } else {
        // Threshold-aware: only sharpen pixels with enough difference (noise gate)
        cv::Mat diff;
        cv::absdiff(input, blurred, diff);

        // Create mask where difference exceeds threshold
        cv::Mat gray_diff;
        if (diff.channels() > 1) {
            cv::cvtColor(diff, gray_diff, cv::COLOR_BGR2GRAY);
        } else {
            gray_diff = diff;
        }
        cv::Mat mask;
        cv::threshold(gray_diff, mask, threshold, 255, cv::THRESH_BINARY);
        if (input.channels() > 1) {
            cv::cvtColor(mask, mask, cv::COLOR_GRAY2BGR);
        }

        // Apply sharpening only where mask is active
        cv::Mat enhanced;
        cv::addWeighted(input, 1.0 + amount, blurred, -amount, 0, enhanced);
        input.copyTo(sharpened);
        enhanced.copyTo(sharpened, mask);
    }

    return sharpened;
}

cv::Mat sharpenForScan(const cv::Mat& input) {
    // Tuned for pathology slides: stronger sharpening for crisp detail
    // Two-pass approach: fine detail + medium structure
    cv::Mat pass1 = unsharpMask(input, 1.0, 0.5, 2);   // fine detail (small sigma)
    cv::Mat pass2 = unsharpMask(pass1, 2.5, 0.3, 4);   // medium structure (larger sigma)
    return pass2;
}

cv::Mat sharpenForExport(const cv::Mat& input) {
    // Stronger sharpening for final SVS/TIFF export
    // Compensates for JPEG compression softening
    cv::Mat pass1 = unsharpMask(input, 1.2, 0.6, 2);   // fine detail
    cv::Mat pass2 = unsharpMask(pass1, 3.0, 0.35, 5);  // medium structure
    return pass2;
}

// ==================== Quality Metrics ====================

double computeLaplacianVariance(const cv::Mat& gray) {
    cv::Mat grayInput = gray;
    if (gray.channels() > 1) {
        cv::cvtColor(gray, grayInput, cv::COLOR_BGR2GRAY);
    }

    if (grayInput.type() != CV_8UC1) {
        grayInput.convertTo(grayInput, CV_8UC1);
    }

    cv::Mat lap;
    cv::Laplacian(grayInput, lap, CV_64F);
    cv::Scalar mean, stddev;
    cv::meanStdDev(lap, mean, stddev);
    double variance = stddev.val[0] * stddev.val[0];
    return variance;
}

double calculateUniformityScore(const cv::Mat& image) {
    if (image.empty()) {
        return 0.0;
    }

    cv::Mat gray;
    if (image.channels() > 1) {
        cv::cvtColor(image, gray, cv::COLOR_BGR2GRAY);
    } else {
        gray = image;
    }

    // Divide into grid and calculate statistics
    const int gridSize = 8;
    std::vector<double> regionMeans;

    int cellW = gray.cols / gridSize;
    int cellH = gray.rows / gridSize;

    for (int y = 0; y < gridSize; ++y) {
        for (int x = 0; x < gridSize; ++x) {
            cv::Rect roi(x * cellW, y * cellH, cellW, cellH);
            cv::Mat cell = gray(roi);
            regionMeans.push_back(cv::mean(cell)[0]);
        }
    }

    // Calculate coefficient of variation
    double sum = 0.0, sumSq = 0.0;
    for (double m : regionMeans) {
        sum += m;
        sumSq += m * m;
    }

    double mean = sum / regionMeans.size();
    double variance = (sumSq / regionMeans.size()) - (mean * mean);
    double stddev = std::sqrt(std::max(0.0, variance));

    // CV as percentage, invert to get uniformity score
    double cv = (mean > 0) ? (stddev / mean * 100.0) : 100.0;

    // Convert to 0-100 score (lower CV = better uniformity)
    double score = std::max(0.0, 100.0 - cv * 5.0);
    return std::min(100.0, score);
}

// ==================== Calibration Manager ====================

void FlatFieldCalibration::addFlatFieldFrame(const cv::Mat& frame) {
    if (frame.empty()) return;
    flatFieldFrames_.push_back(frame.clone());

    if (calibrationSize_.empty()) {
        calibrationSize_ = frame.size();
    }
}

void FlatFieldCalibration::addDarkFrame(const cv::Mat& frame) {
    if (frame.empty()) return;
    darkFrames_.push_back(frame.clone());
}

void FlatFieldCalibration::clearFrames() {
    flatFieldFrames_.clear();
    darkFrames_.clear();
}

bool FlatFieldCalibration::computeCalibration() {
    if (flatFieldFrames_.empty()) {
        return false;
    }

    // Compute dark field if we have dark frames
    if (!darkFrames_.empty()) {
        darkField_ = computeDarkField(darkFrames_);
    }

    // If we have dark field, subtract it from flat field frames first
    std::vector<cv::Mat> correctedFlatFrames;
    if (!darkField_.empty()) {
        for (const auto& frame : flatFieldFrames_) {
            cv::Mat corrected;
            cv::subtract(frame, darkField_, corrected);
            correctedFlatFrames.push_back(corrected);
        }
        gainMap_ = computeGainMapFromFrames(correctedFlatFrames);
    } else {
        gainMap_ = computeGainMapFromFrames(flatFieldFrames_);
    }

    if (gainMap_.empty()) {
        return false;
    }

    // Calculate uniformity score from first flat-field frame
    uniformityScore_ = calculateUniformityScore(flatFieldFrames_[0]);

    hasCalibration_ = true;
    return true;
}

cv::Mat FlatFieldCalibration::apply(const cv::Mat& input) const {
    if (!hasCalibration_) {
        return input.clone();
    }

    return applyFullCorrection(input, darkField_, gainMap_);
}

bool FlatFieldCalibration::save(const std::string& path) const {
    if (!hasCalibration_) {
        return false;
    }

    cv::FileStorage fs(path, cv::FileStorage::WRITE);
    if (!fs.isOpened()) {
        return false;
    }

    fs << "gainMap" << gainMap_;
    fs << "darkField" << darkField_;
    fs << "uniformityScore" << uniformityScore_;
    fs << "calibrationWidth" << calibrationSize_.width;
    fs << "calibrationHeight" << calibrationSize_.height;

    fs.release();
    return true;
}

bool FlatFieldCalibration::load(const std::string& path) {
    cv::FileStorage fs(path, cv::FileStorage::READ);
    if (!fs.isOpened()) {
        return false;
    }

    fs["gainMap"] >> gainMap_;
    fs["darkField"] >> darkField_;
    fs["uniformityScore"] >> uniformityScore_;

    int w = 0, h = 0;
    fs["calibrationWidth"] >> w;
    fs["calibrationHeight"] >> h;
    calibrationSize_ = cv::Size(w, h);

    fs.release();

    hasCalibration_ = !gainMap_.empty();
    return hasCalibration_;
}

// ==================== Circular FOV Cropping ====================

cv::Rect detectCircularFOV(const cv::Mat& frame, int brightnessThreshold, int marginPixels) {
    if (frame.empty()) return cv::Rect();

    // Convert to grayscale
    cv::Mat gray;
    if (frame.channels() > 1) {
        cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
    } else {
        gray = frame;
    }

    // Threshold to find non-black (bright) regions
    cv::Mat mask;
    cv::threshold(gray, mask, brightnessThreshold, 255, cv::THRESH_BINARY);

    // Morphological operations to clean up noise
    cv::Mat kernel = cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(7, 7));
    cv::morphologyEx(mask, mask, cv::MORPH_CLOSE, kernel);
    cv::morphologyEx(mask, mask, cv::MORPH_OPEN, kernel);

    // Find contours
    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(mask, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);

    if (contours.empty()) return cv::Rect();

    // Find the largest contour (the circular FOV)
    double maxArea = 0;
    int maxIdx = -1;
    for (int i = 0; i < static_cast<int>(contours.size()); i++) {
        double area = cv::contourArea(contours[i]);
        if (area > maxArea) {
            maxArea = area;
            maxIdx = i;
        }
    }

    if (maxIdx < 0) return cv::Rect();

    // The FOV should be a significant portion of the frame (at least 10%)
    double frameArea = frame.cols * frame.rows;
    if (maxArea < frameArea * 0.10) return cv::Rect();

    // Find the minimum enclosing circle of the FOV contour
    cv::Point2f center;
    float radius;
    cv::minEnclosingCircle(contours[maxIdx], center, radius);

    // Use the BOUNDING RECTANGLE of the circle.
    // This keeps 100% of the circular FOV content (no content lost).
    // Small black triangles at corners are OK — the feather-blended
    // tile insertion and the phase correlator's THRESH_TOZERO both
    // handle black pixels gracefully.
    int cx = static_cast<int>(center.x);
    int cy = static_cast<int>(center.y);
    int halfR = static_cast<int>(radius);

    cv::Rect roi(cx - halfR + marginPixels, cy - halfR + marginPixels,
                 2 * halfR - 2 * marginPixels, 2 * halfR - 2 * marginPixels);

    // Clamp to frame bounds
    roi.x = std::max(0, roi.x);
    roi.y = std::max(0, roi.y);
    roi.width = std::min(frame.cols - roi.x, roi.width);
    roi.height = std::min(frame.rows - roi.y, roi.height);

    // Sanity check: ROI must be reasonable size
    if (roi.width < 100 || roi.height < 100) return cv::Rect();

    return roi;
}

cv::Mat cropToFOV(const cv::Mat& frame, cv::Rect& cachedROI, int brightnessThreshold, int marginPixels) {
    if (frame.empty()) return frame;

    // Fast path: use cached ROI if available and valid for this frame size
    if (!cachedROI.empty() &&
        cachedROI.x >= 0 && cachedROI.y >= 0 &&
        cachedROI.x + cachedROI.width <= frame.cols &&
        cachedROI.y + cachedROI.height <= frame.rows) {
        return frame(cachedROI).clone();
    }

    // Detect FOV
    cachedROI = detectCircularFOV(frame, brightnessThreshold, marginPixels);

    if (cachedROI.empty()) {
        return frame;  // No cropping needed
    }

    return frame(cachedROI).clone();
}

cv::Mat generateCircularFOVMask(cv::Size frameSize, int softBorder) {
    // The cropped frame is the bounding rectangle of a circle, so the
    // circle is centered at (w/2, h/2) with radius = min(w,h)/2.
    // We create a soft-edge mask: 1.0 inside the circle, smooth fade
    // to 0.0 at the edge over `softBorder` pixels, 0.0 in corners.
    cv::Mat mask(frameSize, CV_32F, cv::Scalar(0.0f));

    float cx = frameSize.width  / 2.0f;
    float cy = frameSize.height / 2.0f;
    float radius = std::min(cx, cy);
    float innerRadius = radius - static_cast<float>(softBorder);
    if (innerRadius < radius * 0.5f) {
        innerRadius = radius * 0.5f;  // Don't let soft border eat more than half the circle
    }

    for (int y = 0; y < frameSize.height; ++y) {
        float* row = mask.ptr<float>(y);
        float dy = static_cast<float>(y) - cy;
        for (int x = 0; x < frameSize.width; ++x) {
            float dx = static_cast<float>(x) - cx;
            float dist = std::sqrt(dx * dx + dy * dy);

            if (dist <= innerRadius) {
                row[x] = 1.0f;
            } else if (dist < radius) {
                float t = (radius - dist) / static_cast<float>(softBorder);
                row[x] = t * t * (3.0f - 2.0f * t);  // smoothstep
            }
            // else 0.0f (default)
        }
    }

    return mask;
}

} // namespace wsi
