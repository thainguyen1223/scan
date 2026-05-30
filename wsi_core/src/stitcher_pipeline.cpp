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
    snapOccupied_.clear();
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
            frame.convertTo(enhanced, -1, 1.04, -5);  // Same as all other tiles — no seam from first tile
            enhanced = sharpenForScan(enhanced);
            insertTile(enhanced, globalPosition_, result.blurScore);
            storeKeyframe(gray, globalPosition_);
            result.captured = true;
            // Register grid-snap occupancy for the first cell (always col=0, row=0)
            if (cfg.enableGridSnap) {
                snapOccupied_.insert(encodeSnapCell(0, 0));
            }
        }
        return result;
    }

    // 4 + 5. Hybrid registration: phase correlation + ORB cross-verification.
    //
    // Previously: phase correlation ran alone; ORB only fired when phase FAILED.
    // Problem:    phase correlation can return a plausible-looking but WRONG offset
    //             with confidence just above the threshold (0.15–0.25), especially
    //             on sparse IHC images (mostly white background).  That wrong offset
    //             was accepted and accumulated into a visible drift/step in the stitch.
    //
    // Fix:        always use tryHybridRegistration() which internally:
    //               a) runs phase correlation
    //               b) if phase confidence < 0.30 → also runs ORB
    //               c) if both agree (< 15px diff): use weighted average (most accurate)
    //               d) if they disagree: prefer ORB (rotation-invariant, more robust
    //                  on sparse staining images)
    //             ORB only fires on uncertain frames, so the extra cost is minimal.
    cv::Point2d offset;
    double confidence = 0.0;
    bool translationFound = false;

    if (cfg.enableORBFallback) {
        // Low-texture detection: blurScore < 200 means sparse staining / mostly white frame.
        // Phase correlation is unreliable here (false peaks on blank background).
        // strictMode forces ORB to always verify the phase result.
        bool lowTexture = (result.blurScore > 0.0 && result.blurScore < 200.0);

        bool hybridOk = tryHybridRegistration(gray, offset, confidence, lowTexture);
        result.phaseConfidence = confidence;
        if (hybridOk) {
            translationFound = true;
            result.movement = std::sqrt(offset.x * offset.x + offset.y * offset.y);
        } else {
            result.featurelessArea = true;
        }
    } else {
        // Phase only (ORB disabled in config)
        bool phaseOk = tryPhaseCorrelation(gray, offset, confidence);
        result.phaseConfidence = confidence;
        if (phaseOk) {
            translationFound = true;
            result.movement = std::sqrt(offset.x * offset.x + offset.y * offset.y);
        } else {
            result.featurelessArea = true;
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

        // Soft tracking reset — applies in BOTH preview and stitching modes.
        //
        // On sparse slides (cytology, IHC with mostly-white background) the camera
        // frequently passes over featureless regions where phase correlation AND ORB
        // both fail to find matches.  In stitching mode the old code never reset the
        // reference, so consecutiveFailures_ grew without bound and the scan
        // effectively froze: the canvas stopped accumulating tiles even though the
        // user continued scanning.
        //
        // Fix: after 30 consecutive failures (≈0.5 s at 60 fps), unconditionally
        // reset the phase-correlation reference to the current frame.  This allows
        // the correlator to re-lock onto whatever the camera sees next.
        //
        // globalPosition_ is deliberately NOT reset.  Tile coordinates for the
        // resumed scan will be relative to the last successfully tracked position,
        // maintaining spatial continuity with the existing canvas even across the gap.
        if (consecutiveFailures_ > 30) {
            if (isBlurry) {
                correlator_.setReference(gray);          // coarse only — don't store blurry original
            } else {
                correlator_.setReferenceWithOriginal(gray);
            }
            lastFrame_ = gray;
            consecutiveFailures_ = 0;
            trackingLost_ = false;
            return result;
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
    // Dynamic maxMovement: 80 % of the phase correlator's unambiguous range.
    //
    // The original hardcoded 400 px was calibrated for a ≈ 998-pixel-wide camera
    // (Nyquist ≈ 499 px).  For widescreen cameras (2048 × 1080, 1920 × 1080 …)
    // the Nyquist limit is much larger (up to 1024 px for 2048 px wide), so
    // 400 px blocked perfectly valid inter-row Y movements of 500–800 px — the
    // position was frozen at the old Y value and every new-row tile landed in
    // the wrong place (the Y-axis misalignment bug).
    //
    // Fix: compute the actual unambiguous range from the live frame dimensions
    // and use 80 % of that as the effective tooMuchMovement gate.
    {
        double phaseScale = std::min(
            static_cast<double>(cfg.phaseProcessingWidth)  / frame.cols,
            static_cast<double>(cfg.phaseProcessingHeight) / frame.rows);
        double nyquist = (cfg.phaseProcessingWidth / 2.0) / phaseScale;  // e.g. 1024 px for 2048-wide camera
        double effectiveMax = std::min(nyquist * 0.80, static_cast<double>(cfg.maxMovement) * 2.0);
        // cfg.maxMovement * 2 caps the expansion so very-high-res cameras don't
        // silently accept huge jumps that the rest of the pipeline isn't tuned for.
        if (result.movement > effectiveMax) {
            result.tooMuchMovement = true;
        }
    }

    // 8. Update global position (always — even for fast movement, so tracking stays valid).
    // The position must be updated BEFORE the tooMuchMovement early-return so that
    // large-but-valid inter-row movements (e.g. 600 px downward between scan rows)
    // are correctly accumulated.  The reference is also updated below so the
    // correlator re-locks from the new camera position on the very next frame.
    globalPosition_.x += offset.x;
    globalPosition_.y += offset.y;

    // 8c. Reject tile for excessive movement.
    if (result.tooMuchMovement) {
        correlator_.setReference(gray);
        lastFrame_ = gray;
        consecutiveFailures_ = 0;
        trackingLost_ = false;
        return result;
    }

    // 8b. Canvas-anchor correction — refine accumulated drift when returning to a
    //     previously-scanned area.  Phase-correlates the current camera frame against
    //     the rendered canvas at the estimated position; if the match is confident,
    //     the correction is applied to globalPosition_.
    if (stitchingEnabled_.load(std::memory_order_acquire) && tileCount_ >= 5) {
        cv::Point2d canvasCorrection;
        if (tryCanvasAnchor(gray, canvasCorrection)) {
            globalPosition_.x += canvasCorrection.x;
            globalPosition_.y += canvasCorrection.y;

            double corrMag = std::hypot(canvasCorrection.x, canvasCorrection.y);
            if (corrMag > 15.0) {
                // Large absolute correction: reset phase tracking to re-sync from
                // the corrected position and skip insertion this frame.
                correlator_.setReference(gray);
                lastFrame_ = gray;
                consecutiveFailures_ = 0;
                trackingLost_ = false;
                int guard = (corrMag > 150.0) ? 5 : 3;
                postRelocGuardFrames_ = std::max(postRelocGuardFrames_, guard);
                return result;
            }
        }
    }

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

    // 10. Confidence gate: require decent phase confidence before inserting a tile.
    //     Low confidence (0.12–0.18) means position estimate is uncertain; the tile
    //     would land at the wrong spot and create ghost/seam artifacts.
    //     Exception: if ORB fallback was used (featurelessArea) we have no confidence
    //     score → allow insert (ORB already verified via RANSAC inliers).
    // Adaptive confidence gate: stricter in low-texture regions.
    // blurScore < 200 = sparse staining (mostly white) → phase correlation unreliable
    //   → require 0.35 confidence (ORB-verified or high-confidence phase)
    // blurScore >= 200 = good texture → 0.25 is sufficient
    bool lowTexture = (result.blurScore > 0.0 && result.blurScore < 200.0);
    double confGate = lowTexture ? 0.35 : 0.25;  // raised: coarse-to-fine reliably reaches 0.30+
                                                   // on good frames; tighter gate cuts false peaks

    bool goodConfidence = result.featurelessArea
                       || (result.phaseConfidence >= confGate);

    if (!isBlurry && goodConfidence && stitchingEnabled_.load(std::memory_order_acquire)) {
        // Proximity guard: after the scan has some tiles, a position that is completely
        // isolated from all existing tiles with only moderate confidence is a strong
        // signal of a wrong phase/ORB estimate.  Require either:
        //   (a) at least one tile within a 3-frame neighbourhood (normal scan progression), OR
        //   (b) high confidence (≥ 0.50) even if isolated (rare but legitimate large jump).
        bool allowInsert = true;
        if (tileCount_ >= 10) {
            const int OFF = 50000;
            int sx = static_cast<int>(std::round(globalPosition_.x)) + OFF - frame.cols;
            int sy = static_cast<int>(std::round(globalPosition_.y)) + OFF - frame.rows;
            float nearby = pyramid_->getContentFraction(sx, sy, frame.cols * 3, frame.rows * 3);
            // Block if isolated position with low confidence
            if (nearby < 0.02f && result.phaseConfidence < 0.50) {
                allowInsert = false;
            }
            // Block re-insertion into already well-covered areas when confidence is not very high.
            // Without this, returning the lens over a scanned region re-inserts tiles at
            // slightly-drifted positions and degrades the existing stitched image.
            if (nearby > 0.65f && result.phaseConfidence < 0.80) {
                allowInsert = false;
            }
        }

        if (allowInsert) {
            // ── Grid-snap: override position with exact cell coordinate ──────
            // When grid-snap is enabled, quantise the phase-correlation estimate
            // to the nearest cell on a regular overlap grid.  This removes ALL
            // cumulative drift and gives every tile a deterministic position
            // regardless of scan direction (left→right or right→left).
            cv::Point2d insertPos = globalPosition_;
            if (cfg.enableGridSnap && frame.cols > 0 && frame.rows > 0) {
                double cellW = frame.cols * (1.0 - cfg.gridOverlap);
                double cellH = frame.rows * (1.0 - cfg.gridOverlap);
                if (cellW > 1.0 && cellH > 1.0) {
                    long col = std::lround(insertPos.x / cellW);
                    long row = std::lround(insertPos.y / cellH);
                    insertPos.x = col * cellW;
                    insertPos.y = row * cellH;

                    // Skip cell if already occupied.
                    // We use a dedicated set instead of getContentFraction() because
                    // insertIntoLevel0() only writes pyramid tiles FULLY covered by
                    // the camera frame (~3×4 out of ~5×5 tiles for a 998×1080 frame),
                    // giving a fraction of 0.25–0.48 — consistently below the 0.5
                    // threshold, so that check never fires and cells get re-inserted.
                    uint64_t cellKey = encodeSnapCell(col, row);
                    if (snapOccupied_.count(cellKey)) {
                        // Anchor globalPosition_ to the snapped coordinate so drift
                        // doesn't accumulate while the camera lingers over this cell.
                        globalPosition_ = insertPos;
                        goto update_reference;
                    }
                }
            }
            // ─────────────────────────────────────────────────────────────────

            // Mild contrast boost — keep it very subtle to avoid inter-tile
            //     brightness mismatch that shows as visible seam patches.
            {
                cv::Mat enhanced;
                frame.convertTo(enhanced, -1, 1.04, -5);
                enhanced = sharpenForScan(enhanced);
                insertTile(enhanced, insertPos, result.blurScore);
                result.captured = true;
                // Grid-snap: anchor globalPosition_ to the snapped coordinate
                // so the next phase-correlation starts from the exact grid cell,
                // not from the drifted phase-correlation estimate.
                if (cfg.enableGridSnap) {
                    globalPosition_ = insertPos;
                    double cellW = frame.cols * (1.0 - cfg.gridOverlap);
                    double cellH = frame.rows * (1.0 - cfg.gridOverlap);
                    if (cellW > 1.0 && cellH > 1.0) {
                        long col = std::lround(insertPos.x / cellW);
                        long row = std::lround(insertPos.y / cellH);
                        snapOccupied_.insert(encodeSnapCell(col, row));
                    }
                }
            }
        }
    }
    update_reference:

    // 11. Update reference for next frame.
    // Clear frames store the full-resolution original so coarse-to-fine can refine
    // to sub-pixel accuracy on the next frame. Blurry frames only update the coarse
    // DFT (needed to keep tracking locked through motion blur) but must NOT overwrite
    // the original reference — correlating against a blurry original in the fine pass
    // would produce a worse result than the coarse pass alone.
    if (isBlurry) {
        correlator_.setReference(gray);
    } else {
        correlator_.setReferenceWithOriginal(gray);
    }
    lastFrame_ = gray;
    consecutiveFailures_ = 0;
    trackingLost_ = false;

    // 12. Keyframe storage — only when stitching; in preview mode tileCount_=0 always
    if (cfg.enableRelocalization && stitchingEnabled_.load(std::memory_order_acquire)
        && tileCount_ > 0 && (tileCount_ % cfg.keyframeInterval == 0)) {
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
    // strictMode (low-texture regions, blurScore < 200): raise the bar to 0.45 —
    // mostly-white frames produce false phase peaks at confidence 0.20–0.35;
    // ORB must cross-verify before we trust the result.
    // Normal mode: 0.30 is sufficient when the image has adequate texture.
    const double phaseOnlyThreshold = strictMode ? 0.45 : 0.30;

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
    // MIN_CORRECTION: 10 px.  Filters sub-pixel noise while still catching the
    // 10–300 px drift that builds up when the user scans the same area twice or
    // returns after a detour.  MIN_CONF (below) is the primary noise gate now.
    static constexpr double MIN_CORRECTION = 10.0;
    // MIN_CONF: 0.55.  High enough to reject false phase peaks on sparse slides
    // (mostly-white cytology), low enough to pass a genuine texture match
    // between camera and canvas when the user is back in a scanned region.
    static constexpr double MIN_CONF      = 0.55;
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
    // Per-channel exposure compensation for better color consistency.
    // Instead of a single gray-level gain, we track and correct each channel
    // independently. This handles white balance shifts between frames
    // (common when microscope light is slightly uneven or warming up).

    // Sample center 50% of frame for more accurate mean (avoids dark FOV edges)
    cv::Rect centerROI(frame.cols / 4, frame.rows / 4, frame.cols / 2, frame.rows / 2);
    cv::Scalar frameMean = cv::mean(frame(centerROI));

    if (referenceBrightness_ < 0) {
        double meanBright = (frameMean[0] + frameMean[1] + frameMean[2]) / 3.0;
        // Skip nearly-saturated frames (no tissue, all-white background).
        // Using a white background frame as the reference would cause the
        // compensation to try to push every cell frame back toward white,
        // making cell-dense areas appear washed out.
        // Require meanBright in [30, 200]: not too dark (off-slide) and not
        // too bright (pure background).  Wait for a frame that actually has
        // tissue content before locking the reference.
        if (meanBright > 200.0 || meanBright < 30.0) return frame;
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

    // Smooth gain transitions using exponential moving average.
    //
    // Alpha logic — was previously inverted (fast update on large diff):
    //   Large diff = frame very different from reference (e.g. white background
    //   between scan rows). These frames should NOT pull the gain history quickly
    //   or the compensation drifts toward white-frame values and the next cell
    //   area appears darker / differently toned.
    //   Small diff = frame similar to reference (normal cell scanning). These
    //   frames CAN update the gain quickly to track genuine lamp drift.
    //
    //   diff > threshold → suspicious frame (white BG) → slow update (0.05)
    //   diff < threshold → normal cell frame             → fast  update (exposureAlpha)
    double alpha = (diff > cfg.exposureChangeThreshold) ? 0.05 : cfg.exposureAlpha;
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
