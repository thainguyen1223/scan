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
    // Single-pass unsharp mask — fast enough for 60fps real-time scanning.
    // Stronger amount (0.6) compensates for only one pass.
    return unsharpMask(input, 1.2, 0.6, 2);
}

cv::Mat sharpenForExport(const cv::Mat& input) {
    // Professional-grade export sharpening for SVS files.
    // Three-pass approach:
    //   1) Light denoise to reduce sensor noise before sharpening
    //   2) Fine detail recovery at pixel level
    //   3) Medium structure enhancement for tissue edge clarity
    // This compensates for JPEG compression softening in the final SVS.
    cv::Mat denoised;
    cv::bilateralFilter(input, denoised, 5, 20, 20);    // Edge-preserving denoise
    cv::Mat pass1 = unsharpMask(denoised, 0.8, 0.6, 2); // Fine detail
    cv::Mat pass2 = unsharpMask(pass1, 2.0, 0.35, 3);   // Medium structure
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

    // Downsample for speed — blur detection doesn't need full resolution.
    // 384px max dimension is enough to reliably detect out-of-focus frames.
    cv::Mat small;
    int maxDim = std::max(grayInput.cols, grayInput.rows);
    if (maxDim > 384) {
        double s = 384.0 / maxDim;
        cv::resize(grayInput, small, cv::Size(), s, s, cv::INTER_AREA);
    } else {
        small = grayInput;
    }

    cv::Mat lap;
    cv::Laplacian(small, lap, CV_16S);  // CV_16S is ~2x faster than CV_64F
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

cv::Rect detectCircularFOV(const cv::Mat& frame, int brightnessThreshold, int marginPixels, int marginPixelsX) {
    if (frame.empty()) return cv::Rect();

    // Convert to grayscale
    cv::Mat gray;
    if (frame.channels() > 1) {
        cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
    } else {
        gray = frame;
    }

    // Sample the four corner patches (5% of frame each) using MEAN brightness.
    // Corners are always outside the circular FOV — they represent the dark ring.
    int pw = std::max(4, frame.cols / 20);
    int ph = std::max(4, frame.rows / 20);
    double cm = (cv::mean(gray(cv::Rect(0,              0,              pw, ph)))[0] +
                 cv::mean(gray(cv::Rect(frame.cols-pw,  0,              pw, ph)))[0] +
                 cv::mean(gray(cv::Rect(0,              frame.rows-ph,  pw, ph)))[0] +
                 cv::mean(gray(cv::Rect(frame.cols-pw,  frame.rows-ph,  pw, ph)))[0]) / 4.0;

    // If all corners are bright (≥200), the image is uniformly lit with no
    // visible circular aperture — skip detection entirely.
    if (cm >= 200.0) return cv::Rect();

    // Adaptive threshold: 30% of the way from corner darkness to full white.
    // This cleanly separates the dark border from the bright FOV area.
    int adaptiveThresh = std::max(brightnessThreshold,
                                  static_cast<int>(cm + 0.30 * (255.0 - cm)));
    adaptiveThresh = std::min(adaptiveThresh, 220);

    // Threshold: bright FOV → white, dark border → black
    cv::Mat mask;
    cv::threshold(gray, mask, adaptiveThresh, 255, cv::THRESH_BINARY);

    // Morphological cleanup: fill gaps and remove noise
    cv::Mat kernel = cv::getStructuringElement(cv::MORPH_ELLIPSE, cv::Size(7, 7));
    cv::morphologyEx(mask, mask, cv::MORPH_CLOSE, kernel);
    cv::morphologyEx(mask, mask, cv::MORPH_OPEN, kernel);

    // Find contours of bright (FOV) regions
    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(mask, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
    if (contours.empty()) return cv::Rect();

    // Find the largest contour — that is the circular FOV
    double maxArea = 0;
    int maxIdx = -1;
    for (int i = 0; i < static_cast<int>(contours.size()); i++) {
        double area = cv::contourArea(contours[i]);
        if (area > maxArea) { maxArea = area; maxIdx = i; }
    }
    if (maxIdx < 0) return cv::Rect();

    // Must be at least 10% of the frame area
    double frameArea = static_cast<double>(frame.cols) * frame.rows;
    if (maxArea < frameArea * 0.10) return cv::Rect();

    // Fit the minimum enclosing circle to the detected FOV contour.
    // Then compute the INSCRIBED RECTANGLE inside that circle (largest rect
    // whose 4 corners lie on the circle).  This guarantees zero dark corners
    // in the output — the bounding-rect approach left dark areas because the
    // 4 corners of the bounding square are OUTSIDE the circle (at distance R√2).
    cv::Point2f center;
    float radius;
    cv::minEnclosingCircle(contours[maxIdx], center, radius);

    // Sanity: reject if detected circle is implausibly small
    if (radius < 50.0f) return cv::Rect();

    // Reject if the circle fills essentially the full frame in both axes
    // (= uniformly bright image misidentified as having a circular aperture)
    if (center.x + radius >= frame.cols - 4 && center.x - radius <= 4 &&
        center.y + radius >= frame.rows - 4 && center.y - radius <= 4) {
        return cv::Rect();
    }

    // Inscribed rectangle formula: for a circle of radius R and frame aspect
    // ratio a = W/H, the largest inscribed rect preserving that ratio is:
    //   w = 2R·a / √(1+a²),   h = 2R / √(1+a²)
    // This ensures each corner is exactly on the circle boundary.
    float a = static_cast<float>(frame.cols) / static_cast<float>(frame.rows);
    float denom = std::sqrt(1.0f + a * a);
    float rw = radius * a / denom;   // half-width
    float rh = radius       / denom; // half-height

    int x = static_cast<int>(center.x - rw) + marginPixels;
    int y = static_cast<int>(center.y - rh) + marginPixels;
    int w = static_cast<int>(2.0f * rw)     - 2 * marginPixels;
    int h = static_cast<int>(2.0f * rh)     - 2 * marginPixels;
    // extra horizontal crop (left + right), controlled separately
    x += marginPixelsX;
    w -= 2 * marginPixelsX;

    cv::Rect inscribed(x, y, w, h);
    // Clamp to frame bounds
    inscribed &= cv::Rect(0, 0, frame.cols, frame.rows);

    if (inscribed.width < 100 || inscribed.height < 100) return cv::Rect();

    return inscribed;
}

cv::Mat cropToFOV(const cv::Mat& frame, cv::Rect& cachedROI, int brightnessThreshold, int marginPixels, int marginPixelsX) {
    if (frame.empty()) return frame;

    // Fast path: use cached ROI if available and valid for this frame size
    if (!cachedROI.empty() &&
        cachedROI.x >= 0 && cachedROI.y >= 0 &&
        cachedROI.x + cachedROI.width <= frame.cols &&
        cachedROI.y + cachedROI.height <= frame.rows) {
        return frame(cachedROI);
    }

    // Try contour-based detection first
    cachedROI = detectCircularFOV(frame, brightnessThreshold, marginPixels, marginPixelsX);

    if (cachedROI.empty()) {
        // Geometric fallback: inscribed rectangle based on sensor geometry
        float cx = frame.cols / 2.0f;
        float cy = frame.rows / 2.0f;
        float radius = std::min(frame.cols, frame.rows) / 2.0f;
        float a = static_cast<float>(frame.cols) / static_cast<float>(frame.rows);
        float denom = std::sqrt(1.0f + a * a);
        float rw = radius * a / denom;
        float rh = radius       / denom;

        int x = static_cast<int>(cx - rw) + marginPixels + marginPixelsX;
        int y = static_cast<int>(cy - rh) + marginPixels;
        int w = static_cast<int>(2.0f * rw) - 2 * (marginPixels + marginPixelsX);
        int h = static_cast<int>(2.0f * rh) - 2 * marginPixels;

        cachedROI = cv::Rect(x, y, w, h) & cv::Rect(0, 0, frame.cols, frame.rows);

        if (cachedROI.width < 100 || cachedROI.height < 100)
            cachedROI = cv::Rect();
    }

    if (cachedROI.empty()) return frame;

    return frame(cachedROI);
}

cv::Mat generateCircularFOVMask(cv::Size frameSize, int /*softBorder*/) {
    // Near-binary FOV mask: 1.0 inside the circle, sharp cutoff at the edge.
    // Uses only a ~8px transition to avoid aliasing artifacts without creating
    // visible dark halos at the circular boundary.
    // The rectangular feather mask handles all blending transitions.
    cv::Mat mask(frameSize, CV_32F, cv::Scalar(0.0f));

    float cx = frameSize.width  / 2.0f;
    float cy = frameSize.height / 2.0f;
    float radius = std::min(cx, cy);
    // Very narrow transition (8 pixels) — just enough to prevent aliasing
    constexpr float EDGE_WIDTH = 8.0f;
    float innerRadius = radius - EDGE_WIDTH;

    for (int y = 0; y < frameSize.height; ++y) {
        float* row = mask.ptr<float>(y);
        float dy = static_cast<float>(y) - cy;
        for (int x = 0; x < frameSize.width; ++x) {
            float dx = static_cast<float>(x) - cx;
            float dist = std::sqrt(dx * dx + dy * dy);

            if (dist <= innerRadius) {
                row[x] = 1.0f;
            } else if (dist < radius) {
                float t = (radius - dist) / EDGE_WIDTH;
                row[x] = t;  // linear falloff over 8px
            }
        }
    }

    return mask;
}

} // namespace wsi
