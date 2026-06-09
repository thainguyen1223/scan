#pragma once

#include "tile_pyramid.h"
#include "frame_pipeline.h"
#include "phase_correlator.h"
#include "tile_blender.h"
#include "preprocess.h"
#include "auto_stage.h"

#include <QObject>
#include <opencv2/core.hpp>

#include <thread>
#include <atomic>
#include <mutex>
#include <vector>
#include <functional>
#include <chrono>
#include <unordered_set>

namespace wsi {

class CameraAcquisition;

// ─── Configuration ──────────────────────────────────────────────
struct PipelineConfig {
    // Blur detection
    double blurThreshold = 30.0;        // Laplacian variance — accept slightly blurry frames to capture partial cells

    // Movement thresholds (in full-res pixels)
    double minMovement = 1.0;           // Min movement before inserting a tile (1px - capture everything scanned)
    double maxMovement = 400.0;         // Max movement per frame before skipping tile insertion.
                                        // MUST stay below the phase correlator's unambiguous range:
                                        // processingWidth/2 / scale = 768/2 / (768/998) ≈ 499px.
                                        // Above ~499px phase correlation wraps around and returns a
                                        // plausible-looking but WRONG offset → tile inserted at wrong
                                        // position. 400px leaves a safe 20% margin.
    double maxCaptureSpeed = 15.0;      // Max movement px/frame to allow tile capture.
                                        // Frames moving faster than this are tracked but not captured
                                        // to prevent motion-blur tiles during fast scanning.
                                        // Allows re-capture at slower speed later.

    // Phase correlator — full-frame downsample to processing window
    // For 4K: reduce to 512 for speed, still accurate (was 768)
    int phaseProcessingWidth = 512;
    int phaseProcessingHeight = 512;
    double phaseConfidenceThreshold = 0.15;  // Raised: with CLAHE preprocessing, good correlations
                                             // reliably reach 0.20+; 0.15 cuts more false peaks

    // Keyframe / relocalization
    bool enableRelocalization = true;
    int keyframeInterval = 3;           // More frequent keyframes for robustness
    int maxKeyframes = 100;

    // Featureless fallback (ORB)
    bool enableORBFallback = true;
    int orbMinMatches = 6;              // Lower for better fallback recovery
    double ransacThreshold = 3.0;

    // Loop closure
    bool enableLoopClosure = true;
    double loopClosureRadius = 500.0;   // Pixels
    int globalAlignmentInterval = 20;

    // Exposure compensation
    bool enableExposureCompensation = true;
    double exposureChangeThreshold = 15.0;  // Lowered: faster reference tracking for color consistency
    double exposureAlpha = 0.3;

    // FOV cropping — bounding rectangle of circular eyepiece FOV.
    // Removes dead black bands but keeps the full circular content.
    bool enableFOVCrop = true;
    int fovBrightnessThreshold = 25;
    int fovMarginPixels  = 80;          // Inset margin (all 4 sides)
    int fovMarginPixelsX = 0;           // Extra inset for left + right sides only
                                        // (was 250 — caused portrait crop on landscape 2048×1080 cameras)

    // Flat-field calibration (external - caller supplies FlatFieldCalibration)
    bool enableFlatField = false;

    // Capture thread timing (in milliseconds)
    // For 34fps camera: set to 0 (no throttle) or 29ms
    // For 4K: set to 0 to avoid artificial frame drops
    int captureIntervalMs = 0;          // 0 = no throttle, match camera fps (29ms for 34fps)

    // Scan sharpening (unsharp mask applied to tiles before insertion)
    bool enableScanSharpening = true;   // Dramatically improves tile crispness

    // Post-processing adjustments (applied after preprocessing, before stitching)
    double brightness = 0.0;            // -100 to +100 (0 = no change)
    double contrast   = 0.0;            // -100 to +100 (0 = no change)
    double saturation = 0.0;            // -100 to +100 (0 = no change)

    // ── Grid counting ───────────────────────────────────────────
    // Divide one camera frame into this many cells for occupancy counting.
    // tileCount in PipelineStatus = unique cells covered (capped at gridRows*gridCols).
    // Set from the Rows/Cols spinboxes in the acquisition panel.
    int gridRows = 3;
    int gridCols = 7;

    // ── Grid-snap scan mode ─────────────────────────────────────
    // When enabled, each captured frame is snapped to the nearest
    // grid cell instead of using the raw phase-correlation position.
    // This eliminates cumulative drift entirely and gives each tile
    // an exact, deterministic world coordinate regardless of scan
    // direction (left→right or right→left snake/boustrophedon).
    //
    // Cell size = frameW × (1 − gridOverlap),  frameH × (1 − gridOverlap)
    // Grid col  = round(globalX / cellW)
    // Grid row  = round(globalY / cellH)
    // Insert at (col × cellW, row × cellH)
    bool   enableGridSnap = false;  // Disabled — grid rounding causes misalignment, use phase correlation + canvas anchor instead
    double gridOverlap    = 0.50;  // Overlap fraction between adjacent cells (50% - full grid cell coverage)

    // Axis remapping — use when camera is physically mounted rotated 90°.
    // swapXY: exchange X and Y of the phase-correlation offset before applying
    //         to globalPosition_.  Fixes "moves up instead of horizontal" when
    //         the camera image is rotated 90° relative to the stage axes.
    bool swapXY    = false;
    bool flipX     = false;  // Negate offset.x (mirror scan direction on X)
    bool flipY     = false;  // Negate offset.y (mirror scan direction on Y)
};

// ─── Status snapshot (emitted to GUI) ───────────────────────────
struct PipelineStatus {
    // Position
    cv::Point2d position{0, 0};

    // Counts
    int tileCount = 0;
    int keyframeCount = 0;
    int droppedFrames = 0;
    uint64_t totalFrames = 0;

    // Timing
    double captureFps = 0.0;
    double stitchFps = 0.0;
    double lastProcessTimeMs = 0.0;

    // Frame status
    double blurScore = 0.0;
    double blurThreshold = 25.0;
    double movement = 0.0;
    double phaseConfidence = 0.0;

    // Flags
    bool tracking = true;
    bool featurelessArea = false;
    bool loopClosed = false;
    bool globalAlignmentRan = false;
    double driftCorrection = 0.0;
};

// ─── Tile insertion event (lightweight, sent to GUI) ────────────
struct TileInsertedEvent {
    std::vector<TileCoord> modifiedTiles;
    cv::Point2d worldPosition;
};

// ─── StitcherPipeline ──────────────────────────────────────────
//
// Async producer-consumer orchestrator.
//
//   Camera Thread  -->  FrameRingBuffer  -->  Stitcher Thread
//                                                  |
//                                            TilePyramid
//                                                  |
//                                          signals -> GUI
//
class StitcherPipeline : public QObject {
    Q_OBJECT

public:
    explicit StitcherPipeline(TilePyramid* pyramid, QObject* parent = nullptr);
    ~StitcherPipeline() override;

    // ── Lifecycle ───────────────────────────────────────────────
    void start(CameraAcquisition* camera);
    void stop();
    bool isRunning() const { return running_.load(std::memory_order_acquire); }

    // ── Stitching control ───────────────────────────────────────
    // When false: pipeline runs (FOV crop, live frame, status) but does NOT insert tiles.
    // Use false for live-preview mode, true for actual scanning.
    void setStitchingEnabled(bool enabled) { stitchingEnabled_.store(enabled, std::memory_order_release); }
    bool isStitchingEnabled() const { return stitchingEnabled_.load(std::memory_order_acquire); }

    // ── Configuration ───────────────────────────────────────────
    void setConfig(const PipelineConfig& cfg);
    PipelineConfig getConfig() const;

    // ── Calibration ─────────────────────────────────────────────
    void setFlatFieldCalibration(const FlatFieldCalibration& cal);
    bool hasFlatFieldCalibration() const;

    // ── Queries (thread-safe) ───────────────────────────────────
    cv::Point2d currentPosition() const;
    int tileCount() const;
    PipelineStatus lastStatus() const;
    cv::Rect getFovROI() const { return fovROI_; }  // best-effort read (no lock needed — set once, never shrinks)

    // ── Session management ──────────────────────────────────────
    void resetSession();

    // Reset only the tracking state (globalPosition, phase reference, keyframes).
    // The pyramid tiles are PRESERVED so a subsequent scan can add to the same canvas.
    // Use this when the user moves to a new slide area and wants to start fresh tracking
    // without losing the stitched result from the previous scan area.
    void resetTracking();

    // ── Stage controller integration (optional) ──────────────────
    void setStage(StageInterface* stage) { stage_ = stage; }

    // Reset only the tile count to 0 (pyramid tiles are preserved).
    // Call before starting a new grid scan so the display shows the count
    // for this scan only, not accumulated from previous scans.
    void resetTileCount() { tileCount_ = 0; }

    // ── Grid scan: one-shot capture at an exact world position ───
    // Grabs the current camera frame, preprocesses it, and inserts it
    // at worldPos without phase correlation. Called by auto grid scan
    // after the stage has settled at a grid cell position.
    void captureFrameAt(const cv::Point2d& worldPos, double cellW, double cellH);

signals:
    // Emitted when tiles have been inserted into the pyramid.
    // coords are tile coordinates that changed (for texture cache invalidation).
    void tilesInserted(TileInsertedEvent event);

    // Periodic status update (~10 Hz, throttled in stitcher loop)
    void statusUpdated(PipelineStatus status);

    // Live camera frame + estimated world position (for live overlay)
    // worldW/worldH = actual frame dimensions in world space (may differ from display frame)
    void liveFrameReady(cv::Mat frame, double worldX, double worldY, double worldW, double worldH, double blurScore);

    // Error reporting
    void errorOccurred(QString message);

private:
    // ── Thread entry points ─────────────────────────────────────
    void captureLoop();
    void stitcherLoop();

    // ── Frame processing (called from stitcher thread) ──────────
    struct ProcessResult {
        bool captured = false;
        bool tooBlurry = false;
        bool notEnoughMovement = false;
        bool tooMuchMovement = false;
        bool matchFailed = false;
        bool trackingLost = false;
        bool relocalized = false;
        bool featurelessArea = false;
        bool loopClosed = false;
        bool globalAlignmentRan = false;
        double blurScore = 0.0;
        double movement = 0.0;
        double phaseConfidence = 0.0;
    };

    ProcessResult processFrame(const cv::Mat& frame, bool alreadyPreprocessed = false);

    // ── Internal helpers ────────────────────────────────────────
    cv::Mat preprocessFrame(const cv::Mat& raw);
    cv::Mat postProcessFrame(const cv::Mat& frame);
    double computeBlurScore(const cv::Mat& gray);
    bool tryPhaseCorrelation(const cv::Mat& current, cv::Point2d& offset, double& confidence);
    bool tryORBFallback(const cv::Mat& current, cv::Point2d& offset, int& matchCount);
    // strictMode=true: ORB always verifies phase correlation (for low-texture regions)
    bool tryHybridRegistration(const cv::Mat& frame, cv::Point2d& offset, double& confidence,
                                bool strictMode = false);
    void insertTile(const cv::Mat& frame, const cv::Point2d& position, double blurScore = 0.0);

    // Canvas-anchor: phase-correlate the current frame against the already-rendered
    // canvas at the estimated position.  Corrects accumulated dead-reckoning drift
    // when the camera returns to a previously-scanned area.
    // Returns true and fills `correction` (world-px) if a reliable match was found.
    bool tryCanvasAnchor(const cv::Mat& gray, cv::Point2d& correction);
    cv::Mat canvasAnchorHann_;   // Cached 512×512 Hanning window

    // Keyframes
    struct Keyframe {
        cv::Mat image;          // Grayscale, processing size
        cv::Point2d position;
        int tileIndex = 0;
        std::vector<cv::KeyPoint> keypoints; // ORB keypoints for reliable relocalization
        cv::Mat descriptors;                 // ORB descriptors for reliable relocalization
    };
    void storeKeyframe(const cv::Mat& frame, const cv::Point2d& position);
    bool tryRelocalize(const cv::Mat& frame, cv::Point2d& newPosition);

    // Loop closure / global alignment
    bool detectLoopClosure(const cv::Point2d& position);
    bool runGlobalAlignment();

    // Exposure compensation
    cv::Mat compensateExposure(const cv::Mat& frame);
    void updateExposureReference(const cv::Mat& frame);

    // ── Data ────────────────────────────────────────────────────
    TilePyramid* pyramid_;                          // Owned externally
    CameraAcquisition* camera_ = nullptr;           // Owned externally
    StageInterface* stage_ = nullptr;               // Owned externally (optional)

    FrameRingBuffer<16> ringBuffer_;  // Increased for 4K processing — prevents buffer exhaustion
    PhaseCorrelator correlator_;
    TileBlender blender_;

    PipelineConfig config_;
    mutable std::mutex configMutex_;

    // Threads
    std::thread captureThread_;
    std::thread stitcherThread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> stitchingEnabled_{false};

    // Stitcher state (accessed only from stitcher thread)
    cv::Mat lastFrame_;                             // Previous frame (grayscale)
    cv::Point2d globalPosition_{0, 0};
    int tileCount_ = 0;
    bool hasFirstFrame_ = false;

    // Movement tracking for still-frame detection
    double lastMovement_ = 0.0;                     // Last frame's movement magnitude (pixels)
    int stillFrameCount_ = 0;                       // Consecutive frames with movement < 1.5px

    // Blur handling
    cv::Point2d lastGoodPosition_{0, 0};            // Position of last clear (non-blurry) frame

    // FOV cropping cache
    cv::Rect fovROI_;
    bool fovMaskSet_ = false;       // True after FOV mask sent to TilePyramid

    // Flat-field
    FlatFieldCalibration flatField_;
    bool hasFlatField_ = false;

    // Keyframes
    std::vector<Keyframe> keyframes_;
    bool trackingLost_ = false;
    int consecutiveFailures_ = 0;

    // Relocalization confirmation guard — suppress tile insertion for N frames
    // after a successful relocalization to avoid misaligned tiles from low-overlap matches
    int postRelocGuardFrames_ = 0;
    static constexpr int kPostRelocGuardFrames = 3;

    // Velocity EMA — tracks the running average of per-frame movement (pixels).
    // Used to detect DFT wrap-around artifacts: when a large fast movement aliases
    // in the DFT, the reported offset is in the WRONG DIRECTION.  Comparing the
    // current offset's sign against the recent velocity reveals the inversion.
    cv::Point2d smoothVelocity_{0, 0};

    // Exposure compensation (per-channel)
    double referenceBrightness_ = -1.0;
    double exposureGain_ = 1.0;               // legacy (kept for compat)
    cv::Scalar referenceMeanBGR_{0, 0, 0, 0}; // per-channel reference
    double exposureGainBGR_[3] = {1.0, 1.0, 1.0};

    // Loop closure
    struct PoseConstraint {
        int fromIdx;
        int toIdx;
        cv::Point2d translation;
        double weight;
    };
    std::vector<cv::Point2d> tilePositions_;
    std::vector<PoseConstraint> poseConstraints_;
    int lastGlobalAlignTile_ = 0;

    // Grid-snap occupied cell tracking (set of encoded col/row pairs).
    // Replaces getContentFraction() which is unreliable: insertIntoLevel0()
    // only writes pyramid tiles FULLY covered by the frame (~40–60% of the
    // bounding box), so the fraction often falls below the 0.5 threshold even
    // when a cell has already been inserted, causing duplicate writes.
    std::unordered_set<uint64_t> snapOccupied_;

    // Blur-skipped cells: track grid cells that were skipped due to blur.
    // When revisiting with clear frame, insert it to fill the gap.
    std::unordered_set<uint64_t> blurSkipped_;

    // Cell blur scores: track blur score of inserted tiles.
    // When revisiting with higher blur score, replace with clearer image.
    std::unordered_map<uint64_t, double> cellBlurScores_;

    static uint64_t encodeSnapCell(long col, long row) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(col)) << 32)
             | static_cast<uint64_t>(static_cast<uint32_t>(row));
    }

    // Status (written by stitcher, read by GUI via lastStatus())
    mutable std::mutex statusMutex_;
    PipelineStatus lastStatus_;

    // FPS tracking
    uint64_t captureFrameCount_ = 0;
    uint64_t stitchFrameCount_ = 0;
    std::chrono::steady_clock::time_point captureFpsStart_;
    std::chrono::steady_clock::time_point stitchFpsStart_;
    std::chrono::steady_clock::time_point lastStatusEmit_;
    std::chrono::steady_clock::time_point lastLiveEmit_;  // Throttle live frame to ~30 FPS
};

} // namespace wsi

// Register metatypes for cross-thread signal/slot
Q_DECLARE_METATYPE(wsi::TileInsertedEvent)
Q_DECLARE_METATYPE(wsi::PipelineStatus)
Q_DECLARE_METATYPE(cv::Mat)
