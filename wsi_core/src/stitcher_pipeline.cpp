#include "stitcher_pipeline.h"
#include "camera_acquisition.h"

#include <opencv2/imgproc.hpp>
#include <opencv2/features2d.hpp>
#include <opencv2/calib3d.hpp>
#include <cmath>
#include <climits>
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

void StitcherPipeline::resetTracking() {
    // Resets position tracking and phase correlation state without touching the pyramid.
    // Safe to call while pipeline is running (stitcher thread reads these atomically via
    // hasFirstFrame_ + mutex-protected config, all other fields are stitcher-thread-only).
    lastFrame_ = cv::Mat();
    globalPosition_ = {0, 0};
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
    // NOTE: snapOccupied_ is INTENTIONALLY NOT cleared!
    // This preserves occupancy history so backward scans don't re-capture
    // tiles from the previous scan region. Users can manually clear it if needed.
    // snapOccupied_.clear();
    blurSkipped_.clear();  // Clear blur-skipped cells for new scan
    cellBlurScores_.clear();  // Clear blur score tracking for new scan
    smoothVelocity_ = {0, 0};
    // Note: tileCount_ is intentionally NOT reset — pyramid tiles remain valid.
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
    snapOccupied_.clear();
    blurSkipped_.clear();
    cellBlurScores_.clear();
    smoothVelocity_ = {0, 0};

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
    uint64_t lastSeenFrameCount = camera_->getFrameCount();

    while (!stopRequested_.load(std::memory_order_acquire)) {
        uint64_t currentFrameCount = camera_->getFrameCount();
        if (currentFrameCount > 0 && currentFrameCount == lastSeenFrameCount) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }

        Frame* slot = ringBuffer_.tryBeginWrite();
        if (!slot) {
            // Buffer full - stitcher is behind. Skip oldest frame instead of blocking.
            ringBuffer_.readNewest();
            ringBuffer_.endRead();
            slot = ringBuffer_.tryBeginWrite();
            if (!slot) continue;
        }

        int64_t ts = 0;
        bool ok = camera_->grabFrame(slot->image, ts);
        if (!ok) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }

        lastSeenFrameCount = currentFrameCount;
        slot->timestamp = ts;
        slot->sequence = captureFrameCount_++;
        ringBuffer_.endWrite();

        PipelineConfig cfg;
        {
            std::lock_guard<std::mutex> lk(configMutex_);
            cfg = config_;
        }
        // At 34fps camera → 29ms per frame. Minimal throttle to avoid stalls.
        if (cfg.captureIntervalMs > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(std::max(1, cfg.captureIntervalMs / 2)));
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

        bool isStitching = stitchingEnabled_.load(std::memory_order_acquire);
        ringBuffer_.endRead();
        ++stitchFrameCount_;

        ProcessResult result;

        // ── PREVIEW MODE: Skip phase correlation entirely for speed ──────────
        if (!isStitching) {
            // Only emit live frame, skip all processing
            auto nowLive = std::chrono::steady_clock::now();
            double sinceLastLive = std::chrono::duration<double, std::milli>(nowLive - lastLiveEmit_).count();
            if (sinceLastLive >= 67.0) {  // 15 FPS
                cv::Mat displayFrame;
                int maxDim = std::max(frame->image.cols, frame->image.rows);
                if (maxDim > 512) {
                    double s = 512.0 / maxDim;
                    cv::resize(frame->image, displayFrame, cv::Size(), s, s, cv::INTER_AREA);
                } else {
                    displayFrame = frame->image.clone();
                }
                static constexpr int CANVAS_OFFSET = 50000;
                double liveX = globalPosition_.x + CANVAS_OFFSET;
                double liveY = globalPosition_.y + CANVAS_OFFSET;
                emit liveFrameReady(displayFrame, liveX, liveY, frame->image.cols, frame->image.rows, 0.0);
                lastLiveEmit_ = nowLive;
            }
        } else {
            // ── STITCHING MODE: Full processing ──────────────────────────────
            cv::Mat rawFrame = frame->image.clone();
            cv::Mat preprocessed = preprocessFrame(rawFrame);
            cv::Mat processedFrame = postProcessFrame(preprocessed);
            result = processFrame(processedFrame, /*alreadyPreprocessed=*/true);

            // Emit live frame for stitching mode (throttled to 15 FPS)
            auto nowLive = std::chrono::steady_clock::now();
            double sinceLastLive = std::chrono::duration<double, std::milli>(nowLive - lastLiveEmit_).count();
            if (sinceLastLive >= 67.0) {
                cv::Mat displayFrame;
                int maxDim = std::max(processedFrame.cols, processedFrame.rows);
                if (maxDim > 512) {
                    double s = 512.0 / maxDim;
                    cv::resize(processedFrame, displayFrame, cv::Size(), s, s, cv::INTER_AREA);
                } else {
                    displayFrame = processedFrame.clone();
                }
                static constexpr int CANVAS_OFFSET = 50000;
                double liveX = globalPosition_.x + CANVAS_OFFSET;
                double liveY = globalPosition_.y + CANVAS_OFFSET;
                emit liveFrameReady(displayFrame, liveX, liveY, processedFrame.cols, processedFrame.rows, result.blurScore);
                lastLiveEmit_ = nowLive;
            }
        }

        // Compute timing
        auto t1 = std::chrono::steady_clock::now();
        double processMs = std::chrono::duration<double, std::milli>(t1 - t0).count();

        // Live frame emission handled in preview/stitching branches above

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
            {
                int maxCells = (config_.gridRows > 0 && config_.gridCols > 0)
                    ? config_.gridRows * config_.gridCols
                    : INT_MAX;
                status.tileCount = std::min((int)snapOccupied_.size(), maxCells);
            }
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

    PipelineConfig cfg;
    {
        std::lock_guard<std::mutex> lk(configMutex_);
        cfg = config_;
    }

    cv::Mat frame = alreadyPreprocessed ? input : preprocessFrame(input);
    cv::Mat gray;
    cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
    result.blurScore = computeBlurScore(gray);

    // 1. First frame initialization
    if (!hasFirstFrame_) {
        correlator_.setReference(gray);
        lastFrame_ = gray;
        hasFirstFrame_ = true;
        lastMovement_ = 0.0;
        stillFrameCount_ = 0;
        lastGoodPosition_ = globalPosition_;  // Store first clear frame position

        if (stitchingEnabled_.load(std::memory_order_acquire)) {
            // Only insert first frame if not too blurry
            if (result.blurScore >= cfg.blurThreshold) {
                cv::Mat enhanced;
                frame.convertTo(enhanced, -1, 1.04, -5);
                enhanced = sharpenForScan(enhanced);
                insertTile(enhanced, globalPosition_, result.blurScore);
                result.captured = true;
                lastGoodPosition_ = globalPosition_;

                // Mark ALL grid cells covered by this frame as occupied
                {
                    double cw = (cfg.gridCols > 0)
                        ? frame.cols / static_cast<double>(cfg.gridCols)
                        : frame.cols * (1.0 - cfg.gridOverlap);
                    double ch = (cfg.gridRows > 0)
                        ? frame.rows / static_cast<double>(cfg.gridRows)
                        : frame.rows * (1.0 - cfg.gridOverlap);
                    if (cw < 1.0) cw = frame.cols;
                    if (ch < 1.0) ch = frame.rows;
                    double hw = frame.cols / 2.0, hh = frame.rows / 2.0;
                    long c0 = static_cast<long>(std::ceil((globalPosition_.x - hw) / cw));
                    long c1 = static_cast<long>(std::floor((globalPosition_.x + hw - 1e-9) / cw));
                    long r0 = static_cast<long>(std::ceil((globalPosition_.y - hh) / ch));
                    long r1 = static_cast<long>(std::floor((globalPosition_.y + hh - 1e-9) / ch));
                    for (long r = r0; r <= r1; r++)
                        for (long c = c0; c <= c1; c++)
                            snapOccupied_.insert(encodeSnapCell(c, r));
                }
            } else {
                result.tooBlurry = true;
            }
        }
        return result;
    }

    // 2. Blur check — skip blurry frames to prevent misalignment
    // Nếu frame quá mờ: bỏ qua không chèn tile, dùng last good position thay thế
    if (result.blurScore < cfg.blurThreshold) {
        result.tooBlurry = true;
        correlator_.setReference(gray);  // Update reference để track tiếp, nhưng không insert tile
        lastFrame_ = gray;
        stillFrameCount_ = 0;
        // Giữ globalPosition_ không đổi (tiếp tục từ vị trí tốt lần cuối)
        return result;
    }

    // 3. Phase correlation: compute Δx, Δy in pixels
    cv::Point2d offset;
    double confidence = 0.0;
    bool phaseOk = tryPhaseCorrelation(gray, offset, confidence);
    result.phaseConfidence = confidence;

    // Movement magnitude in pixels (needed for adaptive confidence gate)
    double movement = std::sqrt(offset.x * offset.x + offset.y * offset.y);
    result.movement = movement;
    lastMovement_ = movement;

    // Adaptive confidence threshold:
    // Fast movement (>50px): tolerate low confidence (0.06)
    // Slow movement (<10px): require higher confidence (0.12)
    // Prevents insertion on uncertain position when moving slowly
    double confThreshold = (movement > 50.0) ? 0.06 : 0.12;
    if (!phaseOk || confidence < confThreshold) {
        // Tracking lost — reset reference and accumulate still frames
        correlator_.setReference(gray);
        lastFrame_ = gray;
        result.trackingLost = true;
        lastMovement_ = 0.0;
        stillFrameCount_++;
        if (stillFrameCount_ < 5) {
            result.matchFailed = true;
        }
        return result;
    }

    // Sanity check: reject unreasonably large offsets (phase wrap-around detection)
    // If offset > 300px, likely DFT aliasing — reset reference instead
    if (movement > 300.0) {
        correlator_.setReference(gray);
        lastFrame_ = gray;
        stillFrameCount_ = 0;
        result.tooMuchMovement = true;
        return result;
    }

    // 3. Detect "still frame" — if shift < 0.3px for 15 consecutive frames, skip insertion
    // Lowered threshold (1.5 → 0.3px) to allow more frequent captures during fast scanning
    constexpr double kStillThreshold = 0.3;
    constexpr int kStillFrameLimit = 15;

    if (movement < kStillThreshold) {
        stillFrameCount_++;
        if (stillFrameCount_ >= kStillFrameLimit) {
            // Stage stopped moving — skip tile insertion
            correlator_.setReference(gray);
            lastFrame_ = gray;
            result.notEnoughMovement = true;
            return result;
        }
    } else {
        stillFrameCount_ = 0;
    }

    // 4. Axis-dominance suppression — suppress minor-axis noise during single-axis scans
    // Track accumulated velocity direction to detect scan direction robustly
    // Update velocity EMA to track average movement direction
    constexpr double kVelAlpha = 0.3;
    smoothVelocity_.x = kVelAlpha * offset.x + (1.0 - kVelAlpha) * smoothVelocity_.x;
    smoothVelocity_.y = kVelAlpha * offset.y + (1.0 - kVelAlpha) * smoothVelocity_.y;

    {
        double velX = std::abs(smoothVelocity_.x);
        double velY = std::abs(smoothVelocity_.y);
        double offX = std::abs(offset.x);
        double offY = std::abs(offset.y);

        // Suppress cross-axis movement when dominant axis is clear
        // Horizontal scan: velX > 2x velY → suppress Y completely
        if (velX > 2.0 * velY && velX > 20.0) {
            offset.y = 0.0;
        }
        // Vertical scan: velY > 2x velX → suppress X completely
        else if (velY > 2.0 * velX && velY > 20.0) {
            offset.x = 0.0;
        }
        // Alternative: suppress tiny cross-axis (< 15px) regardless of direction
        else if (offX > offY * 1.5 && offY < 15.0) {
            offset.y = 0.0;
        } else if (offY > offX * 1.5 && offX < 15.0) {
            offset.x = 0.0;
        }
    }

    // 5. Accumulate position (axis-dominance already applied above)
    globalPosition_.x += offset.x;
    globalPosition_.y += offset.y;

    // 5. Map to grid — cell size = 1 camera frame / (gridCols × gridRows).
    // This makes 1 frame cover exactly gridCols × gridRows cells so that
    // tileCount reaches gridRows*gridCols (e.g. 21) after the first full capture.
    double cellW = (cfg.gridCols > 0)
        ? frame.cols / static_cast<double>(cfg.gridCols)
        : frame.cols * (1.0 - cfg.gridOverlap);
    double cellH = (cfg.gridRows > 0)
        ? frame.rows / static_cast<double>(cfg.gridRows)
        : frame.rows * (1.0 - cfg.gridOverlap);
    if (cellW < 1.0) cellW = frame.cols;
    if (cellH < 1.0) cellH = frame.rows;

    // Range of grid cells whose CENTER falls within this frame
    double halfW = frame.cols / 2.0;
    double halfH = frame.rows / 2.0;
    long cMin = static_cast<long>(std::ceil((globalPosition_.x - halfW) / cellW));
    long cMax = static_cast<long>(std::floor((globalPosition_.x + halfW - 1e-9) / cellW));
    long rMin = static_cast<long>(std::ceil((globalPosition_.y - halfH) / cellH));
    long rMax = static_cast<long>(std::floor((globalPosition_.y + halfH - 1e-9) / cellH));

    // 6. Occupancy check: skip only when ALL cells this frame covers are already captured
    if (stitchingEnabled_.load(std::memory_order_acquire)) {
        bool allOccupied = true;
        for (long r = rMin; r <= rMax && allOccupied; r++)
            for (long c = cMin; c <= cMax && allOccupied; c++)
                if (!snapOccupied_.count(encodeSnapCell(c, r)))
                    allOccupied = false;
        if (allOccupied) {
            correlator_.setReference(gray);
            lastFrame_ = gray;
            stillFrameCount_ = 0;
            result.notEnoughMovement = true;
            return result;
        }
    }

    // 6b. Velocity gate: skip capture when moving too fast (motion blur prevention)
    // Cell stays unoccupied so next slower pass can capture it cleanly
    if (movement > cfg.maxCaptureSpeed) {
        correlator_.setReference(gray);
        lastFrame_ = gray;
        stillFrameCount_ = 0;
        result.notEnoughMovement = true;
        return result;
    }

    // 7. Confidence gate: require minimum confidence
    if (confidence < 0.10) {
        correlator_.setReference(gray);
        lastFrame_ = gray;
        stillFrameCount_ = 0;
        result.featurelessArea = true;
        return result;
    }

    // 8. Insert tile (first time only, no re-insertion in same cell)
    if (stitchingEnabled_.load(std::memory_order_acquire)) {
        bool isClearFrame = (result.blurScore >= cfg.blurThreshold);

        if (isClearFrame) {
            // Clear frame: insert
            cv::Mat enhanced;
            frame.convertTo(enhanced, -1, 1.04, -5);
            enhanced = sharpenForScan(enhanced);
            insertTile(enhanced, globalPosition_, result.blurScore);
            result.captured = true;
            lastGoodPosition_ = globalPosition_;

            // Mark ALL grid cells covered by this frame as occupied
            for (long r = rMin; r <= rMax; r++)
                for (long c = cMin; c <= cMax; c++)
                    snapOccupied_.insert(encodeSnapCell(c, r));
        } else {
            // Blurry frame: insert anyway to maintain continuity
            // Better to insert blurry than skip and create gaps
            cv::Mat enhanced;
            frame.convertTo(enhanced, -1, 1.04, -5);
            enhanced = sharpenForScan(enhanced);
            insertTile(enhanced, globalPosition_, result.blurScore);
            result.captured = true;

            // Mark ALL grid cells covered by this frame as occupied
            for (long r = rMin; r <= rMax; r++)
                for (long c = cMin; c <= cMax; c++)
                    snapOccupied_.insert(encodeSnapCell(c, r));
        }
    }

    // 9. Update reference for next frame
    correlator_.setReferenceWithOriginal(gray);
    lastFrame_ = gray;
    stillFrameCount_ = 0;

    return result;
}

// ════════════════════════════════════════════════════════════════
// Preprocessing
// ════════════════════════════════════════════════════════════════

cv::Mat StitcherPipeline::preprocessFrame(const cv::Mat& raw) {
    cv::Mat frame = raw;

    PipelineConfig cfg;
    {
        std::lock_guard<std::mutex> lk(configMutex_);
        cfg = config_;
    }

    // Skip expensive preprocessing in preview mode (when not stitching)
    bool isStitching = stitchingEnabled_.load(std::memory_order_acquire);

    // Flat-field correction — expensive on 4K, skip in preview
    if (isStitching && cfg.enableFlatField && hasFlatField_) {
        frame = flatField_.apply(frame);
    }

    // Exposure compensation — fast, keep for color consistency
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

    // Skip expensive post-processing in preview mode and when adjustments are zero
    bool isStitching = stitchingEnabled_.load(std::memory_order_acquire);
    if (!isStitching || (std::abs(cfg.brightness) < 1.0 &&
                         std::abs(cfg.contrast)   < 1.0 &&
                         std::abs(cfg.saturation) < 1.0))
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

    // Use coarse-to-fine when a full-resolution original reference is available.
    // This catches sub-pixel drift that single-pass DFT misses: coarse pass
    // gives integer-pixel position, fine pass at full resolution corrects the
    // residual to < 0.5px. On frames without an original reference stored
    // (blurry or tracking-reset frames), fall back to single-pass.
    RegistrationResult reg = correlator_.hasOriginalReference()
        ? correlator_.estimateCoarseToFineFromReference(current)
        : correlator_.estimateFromReference(current);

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
                                              double& confidence,
                                              bool strictMode) {
    PipelineConfig cfg;
    {
        std::lock_guard<std::mutex> lk(configMutex_);
        cfg = config_;
    }

    // Step 1: Always try phase correlation first (fast, ~15-25ms)
    cv::Point2d phaseOffset;
    double phaseConf = 0;
    bool phaseOk = tryPhaseCorrelation(frame, phaseOffset, phaseConf);

    // Step 2: Trust phase correlation directly only when confidence is high enough.
    // strictMode (low-texture regions, blurScore < 200): accept 0.15+ —
    // relaxed to capture partial cells even with lower confidence.
    // Normal mode: accept 0.10+ confidence for better coverage.
    const double phaseOnlyThreshold = strictMode ? 0.15 : 0.10;

    if (phaseOk && phaseConf > phaseOnlyThreshold) {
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

        // In strict mode (low texture), require tighter agreement (20px vs 15px)
        // because both methods are less reliable and a 15px diff might be noise.
        const double agreeThreshold = strictMode ? 20.0 : 15.0;

        if (disagreement < agreeThreshold) {
            // They agree — weighted average favoring the method with more certainty
            double phaseW = phaseConf;
            double orbW = std::min(1.0, orbMatches / 30.0);
            double totalW = phaseW + orbW;
            offset.x = (phaseOffset.x * phaseW + orbOffset.x * orbW) / totalW;
            offset.y = (phaseOffset.y * phaseW + orbOffset.y * orbW) / totalW;
            confidence = std::min(1.0, (phaseConf + orbW) / 2.0);
        } else if (disagreement > agreeThreshold * 5.0) {
            // Very large disagreement (>100px in strict mode, >75px normal) —
            // both estimates are unreliable on this frame (e.g. ORB matched wrong
            // row on sparse IHC slide). Trusting either would cause a large jump.
            // Return false so the caller triggers tracking-loss handling instead.
            return false;
        } else {
            // Moderate disagreement — prefer phase correlation (translation-only,
            // less prone to false row-to-row matching on sparse slides) over ORB.
            double orbConf = std::min(1.0, orbMatches / 25.0);
            if (phaseOk && phaseConf > 0.15) {
                offset = phaseOffset;
                confidence = phaseConf * 0.8;
            } else if (orbConf > phaseConf) {
                offset = orbOffset;
                confidence = orbConf * 0.8;
            } else {
                return false;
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
// Feather Mask for Smooth Blending
// ════════════════════════════════════════════════════════════════

static cv::Mat CreateFeatherMask(int w, int h, int overlapPx) {
    cv::Mat mask(h, w, CV_32F, cv::Scalar(1.0f));

    // Fade-in left edge
    for (int x = 0; x < overlapPx; x++) {
        float alpha = static_cast<float>(x) / overlapPx;
        mask.col(x) *= alpha;
    }

    // Fade-out right edge
    for (int x = 0; x < overlapPx; x++) {
        float alpha = static_cast<float>(x) / overlapPx;
        mask.col(w - 1 - x) *= alpha;
    }

    // TODO: Also fade Y edges if vertical overlap exists
    // for (int y = 0; y < overlapPx; y++) {
    //     float alpha = static_cast<float>(y) / overlapPx;
    //     mask.row(y) *= alpha;
    //     mask.row(h - 1 - y) *= alpha;
    // }

    return mask;
}

// ════════════════════════════════════════════════════════════════
// Tile Insertion
// ════════════════════════════════════════════════════════════════

void StitcherPipeline::insertTile(const cv::Mat& frame, const cv::Point2d& position, double blurScore) {
    // Canvas offset: map world position to pyramid coordinates
    // Pyramid uses non-negative coordinates internally
    static constexpr int CANVAS_OFFSET = 50000;
    int px = static_cast<int>(std::round(position.x)) + CANVAS_OFFSET;
    int py = static_cast<int>(std::round(position.y)) + CANVAS_OFFSET;

    // NOTE: Frame-level exposure compensation is already done in preprocessFrame()
    // via compensateExposure() which uses per-channel EMA gains. No additional
    // gain correction needed here — doing it per-tile caused bright/dark squares.

    // TODO: Apply feather mask for smooth blending at tile seams
    // Calculate overlap pixels from config:
    //   overlapPx = frame.cols * cfg.gridOverlap
    // Apply mask to reduce edge brightness artifacts:
    //   cv::Mat mask = CreateFeatherMask(frame.cols, frame.rows, overlapPx);
    //   cv::Mat masked = frame.clone();
    //   for (int c = 0; c < 3; c++) {
    //       cv::Mat channel;
    //       cv::extractChannel(masked, channel, c);
    //       channel = channel.mul(mask);
    //       cv::insertChannel(channel, masked, c);
    //   }
    //   pyramid_->insertImage(masked, px, py, blurScore);

    std::vector<TileCoord> modified = pyramid_->insertImage(frame, px, py, blurScore);

    tileCount_++;
    tilePositions_.push_back(position);

    // Emit tile insertion event
    TileInsertedEvent event;
    event.modifiedTiles = std::move(modified);
    event.worldPosition = position;
    emit tilesInserted(event);
}

// ════════════════════════════════════════════════════════════════
// Grid Scan: One-Shot Capture
// ════════════════════════════════════════════════════════════════

void StitcherPipeline::captureFrameAt(const cv::Point2d& worldPos, double /*cellW*/, double /*cellH*/) {
    if (!camera_) return;

    // Use getCurrentFrame() (thread-safe cached read) to avoid racing with
    // captureLoop which continuously calls grabFrame() in a separate thread.
    cv::Mat raw = camera_->getCurrentFrame();
    if (raw.empty()) return;

    // Full preprocessing pipeline: flat-field, FOV crop, sharpening, post-process
    cv::Mat processed = preprocessFrame(raw);
    if (processed.empty()) return;

    // Compute blur score for quality tracking in TilePyramid
    cv::Mat gray;
    cv::cvtColor(processed, gray, cv::COLOR_BGR2GRAY);
    double blurScore = computeBlurScore(gray);

    // Insert at the exact world position — no phase correlation needed
    insertTile(processed, worldPos, blurScore);

    // Emit status immediately so the UI tile count updates without waiting
    // for the next periodic statusUpdated emission from stitcherLoop (~10 Hz).
    PipelineStatus snap;
    {
        std::lock_guard<std::mutex> lk(statusMutex_);
        snap = lastStatus_;
        snap.tileCount = tileCount_;
    }
    emit statusUpdated(snap);
}

// ════════════════════════════════════════════════════════════════
// Canvas-Anchor Position Correction
// ════════════════════════════════════════════════════════════════

bool StitcherPipeline::tryCanvasAnchor(const cv::Mat& gray, cv::Point2d& correction) {
    static constexpr int   CANVAS_OFFSET  = 50000;
    // MIN_COVERAGE: minimum tile-existence fraction at the ESTIMATED position.
    //
    // History:  0.45 (original) caused noise drift — anchor fired every frame
    //           during forward scanning and applied small wrong corrections.
    //           0.80 (later)    fixed the noise but broke return-to-area:
    //           a drift of ~400 px pushes the estimated position far enough that
    //           coverage at the drifted estimate drops below 0.80, so the anchor
    //           never fires when the user comes back after a long detour.
    //
    // Current:  0.50 allows the anchor to fire for drifts up to ~50 % of the
    //           frame width (≈ 1000 px on a 2048-wide camera).  The old noise
    //           problem is suppressed by raising MIN_CORRECTION and MIN_CONF below.
    static constexpr float MIN_COVERAGE   = 0.50f;
    // MIN_CORRECTION: raised 10→40→50 px.
    // At 10 px, backward corrections of 10–40 px from leading-edge phase
    // correlation were being applied during every forward-scan frame, pulling
    // globalPosition_ backward and causing the same camera frame to be inserted
    // at two nearby canvas positions ("double tile" / duplicate artifact).
    // Raised to 50 px for slow movement scans: grid-snap eliminates drift,
    // so only large corrections (>50px) from actual misalignment matter.
    static constexpr double MIN_CORRECTION = 50.0;
    // MIN_CONF: raised 0.55→0.70.
    // 0.55 was too low for sparse IHC / cytology slides: the phase correlator
    // regularly returned wrong offsets with confidence 0.55–0.65 on mostly-white
    // backgrounds, causing backward position corrections every frame.  0.70
    // requires a stronger DFT peak and reliably filters these false corrections.
    static constexpr double MIN_CONF      = 0.70;
    static constexpr double MAX_CORR      = 400.0;
    static constexpr int   CORR_SIZE      = 512;

    int estX = static_cast<int>(std::round(globalPosition_.x)) + CANVAS_OFFSET;
    int estY = static_cast<int>(std::round(globalPosition_.y)) + CANVAS_OFFSET;

    float coverage = pyramid_->getContentFraction(estX, estY, gray.cols, gray.rows);
    if (coverage < MIN_COVERAGE) return false;

    cv::Mat canvasRegion = pyramid_->getCanvasRegion(estX, estY, gray.cols, gray.rows);
    if (canvasRegion.empty()) return false;

    cv::Mat canvasGray;
    cv::cvtColor(canvasRegion, canvasGray, cv::COLOR_BGR2GRAY);

    cv::Mat contentMask;
    cv::threshold(canvasGray, contentMask, 8, 255, cv::THRESH_BINARY);
    double actualCoverage = static_cast<double>(cv::countNonZero(contentMask))
                          / static_cast<double>(canvasGray.rows * canvasGray.cols);
    if (actualCoverage < 0.50) return false;  // consistent with MIN_COVERAGE above

    double canvasMean = cv::mean(canvasGray, contentMask)[0];
    canvasGray.setTo(cv::Scalar(static_cast<uchar>(canvasMean)), ~contentMask);

    cv::Mat canvasSmall, frameSmall;
    cv::resize(canvasGray, canvasSmall, cv::Size(CORR_SIZE, CORR_SIZE), 0, 0, cv::INTER_AREA);
    cv::resize(gray,       frameSmall,  cv::Size(CORR_SIZE, CORR_SIZE), 0, 0, cv::INTER_AREA);

    cv::Mat smallMask;
    cv::resize(contentMask, smallMask, cv::Size(CORR_SIZE, CORR_SIZE), 0, 0, cv::INTER_NEAREST);
    cv::normalize(canvasSmall, canvasSmall, 0, 255, cv::NORM_MINMAX, -1, smallMask);
    cv::normalize(frameSmall,  frameSmall,  0, 255, cv::NORM_MINMAX);

    // CLAHE on both images before phase correlation.
    // Without CLAHE, sparse cytology slides (mostly white background) produce
    // a near-flat signal → cross-power spectrum has no dominant peak → confidence
    // stays below MIN_CONF even when the camera is directly over a matching tile.
    // CLAHE amplifies local contrast (cell edges, stain gradients) in both images
    // identically, giving the phase correlator enough texture to find a reliable peak.
    {
        auto clahe = cv::createCLAHE(2.0, cv::Size(8, 8));
        clahe->apply(canvasSmall, canvasSmall);
        clahe->apply(frameSmall,  frameSmall);
    }

    cv::Mat canvasF, frameF;
    canvasSmall.convertTo(canvasF, CV_64F);
    frameSmall.convertTo(frameF,  CV_64F);

    if (canvasAnchorHann_.empty() ||
        canvasAnchorHann_.rows != CORR_SIZE || canvasAnchorHann_.cols != CORR_SIZE) {
        cv::createHanningWindow(canvasAnchorHann_, cv::Size(CORR_SIZE, CORR_SIZE), CV_64F);
    }

    double conf = 0.0;
    cv::Point2d rawOffset = cv::phaseCorrelate(canvasF, frameF, canvasAnchorHann_, &conf);

    if (conf < MIN_CONF) return false;

    correction.x = rawOffset.x * (static_cast<double>(gray.cols) / CORR_SIZE);
    correction.y = rawOffset.y * (static_cast<double>(gray.rows) / CORR_SIZE);

    double corrMag = std::hypot(correction.x, correction.y);

    // Ignore tiny corrections — noise from phase-correlating nearly-identical frames.
    if (corrMag < MIN_CORRECTION) return false;

    // Large corrections require higher confidence to avoid false jumps.
    if (corrMag > 100.0 && conf < 0.60) return false;

    if (corrMag > MAX_CORR) return false;

    return true;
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
    // Per-channel white-balance / exposure correction.
    //
    // Root cause of "2 màu khác nhau" (two-tone stitch):
    //   The old code used an EMA on the APPLIED gains with alpha=0.05 for large
    //   brightness differences.  When the camera auto-exposure brightened (e.g.
    //   moving to a sparse area), the needed gain dropped to ≈0.70 but the EMA
    //   barely moved: new_gain = old*(0.95) + 0.70*(0.05) ≈ 0.985.  Tiles on the
    //   right half of the scan were almost uncorrected → visible colour seam.
    //
    // Fix: apply the INSTANTANEOUS per-channel gain directly (no EMA on the
    // applied correction).  The reference mean is updated very slowly (α=0.02)
    // only from frames close to the reference, so it tracks genuine lamp drift
    // (warm-up over minutes) without chasing rapid slide-content variation.

    // Sample center 50% to avoid dark FOV edges.
    cv::Rect centerROI(frame.cols / 4, frame.rows / 4, frame.cols / 2, frame.rows / 2);
    cv::Scalar frameMean = cv::mean(frame(centerROI));
    double meanBright = (frameMean[0] + frameMean[1] + frameMean[2]) / 3.0;

    // First tissue frame: lock the reference (skip near-black or saturated frames).
    if (referenceBrightness_ < 0) {
        if (meanBright > 220.0 || meanBright < 20.0) return frame;
        referenceBrightness_ = meanBright;
        referenceMeanBGR_    = frameMean;
        exposureGainBGR_[0] = exposureGainBGR_[1] = exposureGainBGR_[2] = 1.0;
        return frame;
    }

    PipelineConfig cfg;
    { std::lock_guard<std::mutex> lk(configMutex_); cfg = config_; }

    // ── Instantaneous per-channel gain ──────────────────────────────────────
    // Gain = reference_mean / current_mean.  Applied directly — no EMA lag.
    double gainB = (frameMean[0] > 5.0) ? referenceMeanBGR_[0] / frameMean[0] : 1.0;
    double gainG = (frameMean[1] > 5.0) ? referenceMeanBGR_[1] / frameMean[1] : 1.0;
    double gainR = (frameMean[2] > 5.0) ? referenceMeanBGR_[2] / frameMean[2] : 1.0;

    // Clamp to ±33% — prevents extreme darkening of pure-background frames
    // and brightening of off-slide (very dark) frames.
    gainB = std::clamp(gainB, 0.75, 1.33);
    gainG = std::clamp(gainG, 0.75, 1.33);
    gainR = std::clamp(gainR, 0.75, 1.33);

    // ── Slow reference drift-tracking ───────────────────────────────────────
    // Update the reference only from frames whose brightness is within the
    // "normal scanning" range (similar to the reference).  This lets the
    // reference follow gradual lamp warm-up (tens of seconds) without being
    // pulled by rapid content changes (tissue ↔ background transitions).
    double diff = std::abs(meanBright - referenceBrightness_);
    if (diff < cfg.exposureChangeThreshold) {
        constexpr double kDriftAlpha = 0.03;  // Increased: ≈ 33-frame time constant (faster reference tracking)
        referenceMeanBGR_[0] = referenceMeanBGR_[0]*(1-kDriftAlpha) + frameMean[0]*kDriftAlpha;
        referenceMeanBGR_[1] = referenceMeanBGR_[1]*(1-kDriftAlpha) + frameMean[1]*kDriftAlpha;
        referenceMeanBGR_[2] = referenceMeanBGR_[2]*(1-kDriftAlpha) + frameMean[2]*kDriftAlpha;
        referenceBrightness_ = (referenceMeanBGR_[0]+referenceMeanBGR_[1]+referenceMeanBGR_[2])/3.0;
    }

    // Skip if correction is negligible.
    if (std::abs(gainB-1.0) < 0.02 && std::abs(gainG-1.0) < 0.02 && std::abs(gainR-1.0) < 0.02)
        return frame;

    // Apply per-channel gain.
    std::vector<cv::Mat> channels(3);
    cv::split(frame, channels);
    channels[0].convertTo(channels[0], -1, gainB, 0);
    channels[1].convertTo(channels[1], -1, gainG, 0);
    channels[2].convertTo(channels[2], -1, gainR, 0);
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
