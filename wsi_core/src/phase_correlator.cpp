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

    double scaleX = static_cast<double>(processingSize_.width)  / gray.cols;
    double scaleY = static_cast<double>(processingSize_.height) / gray.rows;

    // Non-uniform scaling: resize to fill the entire processing buffer in both X and Y.
    //
    // Previous approach (uniform scale = min(scaleX, scaleY)) left up to 47% of the
    // DFT buffer zero-padded in the short dimension.  For a 2048×1080 camera:
    //   uniform scale = 0.375 → image resized to 768×405, padded to 768×768
    //   Y signal occupies only 405/768 = 53% of DFT rows
    //   → Y sub-pixel peak is ~2× broader than X → worse Y accuracy
    //   → phase correlation drift accumulates along the Y axis during vertical scans
    //
    // Non-uniform scaling (scaleX = 0.375, scaleY = 0.711) fills all 768×768 bins:
    //   → Y DFT resolution: 1 bin = 1/0.711 ≈ 1.4 px  (was 1/0.375 ≈ 2.7 px)
    //   → ~2× better Y sub-pixel accuracy, eliminating the top-to-bottom drift bug
    //
    // The aspect-ratio distortion has NO effect on correctness: phase correlation
    // measures periodic intensity shifts, not object geometry.
    //
    // scale (out) returns scaleX for API compatibility; callers that need separate
    // X/Y scaling read referenceScaleX_ / referenceScaleY_ after setReference().
    if (gray.size() == processingSize_) {
        processed = gray.clone();
        scaleX = 1.0;
        scaleY = 1.0;
    } else {
        cv::resize(gray, processed, processingSize_, 0, 0, cv::INTER_AREA);
    }

    scale = scaleX;

    // Store both scales so estimateFromReference can scale X and Y independently.
    // NOTE: these are overwritten on every prepareFrame call.  setReference() saves
    // them into referenceScaleX_ / referenceScaleY_ immediately after this call;
    // the values set here for the CURRENT frame in estimateFromReference() are
    // intentionally ignored (the scale-back uses the saved reference values).
    referenceScaleX_ = scaleX;
    referenceScaleY_ = scaleY;

    // Zero out very dark pixels (circular FOV black border exclusion)
    // Prevents the black ring around microscope eyepiece from polluting the correlation
    cv::threshold(processed, processed, 15, 255, cv::THRESH_TOZERO);

    // Normalize contrast globally
    cv::normalize(processed, processed, 0, 255, cv::NORM_MINMAX);

    // CLAHE — Local Contrast Limited Adaptive Histogram Equalization.
    // Critical for sparse IHC/H&E staining images (colored cells on white background).
    // Without CLAHE: the mostly-white frame has almost no texture → phase correlation
    // finds a false peak in the white-on-white correlation → WRONG offset reported
    // with deceptively high confidence → tile inserted at wrong position.
    // With CLAHE: subtle local contrast in the white areas is amplified → real tissue
    // features dominate the correlation → accurate offset + reliable confidence.
    {
        auto clahe = cv::createCLAHE(2.0, cv::Size(8, 8));
        clahe->apply(processed, processed);
    }

    // Convert to float
    cv::Mat floatImg;
    processed.convertTo(floatImg, CV_32F);

    // Apply Hanning window to reduce edge effects
    if (hanningWindow_.empty() || hanningWindow_.size() != processingSize_) {
        cv::createHanningWindow(hanningWindow_, processingSize_, CV_32F);
    }

    cv::multiply(floatImg, hanningWindow_, floatImg);

    return floatImg;
}

void PhaseCorrelator::setReference(const cv::Mat& reference) {
    double scale;
    cv::Mat prepared = prepareFrame(reference, scale);

    // prepareFrame stores separate scaleX/scaleY in referenceScaleX_/Y_.
    // Capture them here before any subsequent prepareFrame call overwrites them.
    // (referenceScaleX_/Y_ are already set by prepareFrame above.)
    referenceScale_ = referenceScaleX_;   // keep legacy field in sync with X scale

    cv::dft(prepared, referenceDFT_, cv::DFT_COMPLEX_OUTPUT);

    // Clear the stored original so hasOriginalReference() returns false.
    originalReference_ = cv::Mat();
}

RegistrationResult PhaseCorrelator::estimateFromReference(const cv::Mat& current) {
    if (referenceDFT_.empty()) {
        return RegistrationResult{};
    }

    // Save reference scales before prepareFrame() overwrites them with
    // the current-frame values.
    double savedScaleX = referenceScaleX_;
    double savedScaleY = referenceScaleY_;

    double scale;
    cv::Mat prepared = prepareFrame(current, scale);

    // Compute DFT of current frame
    cv::Mat currentDFT;
    cv::dft(prepared, currentDFT, cv::DFT_COMPLEX_OUTPUT);

    // Find translation (result is in DFT-buffer pixel coordinates)
    RegistrationResult result = findTranslation(referenceDFT_, currentDFT);

    // Scale back to original image coordinates using the REFERENCE scales
    // (saved before prepareFrame() overwrote them with current-frame values).
    // Using separate X and Y scales is critical for non-square cameras:
    // with uniform scaling the Y DFT bins were 2× coarser than X, causing
    // sub-pixel Y errors to accumulate during vertical scans.
    if (result.valid) {
        if (savedScaleX > 0.0 && savedScaleX < 1.0)
            result.translation.x /= savedScaleX;
        if (savedScaleY > 0.0 && savedScaleY < 1.0)
            result.translation.y /= savedScaleY;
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

    // Gaussian peak fitting — more accurate than parabolic for smooth correlation peaks.
    // Uses ln(f(x-1)), ln(f(x)), ln(f(x+1)) to fit a Gaussian and find its center.

    // X direction
    if (x > 0 && x < w - 1) {
        double left   = correlation.at<float>(y, x - 1);
        double center = correlation.at<float>(y, x);
        double right  = correlation.at<float>(y, x + 1);

        // Gaussian fit requires all values > 0
        if (left > 1e-10 && center > 1e-10 && right > 1e-10) {
            double logL = std::log(left);
            double logC = std::log(center);
            double logR = std::log(right);
            double denom = 2.0 * (2.0 * logC - logL - logR);
            if (std::abs(denom) > 1e-10) {
                subX += (logL - logR) / denom;
            }
        } else {
            // Fallback to parabolic
            double denom = 2.0 * (2.0 * center - left - right);
            if (std::abs(denom) > 1e-10) {
                subX += (left - right) / denom;
            }
        }
    }

    // Y direction
    if (y > 0 && y < h - 1) {
        double top    = correlation.at<float>(y - 1, x);
        double center = correlation.at<float>(y, x);
        double bottom = correlation.at<float>(y + 1, x);

        if (top > 1e-10 && center > 1e-10 && bottom > 1e-10) {
            double logT = std::log(top);
            double logC = std::log(center);
            double logB = std::log(bottom);
            double denom = 2.0 * (2.0 * logC - logT - logB);
            if (std::abs(denom) > 1e-10) {
                subY += (logT - logB) / denom;
            }
        } else {
            double denom = 2.0 * (2.0 * center - top - bottom);
            if (std::abs(denom) > 1e-10) {
                subY += (top - bottom) / denom;
            }
        }
    }

    return cv::Point2d(subX, subY);
}

double PhaseCorrelator::calculateConfidence(const cv::Mat& correlation, const cv::Point& peakLoc) {
    double peakVal = correlation.at<float>(peakLoc);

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

// ════════════════════════════════════════════════════════════════
// Coarse-to-Fine Registration
// ════════════════════════════════════════════════════════════════

void PhaseCorrelator::setReferenceWithOriginal(const cv::Mat& reference) {
    // Store full-resolution grayscale copy for refinement
    if (reference.channels() > 1) {
        cv::cvtColor(reference, originalReference_, cv::COLOR_BGR2GRAY);
    } else {
        originalReference_ = reference.clone();
    }
    // Also set the normal (downscaled) reference for coarse pass
    setReference(reference);
}

RegistrationResult PhaseCorrelator::estimateCoarseToFine(const cv::Mat& reference,
                                                          const cv::Mat& current,
                                                          int refinePatchSize) {
    // Step 1: Coarse pass at processingSize_ (512x512)
    RegistrationResult coarse = estimate(reference, current);
    if (!coarse.valid) return coarse;

    // Step 2: If frames are small enough, coarse result is already good
    int maxDim = std::max(reference.cols, reference.rows);
    if (maxDim <= processingSize_.width) {
        return coarse;  // No refinement needed
    }

    // Step 3: Refine at higher resolution using overlap crops
    cv::Mat refGray, curGray;
    if (reference.channels() > 1) {
        cv::cvtColor(reference, refGray, cv::COLOR_BGR2GRAY);
    } else {
        refGray = reference;
    }
    if (current.channels() > 1) {
        cv::cvtColor(current, curGray, cv::COLOR_BGR2GRAY);
    } else {
        curGray = current;
    }

    return refineTranslation(refGray, curGray, coarse.translation, refinePatchSize);
}

RegistrationResult PhaseCorrelator::estimateCoarseToFineFromReference(const cv::Mat& current,
                                                                       int refinePatchSize) {
    // Step 1: Coarse pass using pre-computed DFT
    RegistrationResult coarse = estimateFromReference(current);
    if (!coarse.valid) return coarse;

    // Step 2: If no original reference stored or frames are small, return coarse
    if (originalReference_.empty()) return coarse;

    int maxDim = std::max(originalReference_.cols, originalReference_.rows);
    if (maxDim <= processingSize_.width) return coarse;

    // Step 3: Refine at higher resolution
    cv::Mat curGray;
    if (current.channels() > 1) {
        cv::cvtColor(current, curGray, cv::COLOR_BGR2GRAY);
    } else {
        curGray = current;
    }

    return refineTranslation(originalReference_, curGray, coarse.translation, refinePatchSize);
}

RegistrationResult PhaseCorrelator::refineTranslation(const cv::Mat& refGray,
                                                       const cv::Mat& curGray,
                                                       const cv::Point2d& coarseTranslation,
                                                       int patchSize) {
    // The coarse translation tells us: current = reference shifted by (tx, ty).
    // We crop overlapping patches at full resolution and re-run phase correlation
    // to get a much more accurate sub-pixel estimate.
    //
    // Patch extraction strategy:
    //   - In the reference, take a patch from the center
    //   - In the current frame, take a patch shifted by the coarse translation
    //   - The residual translation at full resolution is the refinement

    int refW = refGray.cols;
    int refH = refGray.rows;
    int curW = curGray.cols;
    int curH = curGray.rows;

    int halfPatch = patchSize / 2;
    int tx = static_cast<int>(std::round(coarseTranslation.x));
    int ty = static_cast<int>(std::round(coarseTranslation.y));

    // Reference patch: centered in the frame
    int refCX = refW / 2;
    int refCY = refH / 2;
    int refX1 = std::max(0, refCX - halfPatch);
    int refY1 = std::max(0, refCY - halfPatch);
    int refX2 = std::min(refW, refCX + halfPatch);
    int refY2 = std::min(refH, refCY + halfPatch);

    // Current patch: centered at (center + coarse translation)
    int curCX = refCX + tx;
    int curCY = refCY + ty;
    int curX1 = std::max(0, curCX - halfPatch);
    int curY1 = std::max(0, curCY - halfPatch);
    int curX2 = std::min(curW, curCX + halfPatch);
    int curY2 = std::min(curH, curCY + halfPatch);

    // Compute intersection size (both patches must be the same size)
    int patchW = std::min(refX2 - refX1, curX2 - curX1);
    int patchH = std::min(refY2 - refY1, curY2 - curY1);

    // Patches must be large enough for meaningful phase correlation
    if (patchW < 128 || patchH < 128) {
        // Overlap too small — return coarse result
        RegistrationResult result;
        result.translation = coarseTranslation;
        result.confidence = 0.5;
        result.valid = true;
        return result;
    }

    // Ensure sizes match exactly
    cv::Rect refROI(refX1, refY1, patchW, patchH);
    cv::Rect curROI(curX1, curY1, patchW, patchH);

    cv::Mat refPatch = refGray(refROI);
    cv::Mat curPatch = curGray(curROI);

    // Run phase correlation on the high-resolution patches.
    // Use FFT-friendly sizes (power of 2) for each dimension independently
    // to avoid non-uniform scaling of non-square patches.
    int fftW = cv::getOptimalDFTSize(patchW);
    int fftH = cv::getOptimalDFTSize(patchH);
    // Cap for performance
    fftW = std::min(fftW, 1024);
    fftH = std::min(fftH, 1024);

    // Separate scale factors for X and Y (handles non-square patches)
    double refineScaleX = static_cast<double>(fftW) / patchW;
    double refineScaleY = static_cast<double>(fftH) / patchH;

    cv::Mat refResized, curResized;
    bool needsResize = (std::abs(refineScaleX - 1.0) > 0.05 || std::abs(refineScaleY - 1.0) > 0.05);

    if (needsResize) {
        cv::resize(refPatch, refResized, cv::Size(fftW, fftH), 0, 0, cv::INTER_AREA);
        cv::resize(curPatch, curResized, cv::Size(fftW, fftH), 0, 0, cv::INTER_AREA);
    } else {
        // Pad to FFT-friendly size (keep original resolution)
        refResized = cv::Mat::zeros(fftH, fftW, CV_8UC1);
        curResized = cv::Mat::zeros(fftH, fftW, CV_8UC1);
        refPatch.copyTo(refResized(cv::Rect(0, 0, patchW, patchH)));
        curPatch.copyTo(curResized(cv::Rect(0, 0, patchW, patchH)));
        refineScaleX = 1.0;
        refineScaleY = 1.0;
    }

    // Normalize contrast — faster than CLAHE
    cv::normalize(refResized, refResized, 0, 255, cv::NORM_MINMAX);
    cv::normalize(curResized, curResized, 0, 255, cv::NORM_MINMAX);

    // Convert to float and apply Hanning window (matching actual patch size)
    cv::Mat hanningRef;
    cv::createHanningWindow(hanningRef, cv::Size(fftW, fftH), CV_64F);

    cv::Mat refFloat, curFloat;
    refResized.convertTo(refFloat, CV_64F);
    curResized.convertTo(curFloat, CV_64F);
    cv::multiply(refFloat, hanningRef, refFloat);
    cv::multiply(curFloat, hanningRef, curFloat);

    // DFT
    cv::Mat refDFT, curDFT;
    cv::dft(refFloat, refDFT, cv::DFT_COMPLEX_OUTPUT);
    cv::dft(curFloat, curDFT, cv::DFT_COMPLEX_OUTPUT);

    // Cross-power spectrum
    cv::Mat crossPower;
    cv::mulSpectrums(refDFT, curDFT, crossPower, 0, true);

    cv::Mat planes[2];
    cv::split(crossPower, planes);
    cv::Mat mag;
    cv::magnitude(planes[0], planes[1], mag);
    mag += cv::Scalar(1e-10);
    cv::divide(planes[0], mag, planes[0]);
    cv::divide(planes[1], mag, planes[1]);
    cv::merge(planes, 2, crossPower);

    cv::Mat correlation;
    cv::idft(crossPower, correlation, cv::DFT_REAL_OUTPUT | cv::DFT_SCALE);

    // Find peak
    double minVal, maxVal;
    cv::Point minLoc, maxLoc;
    cv::minMaxLoc(correlation, &minVal, &maxVal, &minLoc, &maxLoc);

    // Confidence check
    double confidence = calculateConfidence(correlation, maxLoc);
    if (confidence < confidenceThreshold_ * 0.7) {
        // Refinement failed — return coarse result
        RegistrationResult result;
        result.translation = coarseTranslation;
        result.confidence = 0.5;
        result.valid = true;
        return result;
    }

    // Sub-pixel refinement on the fine correlation
    cv::Point2d subPeak = refineSubPixel(correlation, maxLoc);

    double dx = subPeak.x;
    double dy = subPeak.y;
    if (dx > correlation.cols / 2.0) dx -= correlation.cols;
    if (dy > correlation.rows / 2.0) dy -= correlation.rows;

    // Scale residual back to original pixel coordinates (separate X/Y scales)
    double residualX = dx / refineScaleX;
    double residualY = dy / refineScaleY;

    // Sanity check: if the residual is unreasonably large, it likely means
    // the fine correlation failed (e.g., low texture, repetitive pattern).
    // In that case, trust the coarse result instead.
    double maxResidual = 15.0;  // pixels at full resolution
    if (std::abs(residualX) > maxResidual || std::abs(residualY) > maxResidual) {
        RegistrationResult result;
        result.translation = coarseTranslation;
        result.confidence = confidence * 0.7;
        result.valid = true;
        return result;
    }

    // Total translation = coarse integer part + refined residual
    // The patches were extracted at (refCenter) and (refCenter + coarseTranslation),
    // so the residual is the correction to the coarse estimate.
    RegistrationResult result;
    result.translation.x = static_cast<double>(tx) + residualX;
    result.translation.y = static_cast<double>(ty) + residualY;
    result.confidence = confidence;
    result.valid = true;

    return result;
}

} // namespace wsi
