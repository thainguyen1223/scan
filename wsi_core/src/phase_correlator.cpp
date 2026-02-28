#include "phase_correlator.h"
#include <opencv2/imgproc.hpp>
#include <cmath>
#include <algorithm>

namespace wsi {

PhaseCorrelator::PhaseCorrelator() {}

void PhaseCorrelator::setProcessingSize(int width, int height) {
    processingSize_ = cv::Size(width, height);
    hanningWindow_ = cv::Mat();  // Invalidate cached window
    referenceDFT_ = cv::Mat();   // Invalidate cached reference
}

void PhaseCorrelator::setConfidenceThreshold(double threshold) {
    confidenceThreshold_ = threshold;
}

cv::Mat PhaseCorrelator::prepareFrame(const cv::Mat& frame, double& scale) {
    // Convert to grayscale
    cv::Mat gray;
    if (frame.channels() > 1) {
        cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
    } else {
        gray = frame;
    }

    cv::Mat processed;

    // RESIZE (downsample) to processing size instead of center-crop.
    //
    // Center-crop was limited to detecting shifts ≤ N/2 (256px for 512x512).
    // At 40x magnification, each pixel covers 4× less physical area than 10x,
    // so the same physical stage movement produces 4× more pixel shift.
    // This easily exceeds 256px, causing phase correlation aliasing
    // (detected shift wraps around to near-zero).
    //
    // Resizing the FULL frame down to the processing window allows detecting
    // shifts up to ~50% of the original frame size (originalSize/2), regardless
    // of magnification.  The small accuracy cost (~2px at 2× downscale) is
    // negligible for stitching and is recovered by sub-pixel refinement.

    double scaleX = static_cast<double>(processingSize_.width)  / gray.cols;
    double scaleY = static_cast<double>(processingSize_.height) / gray.rows;
    scale = std::min(scaleX, scaleY);   // uniform scale, fit larger dimension

    if (scale >= 1.0) {
        // Frame is smaller or equal to processing window — use directly or upscale
        if (gray.size() == processingSize_) {
            processed = gray.clone();
            scale = 1.0;
        } else {
            cv::resize(gray, processed, processingSize_, 0, 0, cv::INTER_LINEAR);
        }
    } else {
        // Frame is larger — downscale uniformly, center in processing canvas
        int newW = static_cast<int>(std::round(gray.cols * scale));
        int newH = static_cast<int>(std::round(gray.rows * scale));
        // Clamp to processing size
        newW = std::min(newW, processingSize_.width);
        newH = std::min(newH, processingSize_.height);

        cv::Mat resized;
        cv::resize(gray, resized, cv::Size(newW, newH), 0, 0, cv::INTER_AREA);

        // Center the resized image in the processing window (zero-pad borders)
        // Both frames get identical padding, so the shift is unaffected.
        processed = cv::Mat::zeros(processingSize_, CV_8UC1);
        int offsetX = (processingSize_.width  - newW) / 2;
        int offsetY = (processingSize_.height - newH) / 2;
        resized.copyTo(processed(cv::Rect(offsetX, offsetY, newW, newH)));
    }

    // Zero out very dark pixels (circular FOV black border exclusion)
    // Prevents the black ring around microscope eyepiece from polluting the correlation
    cv::threshold(processed, processed, 15, 255, cv::THRESH_TOZERO);

    // Apply CLAHE for enhanced local contrast — improves correlation on low-contrast areas
    if (!clahe_) {
        clahe_ = cv::createCLAHE(2.0, cv::Size(8, 8));
    }
    clahe_->apply(processed, processed);

    // Convert to float
    cv::Mat floatImg;
    processed.convertTo(floatImg, CV_64F);

    // Apply Hanning window to reduce edge effects
    if (hanningWindow_.empty() || hanningWindow_.size() != processingSize_) {
        cv::createHanningWindow(hanningWindow_, processingSize_, CV_64F);
    }

    cv::multiply(floatImg, hanningWindow_, floatImg);

    return floatImg;
}

void PhaseCorrelator::setReference(const cv::Mat& reference) {
    double scale;
    cv::Mat prepared = prepareFrame(reference, scale);
    referenceScale_ = scale;

    // Compute DFT
    cv::dft(prepared, referenceDFT_, cv::DFT_COMPLEX_OUTPUT);
}

RegistrationResult PhaseCorrelator::estimateFromReference(const cv::Mat& current) {
    if (referenceDFT_.empty()) {
        return RegistrationResult{};
    }

    double scale;
    cv::Mat prepared = prepareFrame(current, scale);

    // Compute DFT of current frame
    cv::Mat currentDFT;
    cv::dft(prepared, currentDFT, cv::DFT_COMPLEX_OUTPUT);

    // Find translation
    RegistrationResult result = findTranslation(referenceDFT_, currentDFT);

    // Scale translation back to original image coordinates
    if (result.valid && referenceScale_ > 0 && referenceScale_ < 1.0) {
        result.translation.x /= referenceScale_;
        result.translation.y /= referenceScale_;
    }

    return result;
}

RegistrationResult PhaseCorrelator::estimate(const cv::Mat& reference, const cv::Mat& current) {
    setReference(reference);
    return estimateFromReference(current);
}

RegistrationResult PhaseCorrelator::findTranslation(const cv::Mat& dft1, const cv::Mat& dft2) {
    RegistrationResult result;

    // Compute cross-power spectrum: (F1 * conj(F2)) / |F1 * conj(F2)|
    cv::Mat crossPower;
    cv::mulSpectrums(dft1, dft2, crossPower, 0, true);  // true = conjugate dft2

    // Compute magnitude for normalization
    cv::Mat planes[2];
    cv::split(crossPower, planes);

    cv::Mat magnitude;
    cv::magnitude(planes[0], planes[1], magnitude);

    // Avoid division by zero
    magnitude += cv::Scalar(1e-10);

    // Normalize
    cv::divide(planes[0], magnitude, planes[0]);
    cv::divide(planes[1], magnitude, planes[1]);

    cv::merge(planes, 2, crossPower);

    // Inverse DFT to get correlation
    cv::Mat correlation;
    cv::idft(crossPower, correlation, cv::DFT_REAL_OUTPUT | cv::DFT_SCALE);

    // Shift zero frequency to center for easier interpretation
    int cx = correlation.cols / 2;
    int cy = correlation.rows / 2;

    // Find peak
    double minVal, maxVal;
    cv::Point minLoc, maxLoc;
    cv::minMaxLoc(correlation, &minVal, &maxVal, &minLoc, &maxLoc);

    // Calculate confidence
    result.confidence = calculateConfidence(correlation, maxLoc);

    if (result.confidence < confidenceThreshold_) {
        result.valid = false;
        return result;
    }

    // Sub-pixel refinement
    cv::Point2d subPixelPeak = refineSubPixel(correlation, maxLoc);

    // Convert peak location to translation
    // Peak at (x, y) means image 2 is shifted by (x, y) relative to image 1
    double dx = subPixelPeak.x;
    double dy = subPixelPeak.y;

    // Handle wrap-around (peak could be at either end of the correlation)
    if (dx > correlation.cols / 2.0) dx -= correlation.cols;
    if (dy > correlation.rows / 2.0) dy -= correlation.rows;

    result.translation = cv::Point2d(dx, dy);
    result.valid = true;

    return result;
}

cv::Point2d PhaseCorrelator::refineSubPixel(const cv::Mat& correlation, const cv::Point& peakLoc) {
    int x = peakLoc.x;
    int y = peakLoc.y;
    int w = correlation.cols;
    int h = correlation.rows;

    double subX = static_cast<double>(x);
    double subY = static_cast<double>(y);

    // Parabolic interpolation in X direction
    if (x > 0 && x < w - 1) {
        double left = correlation.at<double>(y, x - 1);
        double center = correlation.at<double>(y, x);
        double right = correlation.at<double>(y, x + 1);

        double denom = 2.0 * (2.0 * center - left - right);
        if (std::abs(denom) > 1e-10) {
            subX += (left - right) / denom;
        }
    }

    // Parabolic interpolation in Y direction
    if (y > 0 && y < h - 1) {
        double top = correlation.at<double>(y - 1, x);
        double center = correlation.at<double>(y, x);
        double bottom = correlation.at<double>(y + 1, x);

        double denom = 2.0 * (2.0 * center - top - bottom);
        if (std::abs(denom) > 1e-10) {
            subY += (top - bottom) / denom;
        }
    }

    return cv::Point2d(subX, subY);
}

double PhaseCorrelator::calculateConfidence(const cv::Mat& correlation, const cv::Point& peakLoc) {
    double peakVal = correlation.at<double>(peakLoc);

    // Reuse mask buffer — only reallocate when size changes
    if (confidenceMask_.size() != correlation.size() || confidenceMask_.type() != CV_8UC1) {
        confidenceMask_.create(correlation.size(), CV_8UC1);
        cachedPeakLoc_ = {-1, -1};
    }

    // Rebuild mask if peak location changed
    if (peakLoc != cachedPeakLoc_) {
        confidenceMask_.setTo(cv::Scalar(1));
        int r = 5;
        int x1 = std::max(0, peakLoc.x - r);
        int y1 = std::max(0, peakLoc.y - r);
        int x2 = std::min(correlation.cols, peakLoc.x + r + 1);
        int y2 = std::min(correlation.rows, peakLoc.y + r + 1);
        confidenceMask_(cv::Rect(x1, y1, x2 - x1, y2 - y1)).setTo(0);
        cachedPeakLoc_ = peakLoc;
    }

    cv::Scalar mean, stddev;
    cv::meanStdDev(correlation, mean, stddev, confidenceMask_);

    // Peak-to-sidelobe ratio
    if (stddev[0] < 1e-10) return 0.0;

    double psr = (peakVal - mean[0]) / stddev[0];

    // Normalize to 0..1 range (PSR > 10 is excellent, < 3 is poor)
    return std::max(0.0, std::min(1.0, (psr - 2.0) / 10.0));
}

} // namespace wsi
