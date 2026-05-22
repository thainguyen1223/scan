#include "stitcher_pipeline.h"
#include "camera_acquisition.h"

#include <opencv2/imgproc.hpp>
#include <opencv2/features2d.hpp>
#include <opencv2/calib3d.hpp>
#include <cmath>
#include <algorithm>
#include <numeric>

namespace wsi {

// ════════════════════════════════════════════════════════════════
// Construction / Destruction
// ════════════════════════════════════════════════════════════════

StitcherPipeline::StitcherPipeline(TilePyramid* pyramid, QObject* parent)
    : QObject(parent)
    , pyramid_(pyramid)
    , blender_(12)
{
    qRegisterMetaType<TileInsertedEvent>("TileInsertedEvent");
    qRegisterMetaType<PipelineStatus>("PipelineStatus");
    qRegisterMetaType<cv::Mat>("cv::Mat");
}

StitcherPipeline::~StitcherPipeline() {
    stop();
}

// ════════════════════════════════════════════════════════════════
// Lifecycle
// ════════════════════════════════════════════════════════════════

void StitcherPipeline::start(CameraAcquisition* camera) {
    if (running_.load(std::memory_order_acquire)) return;
    if (!camera || !camera->isOpen()) {
        emit errorOccurred("Camera is not open");
        return;
    }

    camera_ = camera;
    stopRequested_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);

    // Pre-allocate ring buffer at camera resolution
    auto fmt = camera_->getCurrentFormat();
    ringBuffer_.reset();
    ringBuffer_.allocate(fmt.width, fmt.height, CV_8UC3);

    // Configure phase correlator
    {
        std::lock_guard<std::mutex> lk(configMutex_);
        correlator_.setProcessingSize(config_.phaseProcessingWidth, config_.phaseProcessingHeight);
        correlator_.setConfidenceThreshold(config_.phaseConfidenceThreshold);
    }

    // FPS counters
    captureFpsStart_ = std::chrono::steady_clock::now();
    stitchFpsStart_ = std::chrono::steady_clock::now();
    lastStatusEmit_ = std::chrono::steady_clock::now();
    lastLiveEmit_ = std::chrono::steady_clock::time_point{};  // Emit immediately on first frame
    captureFrameCount_ = 0;
    stitchFrameCount_ = 0;

    // Launch threads
    captureThread_ = std::thread(&StitcherPipeline::captureLoop, this);
    stitcherThread_ = std::thread(&StitcherPipeline::stitcherLoop, this);
}

void StitcherPipeline::stop() {
    if (!running_.load(std::memory_order_acquire)) return;

    stopRequested_.store(true, std::memory_order_release);

    if (captureThread_.joinable()) captureThread_.join();
    if (stitcherThread_.joinable()) stitcherThread_.join();

    running_.store(false, std::memory_order_release);
    camera_ = nullptr;
}

void StitcherPipeline::resetSession() {
    bool wasRunning = running_.load();
    if (wasRunning) stop();

    // Reset stitcher state
    lastFrame_ = cv::Mat();
    globalPosition_ = {0, 0};
    tileCount_ = 0;
    hasFirstFrame_ = false;
    fovROI_ = cv::Rect();
    fovMaskSet_ = false;
    keyframes_.clear();
    trackingLost_ = false;
    consecutiveFailures_ = 0;
    postRelocGuardFrames_ = 0;
    referenceBrightness_ = -1.0;
    exposureGain_ = 1.0;
    tilePositions_.clear();
    poseConstraints_.clear();
    lastGlobalAlignTile_ = 0;

    {
        std::lock_guard<std::mutex> lk(statusMutex_);
        lastStatus_ = PipelineStatus{};
    }

    pyramid_->clear();
}

// ════════════════════════════════════════════════════════════════
// Configuration / Queries
// ════════════════════════════════════════════════════════════════

void StitcherPipeline::setConfig(const PipelineConfig& cfg) {
    std::lock_guard<std::mutex> lk(configMutex_);
    config_ = cfg;
}

PipelineConfig StitcherPipeline::getConfig() const {
    std::lock_guard<std::mutex> lk(configMutex_);
    return config_;
}

void StitcherPipeline::setFlatFieldCalibration(const FlatFieldCalibration& cal) {
    flatField_ = cal;
    hasFlatField_ = cal.isValid();
    std::lock_guard<std::mutex> lk(configMutex_);
    config_.enableFlatField = hasFlatField_;
}

bool StitcherPipeline::hasFlatFieldCalibration() const {
    return hasFlatField_;
}

cv::Point2d StitcherPipeline::currentPosition() const {
    std::lock_guard<std::mutex> lk(statusMutex_);
    return lastStatus_.position;
}

int StitcherPipeline::tileCount() const {
    std::lock_guard<std::mutex> lk(statusMutex_);
    return lastStatus_.tileCount;
}

PipelineStatus StitcherPipeline::lastStatus() const {
    std::lock_guard<std::mutex> lk(statusMutex_);
    return lastStatus_;
}

// ════════════════════════════════════════════════════════════════
// Capture Thread
// ════════════════════════════════════════════════════════════════

void StitcherPipeline::captureLoop() {
    // Track camera frame counter to avoid re-processing the same frame.
    // ToupCam re-serves the latest frame on every grabFrame call until the SDK
    // delivers a new one; without dedup the ring buffer fills with duplicates,
    // causing phase correlation to report (0,0) / conf=1.0 forever.
    // getFrameCount() returns 0 for non-ToupCam backends — check is bypassed.
    uint64_t lastSeenFrameCount = camera_->getFrameCount();

    while (!stopRequested_.load(std::memory_order_acquire)) {
        // Skip if no new frame from camera yet (ToupCam only)
        uint64_t currentFrameCount = camera_->getFrameCount();
        if (currentFrameCount > 0 && currentFrameCount == lastSeenFrameCount) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }

        Frame* slot = ringBuffer_.tryBeginWrite();
        if (!slot) {
            // Buffer full - stitcher is behind. Yield briefly.
            std::this_thread::sleep_for(std::chrono::microseconds(500));
            continue;
        }

        // Grab frame directly into pre-allocated slot
        int64_t ts = 0;
        bool ok = camera_->grabFrame(slot->image, ts);
        if (!ok) {
            // Camera error - yield and retry
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }

        lastSeenFrameCount = currentFrameCount;
        slot->timestamp = ts;
        slot->sequence = captureFrameCount_++;
        ringBuffer_.endWrite();

        // Optional throttle
        PipelineConfig cfg;
        {
            std::lock_guard<std::mutex> lk(configMutex_);
            cfg = config_;
        }
        if (cfg.captureIntervalMs > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(cfg.captureIntervalMs));
        }
    }
}

// ════════════════════════════════════════════════════════════════
// Stitcher Thread
// ════════════════════════════════════════════════════════════════

void StitcherPipeline::stitcherLoop() {
    while (!stopRequested_.load(std::memory_order_acquire)) {
        // Always read the newest frame (skip intermediates)
        const Frame* frame = ringBuffer_.readNewest();
        if (!frame) {
            std::this_thread::sleep_for(std::chrono::microseconds(500));
            continue;
        }

        auto t0 = std::chrono::steady_clock::now();

        // Clone the frame data since we'll release the ring buffer slot
        cv::Mat rawFrame = frame->image.clone();
        ringBuffer_.endRead();

        ++stitchFrameCount_;

        // Preprocess: FOV crop, flat-field, exposure compensation
        cv::Mat preprocessed = preprocessFrame(rawFrame);

        // Post-processing: brightness, contrast, saturation
        cv::Mat postProcessed = postProcessFrame(preprocessed);

        // Process the post-processed frame (skip internal preprocessing)
        ProcessResult result = processFrame(postProcessed, /*alreadyPreprocessed=*/true);

        // Compute timing
        auto t1 = std::chrono::steady_clock::now();
        double processMs = std::chrono::duration<double, std::milli>(t1 - t0).count();

        // Emit live frame for canvas overlay — throttled to 30 FPS
        // Use the CROPPED (preprocessed) frame so the live overlay matches
        // the rectangular tiles and doesn't show circular black borders.
        static constexpr int CANVAS_OFFSET = 50000;
        auto nowLive = std::chrono::steady_clock::now();
        double sinceLastLive = std::chrono::duration<double, std::milli>(nowLive - lastLiveEmit_).count();
        if (sinceLastLive >= 33.0) {
            // World dimensions = cropped frame size (same as inserted tiles)
            double worldW = postProcessed.cols;
            double worldH = postProcessed.rows;

            // Position: tiles are placed at globalPosition + CANVAS_OFFSET;
            // the live frame uses the same coordinate space.
            double liveX = globalPosition_.x + CANVAS_OFFSET;
            double liveY = globalPosition_.y + CANVAS_OFFSET;

            // Downscale display frame to max 1024 on longest side
            cv::Mat displayFrame;
            int maxDim = std::max(postProcessed.cols, postProcessed.rows);
            if (maxDim > 1024) {
                double s = 1024.0 / maxDim;
                cv::resize(postProcessed, displayFrame, cv::Size(), s, s, cv::INTER_AREA);
            } else {
                displayFrame = postProcessed.clone();  // sub-matrix có step sai → clone để liên tục
            }

            emit liveFrameReady(displayFrame, liveX, liveY, worldW, worldH, result.blurScore);
            lastLiveEmit_ = nowLive;
        }

        // Throttle status updates to ~20 Hz
        auto now = std::chrono::steady_clock::now();
        double sinceLastStatus = std::chrono::duration<double, std::milli>(now - lastStatusEmit_).count();
        if (sinceLastStatus >= 50.0) {
            // Compute FPS
            double capElapsed = std::chrono::duration<double>(now - captureFpsStart_).count();
            double stElapsed = std::chrono::duration<double>(now - stitchFpsStart_).count();
            double capFps = (capElapsed > 0.1) ? captureFrameCount_ / capElapsed : 0.0;
            double stFps = (stElapsed > 0.1) ? stitchFrameCount_ / stElapsed : 0.0;

            // Reset FPS counters periodically (every 2s) for rolling average
            if (capElapsed > 2.0) {
                captureFpsStart_ = now;
                captureFrameCount_ = 0;
            }
            if (stElapsed > 2.0) {
                stitchFpsStart_ = now;
                stitchFrameCount_ = 0;
            }

            PipelineStatus status;
            status.position = globalPosition_;
            status.tileCount = tileCount_;
            status.keyframeCount = static_cast<int>(keyframes_.size());
            status.totalFrames = frame->sequence;
            status.captureFps = capFps;
            status.stitchFps = stFps;
            status.lastProcessTimeMs = processMs;
            status.blurScore = result.blurScore;
            {
                std::lock_guard<std::mutex> lk(configMutex_);
                status.blurThreshold = config_.blurThreshold;
            }
            status.movement = result.movement;
            status.phaseConfidence = result.phaseConfidence;
            status.tracking = !result.trackingLost;
            status.featurelessArea = result.featurelessArea;
            status.loopClosed = result.relocalized;

            {
                std::lock_guard<std::mutex> lk(statusMutex_);
                lastStatus_ = status;
            }

            emit statusUpdated(status);
            lastStatusEmit_ = now;
        }
    }
}

// ════════════════════════════════════════════════════════════════
// Frame Processing
// ════════════════════════════════════════════════════════════════

StitcherPipeline::ProcessResult StitcherPipeline::processFrame(const cv::Mat& input, bool alreadyPreprocessed) {
    ProcessResult result;

    // Read config once per frame
    PipelineConfig cfg;
    {
        std::lock_guard<std::mutex> lk(configMutex_);
        cfg = config_;
    }

    // 1. Preprocess: FOV crop, flat-field, exposure compensation
    cv::Mat frame = alreadyPreprocessed ? input : preprocessFrame(input);

    // 2. Blur check
    cv::Mat gray;
    cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
    result.blurScore = computeBlurScore(gray);

    bool isBlurry = false;
    if (result.blurScore < cfg.blurThreshold) {
        result.tooBlurry = true;
        isBlurry = true;
        // Bắt buộc KHÔNG RETURN ở đây!
        // Giải phẫu học thuật toán: Nếu cắt đứt track tại đây vì hình mờ,
        // khung hình nét tiếp theo sẽ bị cách quá xa, mất 100% overlap,
        // dẫn tới rớt track hoàn toàn. Ta phải tính offset của cả hình mờ.
    }

    // 3. First frame - set reference; insert tile only when stitching is enabled
    if (!hasFirstFrame_) {
        correlator_.setReference(gray);
        lastFrame_ = gray;
        hasFirstFrame_ = true;

        if (stitchingEnabled_.load(std::memory_order_acquire)) {
            cv::Mat enhanced;
            frame.convertTo(enhanced, -1, 1.10, -12);
            insertTile(enhanced, globalPosition_);
            storeKeyframe(gray, globalPosition_);
            result.captured = true;
        }
        return result;
    }

    // 4. Estimate translation via phase correlation (pass gray to avoid redundant cvtColor)
    cv::Point2d offset;
    double confidence = 0.0;
    bool phaseOk = tryPhaseCorrelation(gray, offset, confidence);
    result.phaseConfidence = confidence;

    bool translationFound = false;

    if (phaseOk) {
        translationFound = true;
        result.movement = std::sqrt(offset.x * offset.x + offset.y * offset.y);
    } else {
        result.featurelessArea = true;

        // 5. Fallback to ORB if phase correlation fails
        if (cfg.enableORBFallback) {
            int matchCount = 0;
            bool orbOk = tryORBFallback(frame, offset, matchCount);
            if (orbOk) {
                translationFound = true;
                result.movement = std::sqrt(offset.x * offset.x + offset.y * offset.y);
            }
        }
    }

    // 6. If no translation found, attempt relocalization
    if (!translationFound) {
        consecutiveFailures_++;

        if (consecutiveFailures_ > 5 && cfg.enableRelocalization) {
            trackingLost_ = true;
            cv::Point2d newPos;
            if (tryRelocalize(gray, newPos)) {
                globalPosition_ = newPos;
                correlator_.setReference(gray);
                lastFrame_ = gray;
                trackingLost_ = false;
                consecutiveFailures_ = 0;
                result.relocalized = true;
                // Guard: suppress tile insertion for the next N frames while phase
                // correlation re-establishes a stable reference.  This prevents the
                // first few post-relocalization frames (which may still have uncertain
                // position) from writing misaligned tiles over existing scan data.
                postRelocGuardFrames_ = kPostRelocGuardFrames;
                return result;
            }
        }

        result.trackingLost = true;
        result.matchFailed = true;
        return result;
    }

    // 7. Check movement thresholds
    if (result.movement < cfg.minMovement) {
        result.notEnoughMovement = true;
        // Do NOT update correlator reference here — we need to accumulate
        // movement since the last captured tile.  The reference stays at the
        // last-captured frame so successive small movements add up until
        // the threshold is reached.
        return result;
    }
    if (result.movement > cfg.maxMovement) {
        result.tooMuchMovement = true;
        // Mặc dù di chuyển nhanh, ta vẫn KHÔNG return để tránh bị bỏ dở (gap đen).
        // Nếu thuật toán đã track thành công (tìm ra translation), ta cứ cho phép ghép ảnh.
    }

    // 8. Update global position
    globalPosition_.x += offset.x;
    globalPosition_.y += offset.y;

    // 9. Count down post-relocalization guard before allowing tile insertion
    if (postRelocGuardFrames_ > 0) {
        --postRelocGuardFrames_;
        // Update tracking reference so phase correlation stays locked in,
        // but do not write tiles — position may still be drifting toward ground truth.
        correlator_.setReference(gray);
        lastFrame_ = gray;
        consecutiveFailures_ = 0;
        trackingLost_ = false;
        return result;
    }

    if (!isBlurry && stitchingEnabled_.load(std::memory_order_acquire)) {
        // 10. Apply subtle contrast enhancement before tile insertion.
        //     This makes tissue details pop (darks darker, lights brighter)
        //     matching the visual quality of professional scanning software.
        //     alpha=1.10 + beta=-12 creates an S-curve effect at pixel ~120.
        //     Cost: <0.5ms (in-place convertTo on the cropped frame).
        cv::Mat enhanced;
        frame.convertTo(enhanced, -1, 1.10, -12);

        // Tự động làm nét thêm ảnh (ưu tiên quang học)
        enhanced = sharpenForScan(enhanced);

        insertTile(enhanced, globalPosition_);
        result.captured = true;
    }

    // 11. Update reference for next frame
    correlator_.setReference(gray);
    lastFrame_ = gray;
    consecutiveFailures_ = 0;
    trackingLost_ = false;

    // 12. Keyframe storage — only when stitching; in preview mode tileCount_=0 always
    if (cfg.enableRelocalization && stitchingEnabled_.load(std::memory_order_acquire) &&
        tileCount_ > 0 && (tileCount_ % cfg.keyframeInterval == 0)) {
        storeKeyframe(gray, globalPosition_);
    }

    // 13. Loop closure check
    if (cfg.enableLoopClosure && tileCount_ > 10) {
        if (detectLoopClosure(globalPosition_)) {
            result.loopClosed = true;
        }
    }

    // 14. Global alignment
    if (cfg.enableLoopClosure && cfg.globalAlignmentInterval > 0 &&
        (tileCount_ - lastGlobalAlignTile_) >= cfg.globalAlignmentInterval) {
        if (runGlobalAlignment()) {
            result.globalAlignmentRan = true;
        }
        lastGlobalAlignTile_ = tileCount_;
    }

    return result;
}

// ════════════════════════════════════════════════════════════════
// Preprocessing
// ════════════════════════════════════════════════════════════════

cv::Mat StitcherPipeline::preprocessFrame(const cv::Mat& raw) {
    cv::Mat frame = raw;

    // FOV crop
    PipelineConfig cfg;
    {
        std::lock_guard<std::mutex> lk(configMutex_);
        cfg = config_;
    }

    if (cfg.enableFOVCrop) {
        frame = cropToFOV(frame, fovROI_, cfg.fovBrightnessThreshold, cfg.fovMarginPixels, cfg.fovMarginPixelsX);

        if (!fovMaskSet_ && !fovROI_.empty()) {
            // Inscribed-square crop: all pixels are inside the circular FOV,
            // so no circular FOV mask is needed. The feather mask alone handles
            // edge blending. Setting a circular mask here would incorrectly
            // zero the 4 corners of the inscribed square (which ARE inside
            // the lens circle), causing dark seam artifacts.
            fovMaskSet_ = true;
        }
    }

    // Flat-field correction
    if (cfg.enableFlatField && hasFlatField_) {
        frame = flatField_.apply(frame);
    }

    // Exposure compensation
    if (cfg.enableExposureCompensation) {
        frame = compensateExposure(frame);
    }

    return frame;
}

cv::Mat StitcherPipeline::postProcessFrame(const cv::Mat& frame) {
    PipelineConfig cfg;
    {
        std::lock_guard<std::mutex> lk(configMutex_);
        cfg = config_;
    }

    // Skip if all adjustments are zero (fast path)
    if (std::abs(cfg.brightness) < 1.0 &&
        std::abs(cfg.contrast)   < 1.0 &&
        std::abs(cfg.saturation) < 1.0)
        return frame;

    cv::Mat result = frame;

    // Brightness and contrast: out = alpha * in + beta
    //   alpha = contrast multiplier (1.0 = no change)
    //   beta  = brightness offset
    if (std::abs(cfg.brightness) >= 1.0 || std::abs(cfg.contrast) >= 1.0) {
        double alpha = 1.0 + cfg.contrast / 100.0;   // range [0.0, 2.0]
        double beta  = cfg.brightness * 2.55;          // range [-255, +255]
        result = result.clone();
        result.convertTo(result, -1, alpha, beta);
    }

    // Saturation: scale S channel in HSV space
    if (std::abs(cfg.saturation) >= 1.0) {
        cv::Mat hsv;
        cv::cvtColor(result, hsv, cv::COLOR_BGR2HSV);
        std::vector<cv::Mat> channels;
        cv::split(hsv, channels);
        double satFactor = 1.0 + cfg.saturation / 100.0;  // range [0.0, 2.0]
        channels[1].convertTo(channels[1], -1, satFactor, 0);
        cv::merge(channels, hsv);
        cv::cvtColor(hsv, result, cv::COLOR_HSV2BGR);
    }

    return result;
}

double StitcherPipeline::computeBlurScore(const cv::Mat& gray) {
    return computeLaplacianVariance(gray);
}

// ════════════════════════════════════════════════════════════════
// Phase Correlation
// ════════════════════════════════════════════════════════════════

bool StitcherPipeline::tryPhaseCorrelation(const cv::Mat& current,
                                            cv::Point2d& offset,
                                            double& confidence) {
    if (!correlator_.hasReference()) return false;

    // Single-pass phase correlation — no coarse-to-fine refinement.
    // The 512×512 DFT is sufficient for typical slide movements.
    RegistrationResult reg = correlator_.estimateFromReference(current);
    confidence = reg.confidence;

    if (!reg.valid) return false;

    offset = reg.translation;
    return true;
}

// ════════════════════════════════════════════════════════════════
// ORB Fallback
// ════════════════════════════════════════════════════════════════

bool StitcherPipeline::tryORBFallback(const cv::Mat& current,
                                       cv::Point2d& offset,
                                       int& matchCount) {
    if (lastFrame_.empty()) return false;

    PipelineConfig cfg;
    {
        std::lock_guard<std::mutex> lk(configMutex_);
        cfg = config_;
    }

    // Convert current to grayscale if needed
    cv::Mat gray;
    if (current.channels() > 1) {
        cv::cvtColor(current, gray, cv::COLOR_BGR2GRAY);
    } else {
        gray = current;
    }

    // Downscale for faster ORB
    cv::Mat lastSmall, currSmall;
    double scale = 1.0;
    int maxDim = std::max(gray.cols, gray.rows);
    if (maxDim > 1024) {
        scale = 1024.0 / maxDim;
        cv::resize(lastFrame_, lastSmall, cv::Size(), scale, scale, cv::INTER_AREA);
        cv::resize(gray, currSmall, cv::Size(), scale, scale, cv::INTER_AREA);
    } else {
        lastSmall = lastFrame_;
        currSmall = gray;
    }

    // ORB detection + matching
    auto orb = cv::ORB::create(500);
    std::vector<cv::KeyPoint> kp1, kp2;
    cv::Mat desc1, desc2;
    orb->detectAndCompute(lastSmall, cv::noArray(), kp1, desc1);
    orb->detectAndCompute(currSmall, cv::noArray(), kp2, desc2);

    if (desc1.empty() || desc2.empty() ||
        desc1.rows < cfg.orbMinMatches || desc2.rows < cfg.orbMinMatches) {
        return false;
    }

    cv::BFMatcher matcher(cv::NORM_HAMMING, true);
    std::vector<cv::DMatch> matches;
    matcher.match(desc1, desc2, matches);

    if (static_cast<int>(matches.size()) < cfg.orbMinMatches) {
        return false;
    }

    // Sort by distance, keep best 80%
    std::sort(matches.begin(), matches.end(),
              [](const cv::DMatch& a, const cv::DMatch& b) { return a.distance < b.distance; });
    size_t keepN = std::max(static_cast<size_t>(cfg.orbMinMatches),
                            static_cast<size_t>(matches.size() * 0.8));
    if (keepN < matches.size()) matches.resize(keepN);

    // Extract matched points
    std::vector<cv::Point2f> pts1, pts2;
    pts1.reserve(matches.size());
    pts2.reserve(matches.size());
    for (const auto& m : matches) {
        pts1.push_back(kp1[m.queryIdx].pt);
        pts2.push_back(kp2[m.trainIdx].pt);
    }

    // RANSAC translation estimation
    std::vector<uchar> inlierMask;
    cv::Mat H = cv::estimateAffinePartial2D(pts1, pts2, inlierMask,
                                             cv::RANSAC, cfg.ransacThreshold);
    if (H.empty()) return false;

    int inliers = cv::countNonZero(inlierMask);
    if (inliers < cfg.orbMinMatches) return false;

    matchCount = inliers;

    // Extract translation from affine matrix
    double tx = H.at<double>(0, 2);
    double ty = H.at<double>(1, 2);

    // Scale back to full resolution
    if (scale < 1.0) {
        tx /= scale;
        ty /= scale;
    }

    offset = cv::Point2d(tx, ty);
    return true;
}

// ════════════════════════════════════════════════════════════════
// Hybrid Registration (Phase Correlation + ORB verification)
// ════════════════════════════════════════════════════════════════

bool StitcherPipeline::tryHybridRegistration(const cv::Mat& frame,
                                              cv::Point2d& offset,
                                              double& confidence) {
    PipelineConfig cfg;
    {
        std::lock_guard<std::mutex> lk(configMutex_);
        cfg = config_;
    }

    // Step 1: Always try phase correlation first (fast, ~15-25ms)
    cv::Point2d phaseOffset;
    double phaseConf = 0;
    bool phaseOk = tryPhaseCorrelation(frame, phaseOffset, phaseConf);

    // Step 2: If phase confidence is high, trust it directly
    if (phaseOk && phaseConf > 0.30) {
        offset = phaseOffset;
        confidence = phaseConf;
        return true;
    }

    // Step 3: Phase uncertain or failed — try ORB for verification/fallback
    if (!cfg.enableORBFallback) {
        if (phaseOk) {
            offset = phaseOffset;
            confidence = phaseConf;
            return true;
        }
        return false;
    }

    cv::Point2d orbOffset;
    int orbMatches = 0;
    bool orbOk = tryORBFallback(frame, orbOffset, orbMatches);

    // Step 4: Combine results
    if (phaseOk && orbOk) {
        // Both succeeded — check if they agree
        double dx = phaseOffset.x - orbOffset.x;
        double dy = phaseOffset.y - orbOffset.y;
        double disagreement = std::sqrt(dx * dx + dy * dy);

        if (disagreement < 15.0) {
            // They agree — weighted average favoring the method with more certainty
            double phaseW = phaseConf;
            double orbW = std::min(1.0, orbMatches / 30.0);
            double totalW = phaseW + orbW;
            offset.x = (phaseOffset.x * phaseW + orbOffset.x * orbW) / totalW;
            offset.y = (phaseOffset.y * phaseW + orbOffset.y * orbW) / totalW;
            confidence = std::min(1.0, (phaseConf + orbW) / 2.0);
        } else {
            // Disagreement — prefer the method with higher reliability
            double orbConf = std::min(1.0, orbMatches / 25.0);
            if (phaseConf > 0.20 && phaseConf > orbConf) {
                offset = phaseOffset;
                confidence = phaseConf * 0.8;
            } else {
                offset = orbOffset;
                confidence = orbConf;
            }
        }
        return true;
    } else if (phaseOk) {
        offset = phaseOffset;
        confidence = phaseConf;
        return true;
    } else if (orbOk) {
        offset = orbOffset;
        confidence = std::min(1.0, orbMatches / 20.0);
        return true;
    }

    return false;
}

// ════════════════════════════════════════════════════════════════
// Tile Insertion
// ════════════════════════════════════════════════════════════════

void StitcherPipeline::insertTile(const cv::Mat& frame, const cv::Point2d& position) {
    // Canvas offset: map world position to pyramid coordinates
    // Pyramid uses non-negative coordinates internally
    static constexpr int CANVAS_OFFSET = 50000;
    int px = static_cast<int>(std::round(position.x)) + CANVAS_OFFSET;
    int py = static_cast<int>(std::round(position.y)) + CANVAS_OFFSET;

    // NOTE: Frame-level exposure compensation is already done in preprocessFrame()
    // via compensateExposure() which uses per-channel EMA gains. No additional
    // gain correction needed here — doing it per-tile caused bright/dark squares.
    std::vector<TileCoord> modified = pyramid_->insertImage(frame, px, py);

    tileCount_++;
    tilePositions_.push_back(position);

    // Emit tile insertion event
    TileInsertedEvent event;
    event.modifiedTiles = std::move(modified);
    event.worldPosition = position;
    emit tilesInserted(event);
}

// ════════════════════════════════════════════════════════════════
// Keyframes & Relocalization
// ════════════════════════════════════════════════════════════════

void StitcherPipeline::storeKeyframe(const cv::Mat& gray, const cv::Point2d& position) {
    PipelineConfig cfg;
    {
        std::lock_guard<std::mutex> lk(configMutex_);
        cfg = config_;
    }

    Keyframe kf;
    // Store downscaled for memory efficiency
    int maxDim = std::max(gray.cols, gray.rows);
    if (maxDim > 512) {
        double s = 512.0 / maxDim;
        cv::resize(gray, kf.image, cv::Size(), s, s, cv::INTER_AREA);
    } else {
        kf.image = gray.clone();
    }
    kf.position = position;
    kf.tileIndex = tileCount_;

    // Extract ORB features for relocalization robustness
    auto orb = cv::ORB::create(500);
    orb->detectAndCompute(kf.image, cv::noArray(), kf.keypoints, kf.descriptors);

    keyframes_.push_back(std::move(kf));

    // Evict oldest if over limit
    if (static_cast<int>(keyframes_.size()) > cfg.maxKeyframes) {
        keyframes_.erase(keyframes_.begin());
    }
}

bool StitcherPipeline::tryRelocalize(const cv::Mat& frame, cv::Point2d& newPosition) {
    if (keyframes_.empty()) return false;

    PipelineConfig cfg;
    {
        std::lock_guard<std::mutex> lk(configMutex_);
        cfg = config_;
    }

    // Resize current frame to match keyframe size
    cv::Mat current;
    int maxDim = std::max(frame.cols, frame.rows);
    double frameScale = 1.0;
    if (maxDim > 512) {
        frameScale = 512.0 / maxDim;
        cv::resize(frame, current, cv::Size(), frameScale, frameScale, cv::INTER_AREA);
    } else {
        current = frame;
    }

    // Extract ORB for current frame
    auto orb = cv::ORB::create(500);
    std::vector<cv::KeyPoint> currKp;
    cv::Mat currDesc;
    orb->detectAndCompute(current, cv::noArray(), currKp, currDesc);

    if (currDesc.empty() || currDesc.rows < cfg.orbMinMatches) {
        return false;
    }

    cv::BFMatcher matcher(cv::NORM_HAMMING, true);

    // Relocalization requires much stronger geometric evidence than normal ORB fallback.
    // With only ~20% spatial overlap, RANSAC inlier count collapses — raising this threshold
    // directly rejects low-overlap false positives that caused tile misalignment.
    const int relocMinInliers = std::max(15, cfg.orbMinMatches * 2);

    int bestInliers = 0;
    cv::Point2d bestOffset;
    int bestKeyframeIdx = -1;

    for (int i = static_cast<int>(keyframes_.size()) - 1; i >= 0; --i) {
        const auto& kf = keyframes_[i];
        if (kf.descriptors.empty()) continue;

        std::vector<cv::DMatch> matches;
        matcher.match(kf.descriptors, currDesc, matches);

        if (static_cast<int>(matches.size()) < relocMinInliers) continue;

        // Sort by distance, keep best 80%
        std::sort(matches.begin(), matches.end(),
                  [](const cv::DMatch& a, const cv::DMatch& b) { return a.distance < b.distance; });
        size_t keepN = std::max(static_cast<size_t>(relocMinInliers),
                                static_cast<size_t>(matches.size() * 0.8));
        if (keepN < matches.size()) matches.resize(keepN);

        std::vector<cv::Point2f> pts1, pts2;
        pts1.reserve(matches.size());
        pts2.reserve(matches.size());
        for (const auto& m : matches) {
            pts1.push_back(kf.keypoints[m.queryIdx].pt);
            pts2.push_back(currKp[m.trainIdx].pt);
        }

        std::vector<uchar> inlierMask;
        cv::Mat H = cv::estimateAffinePartial2D(pts1, pts2, inlierMask,
                                                 cv::RANSAC, cfg.ransacThreshold);
        if (H.empty()) continue;

        int inliers = cv::countNonZero(inlierMask);
        double inlierRatio = static_cast<double>(inliers) / static_cast<double>(matches.size());

        // Require both a minimum absolute count AND a minimum geometric consistency ratio.
        // Low overlap produces many outlier matches → low ratio even if absolute count passes.
        if (inliers > bestInliers && inliers >= relocMinInliers && inlierRatio >= 0.35) {
            bestInliers = inliers;
            bestOffset = cv::Point2d(H.at<double>(0, 2), H.at<double>(1, 2));
            bestKeyframeIdx = i;

            // Short-circuit if we found a very good match
            if (inliers > 30) break;
        }
    }

    if (bestKeyframeIdx < 0) return false;

    // Scale offset back to full resolution
    if (frameScale < 1.0) {
        bestOffset.x /= frameScale;
        bestOffset.y /= frameScale;
    }

    newPosition = keyframes_[bestKeyframeIdx].position + bestOffset;
    return true;
}

// ════════════════════════════════════════════════════════════════
// Loop Closure & Global Alignment
// ════════════════════════════════════════════════════════════════

bool StitcherPipeline::detectLoopClosure(const cv::Point2d& position) {
    PipelineConfig cfg;
    {
        std::lock_guard<std::mutex> lk(configMutex_);
        cfg = config_;
    }

    // Check if current position is near any earlier tile (not recent ones)
    int minGap = 10; // Must be at least 10 tiles apart for loop closure
    for (int i = 0; i < static_cast<int>(tilePositions_.size()) - minGap; ++i) {
        double dx = position.x - tilePositions_[i].x;
        double dy = position.y - tilePositions_[i].y;
        double dist = std::sqrt(dx * dx + dy * dy);

        if (dist < cfg.loopClosureRadius) {
            // Add pose constraint
            PoseConstraint constraint;
            constraint.fromIdx = i;
            constraint.toIdx = tileCount_ - 1;
            constraint.translation = cv::Point2d(dx, dy);
            constraint.weight = 1.0 / (1.0 + dist);
            poseConstraints_.push_back(constraint);
            return true;
        }
    }
    return false;
}

bool StitcherPipeline::runGlobalAlignment() {
    if (poseConstraints_.empty() || tilePositions_.size() < 3) return false;

    // Simple least-squares drift correction
    // Average the difference between expected and measured translations
    int n = static_cast<int>(tilePositions_.size());
    std::vector<cv::Point2d> corrections(n, {0, 0});

    for (const auto& c : poseConstraints_) {
        if (c.fromIdx >= n || c.toIdx >= n) continue;

        cv::Point2d actual = tilePositions_[c.toIdx] - tilePositions_[c.fromIdx];
        cv::Point2d error = c.translation - actual;

        // Distribute error evenly across the chain
        int chainLen = c.toIdx - c.fromIdx;
        if (chainLen <= 0) continue;

        for (int i = c.fromIdx + 1; i <= c.toIdx; ++i) {
            double alpha = static_cast<double>(i - c.fromIdx) / chainLen;
            corrections[i].x += error.x * alpha * c.weight;
            corrections[i].y += error.y * alpha * c.weight;
        }
    }

    // Apply corrections (weighted average if multiple constraints affect same tile)
    bool anyCorrected = false;
    for (int i = 1; i < n; ++i) {
        double mag = std::sqrt(corrections[i].x * corrections[i].x +
                               corrections[i].y * corrections[i].y);
        if (mag > 0.5) { // Only apply non-trivial corrections
            tilePositions_[i] += corrections[i] * 0.5; // Damped correction
            anyCorrected = true;
        }
    }

    // Update global position to latest corrected position
    if (anyCorrected && !tilePositions_.empty()) {
        globalPosition_ = tilePositions_.back();
    }

    return anyCorrected;
}

// ════════════════════════════════════════════════════════════════
// Exposure Compensation
// ════════════════════════════════════════════════════════════════

cv::Mat StitcherPipeline::compensateExposure(const cv::Mat& frame) {
    // Per-channel exposure compensation for better color consistency.
    // Instead of a single gray-level gain, we track and correct each channel
    // independently. This handles white balance shifts between frames
    // (common when microscope light is slightly uneven or warming up).

    // Sample center 50% of frame for more accurate mean (avoids dark FOV edges)
    cv::Rect centerROI(frame.cols / 4, frame.rows / 4, frame.cols / 2, frame.rows / 2);
    cv::Scalar frameMean = cv::mean(frame(centerROI));

    if (referenceBrightness_ < 0) {
        double meanBright = (frameMean[0] + frameMean[1] + frameMean[2]) / 3.0;
        // Skip frames that are nearly saturated (out-of-focus / no sample) —
        // they have no channel variation and would produce a bad reference.
        if (meanBright > 230.0) return frame;
        // Good frame: store as reference for future compensation
        referenceBrightness_ = meanBright;
        referenceMeanBGR_ = frameMean;
        return frame;
    }

    PipelineConfig cfg;
    {
        std::lock_guard<std::mutex> lk(configMutex_);
        cfg = config_;
    }

    // Check if exposure changed significantly (using luminance)
    double meanBright = (frameMean[0] + frameMean[1] + frameMean[2]) / 3.0;
    double diff = std::abs(meanBright - referenceBrightness_);

    // Always apply gentle per-channel correction (even below threshold)
    // This smoothly compensates for gradual illumination changes
    double gainB = (frameMean[0] > 5.0) ? referenceMeanBGR_[0] / frameMean[0] : 1.0;
    double gainG = (frameMean[1] > 5.0) ? referenceMeanBGR_[1] / frameMean[1] : 1.0;
    double gainR = (frameMean[2] > 5.0) ? referenceMeanBGR_[2] / frameMean[2] : 1.0;

    // Clamp gains to prevent extreme corrections
    gainB = std::clamp(gainB, 0.7, 1.4);
    gainG = std::clamp(gainG, 0.7, 1.4);
    gainR = std::clamp(gainR, 0.7, 1.4);

    // Smooth gain transitions using exponential moving average
    double alpha = (diff > cfg.exposureChangeThreshold) ? cfg.exposureAlpha : 0.1;
    exposureGainBGR_[0] = exposureGainBGR_[0] * (1.0 - alpha) + gainB * alpha;
    exposureGainBGR_[1] = exposureGainBGR_[1] * (1.0 - alpha) + gainG * alpha;
    exposureGainBGR_[2] = exposureGainBGR_[2] * (1.0 - alpha) + gainR * alpha;

    // Check if any channel needs correction
    bool needsCorrection = false;
    for (int c = 0; c < 3; ++c) {
        if (std::abs(exposureGainBGR_[c] - 1.0) > 0.02) {
            needsCorrection = true;
            break;
        }
    }

    if (!needsCorrection) return frame;

    // Apply per-channel gain using split/merge (vectorized by OpenCV)
    std::vector<cv::Mat> channels(3);
    cv::split(frame, channels);
    channels[0].convertTo(channels[0], -1, exposureGainBGR_[0], 0);
    channels[1].convertTo(channels[1], -1, exposureGainBGR_[1], 0);
    channels[2].convertTo(channels[2], -1, exposureGainBGR_[2], 0);

    cv::Mat compensated;
    cv::merge(channels, compensated);
    return compensated;
}

void StitcherPipeline::updateExposureReference(const cv::Mat& frame) {
    cv::Mat gray;
    cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
    referenceBrightness_ = cv::mean(gray)[0];
}

} // namespace wsi
