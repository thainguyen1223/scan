#pragma once

#include <opencv2/opencv.hpp>
#include <vector>
#include <functional>
#include <mutex>
#include <atomic>

namespace wsi {

class StitchingCanvas;

// Configuration for manual stitching
struct ManualStitcherConfig {
    double blurThreshold = 100.0;       // Laplacian variance threshold (higher = sharper required)
    double minMovement = 30.0;          // Minimum pixel movement to trigger capture
    double maxMovement = 500.0;         // Maximum movement (reject if too fast)
    int featureMinMatches = 8;          // Minimum feature matches required (lowered for featureless areas)
    double ransacThreshold = 3.0;       // RANSAC reprojection threshold
    bool useBlending = true;            // Use multiband blending for overlaps
    int overlapPercent = 20;            // Expected overlap percentage

    // High-resolution camera optimization
    int maxProcessingWidth = 1920;      // Max width for feature detection (downscale if larger)
    int maxProcessingHeight = 1080;     // Max height for feature detection
    bool autoDownscaleForProcessing = true;  // Auto-downscale high-res frames for faster processing

    // Performance optimizations (based on FRMIS algorithm)
    bool useSmallOverlapFirst = true;   // Extract features from small region first
    double smallOverlapRatio = 0.1;     // Start with 10% of overlap region
    bool useTranslationOnly = true;     // Use translation-only model (faster, more stable)
    int maxFeatureExtractRetries = 2;   // Retry with larger region if not enough matches

    // Relocalization settings
    bool enableRelocalization = true;   // Enable keyframe-based relocalization
    int keyframeInterval = 5;           // Store keyframe every N captured tiles
    int maxKeyframes = 50;              // Maximum keyframes to store
    int relocMinMatches = 20;           // Minimum matches for successful relocalization

    // Featureless area handling
    bool enableFeaturelessHandling = true;  // Enable handling of featureless areas
    int minFeaturesRequired = 6;            // Minimum features to consider area valid (lowered)
    double featurelessFallbackOverlap = 0.5; // Use larger overlap for featureless areas
    bool enablePhaseCorrelation = true;     // Use phase correlation as fallback for featureless areas

    // Auto-exposure compensation
    bool enableExposureCompensation = true;  // Enable brightness compensation
    double exposureChangeThreshold = 30.0;   // Detect exposure change if mean diff > this
    double exposureAlpha = 0.3;              // Smoothing factor for exposure adaptation

    // Global alignment (bundle adjustment)
    bool enableGlobalAlignment = true;       // Enable periodic global optimization
    int globalAlignmentInterval = 20;        // Run global alignment every N tiles
    double loopClosureThreshold = 500.0;     // Distance to consider loop closure (pixels) - increased for high-res cameras
    int minLoopClosureMatches = 20;          // Minimum matches for loop closure - reduced for better detection
    bool aggressiveRelocalization = true;    // Search all keyframes when returning to scanned area
};

// Result of processing a frame
struct StitchResult {
    bool captured = false;              // Was the frame captured?
    bool tooBlurry = false;             // Frame rejected due to blur
    bool notEnoughMovement = false;     // Frame rejected - not moved enough
    bool tooMuchMovement = false;       // Frame rejected - moved too fast
    bool matchFailed = false;           // Feature matching failed
    double blurScore = 0.0;             // Laplacian variance (higher = sharper)
    double movement = 0.0;              // Estimated movement in pixels
    int matchCount = 0;                 // Number of feature matches
    cv::Point2d globalPosition;         // Current position in canvas
    int tileCount = 0;                  // Total tiles captured

    // New status fields
    bool trackingLost = false;          // Tracking was lost (too few matches)
    bool relocalized = false;           // Successfully relocalized from keyframe
    bool featurelessArea = false;       // Current area has few features
    bool exposureChanged = false;       // Significant exposure change detected
    int keyframeCount = 0;              // Number of stored keyframes
    double exposureCompensation = 0.0;  // Applied exposure compensation

    // Global alignment status
    bool globalAlignmentRan = false;    // Global alignment was performed this frame
    bool loopClosed = false;            // Loop closure was detected
    double driftCorrection = 0.0;       // Amount of drift corrected (pixels)
};

class ManualStitcher {
public:
    // Callback types
    using ProgressCallback = std::function<void(const StitchResult&)>;
    using CanvasUpdateCallback = std::function<void(const cv::Mat&)>;

    ManualStitcher(StitchingCanvas* canvas, const ManualStitcherConfig& config = ManualStitcherConfig());
    ~ManualStitcher();

    // Process a new frame from camera
    // Returns the result of processing (captured, rejected, etc.)
    StitchResult processFrame(const cv::Mat& frame);

    // Start/stop the stitching session
    void startSession();
    void stopSession();
    bool isRunning() const { return running_; }

    // Reset to start a new mosaic
    void reset();

    // Get current global position
    cv::Point2d getCurrentPosition() const;

    // Get the current stitched preview (downsampled for display)
    cv::Mat getPreview(int maxSize = 800) const;

    // Get preview with origin offset (for coordinate transformation)
    // Returns preview image and sets previewOrigin to the top-left corner in global coordinates
    // Also sets previewScale to the downsampling factor applied
    cv::Mat getPreviewWithOrigin(cv::Point2d& previewOrigin, double& previewScale, int maxSize = 800) const;

    // Get just the preview parameters without regenerating the preview image (fast!)
    // Uses cached values from last getPreviewWithOrigin or getCachedPreview call
    void getPreviewParams(cv::Point2d& previewOrigin, double& previewScale) const;

    // Get cached preview (only regenerates if tiles have been added since last call)
    // Much faster for real-time display
    cv::Mat getCachedPreview(cv::Point2d& previewOrigin, double& previewScale, int maxSize = 800);

    // Check if preview needs update (new tiles captured)
    bool isPreviewDirty() const { return previewDirty_; }

    // Convert global position to preview position
    // This adjusts for the canvas offset, preview cropping, and downsampling
    // Returns position in the preview image coordinates
    cv::Point2d globalToPreviewPosition(const cv::Point2d& globalPos, double previewScale = 1.0) const;

    // Get total tiles captured
    int getTileCount() const { return tileCount_; }

    // Set callbacks
    void setProgressCallback(ProgressCallback cb) { progressCallback_ = cb; }
    void setCanvasUpdateCallback(CanvasUpdateCallback cb) { canvasUpdateCallback_ = cb; }

    // Update configuration
    void setConfig(const ManualStitcherConfig& config) { config_ = config; }
    ManualStitcherConfig getConfig() const { return config_; }

private:
    // Calculate blur score using Laplacian variance
    double calculateBlurScore(const cv::Mat& frame) const;

    // Estimate movement between two frames using features
    // outKeypoints/outDescriptors are returned so caller can update lastFrame_ when appropriate
    bool estimateMovement(const cv::Mat& current, cv::Point2d& offset, int& matchCount,
                          std::vector<cv::KeyPoint>& outKeypoints, cv::Mat& outDescriptors);

    // Optimized feature extraction from overlap region
    bool extractFeaturesFromOverlap(const cv::Mat& frame,
                                     std::vector<cv::KeyPoint>& keypoints,
                                     cv::Mat& descriptors,
                                     bool useSmallRegion = true);

    // Estimate translation only (faster than full homography)
    bool estimateTranslation(const std::vector<cv::Point2f>& pts1,
                             const std::vector<cv::Point2f>& pts2,
                             cv::Point2d& translation,
                             std::vector<uchar>& inlierMask);

    // Insert frame into canvas at current position
    void insertFrame(const cv::Mat& frame);

    // Apply drift correction
    void correctDrift();

    // Relocalization - try to match against stored keyframes
    bool tryRelocalize(const cv::Mat& frame, const std::vector<cv::KeyPoint>& keypoints,
                       const cv::Mat& descriptors, cv::Point2d& newPosition);

    // Store current frame as keyframe
    void storeKeyframe(const cv::Mat& frame, const std::vector<cv::KeyPoint>& keypoints,
                       const cv::Mat& descriptors, const cv::Point2d& position);

    // Check if current area is featureless
    bool isFeaturelessArea(const std::vector<cv::KeyPoint>& keypoints) const;

    // Phase correlation fallback for featureless areas
    bool estimateMovementPhaseCorrelation(const cv::Mat& current, cv::Point2d& offset);

    // Apply exposure compensation to frame
    cv::Mat compensateExposure(const cv::Mat& frame);

    // Detect exposure change
    bool detectExposureChange(const cv::Mat& frame);

    // Update exposure reference
    void updateExposureReference(const cv::Mat& frame);

    // Global alignment (bundle adjustment)
    bool runGlobalAlignment();
    bool detectLoopClosure(const cv::Mat& frame, const std::vector<cv::KeyPoint>& keypoints,
                           const cv::Mat& descriptors, int& closedToKeyframe);
    void applyGlobalCorrection(const std::vector<cv::Point2d>& corrections);

    StitchingCanvas* canvas_;
    ManualStitcherConfig config_;

    // State
    std::atomic<bool> running_{false};
    cv::Mat lastFrame_;
    cv::Mat lastDescriptors_;
    std::vector<cv::KeyPoint> lastKeypoints_;
    cv::Point2d globalPosition_{0, 0};
    int tileCount_ = 0;
    bool hasFirstFrame_ = false;

    // Drift correction
    std::vector<cv::Point2d> positionHistory_;    // History of positions
    std::vector<cv::Point2d> translationHistory_; // History of translations
    cv::Point2d accumulatedDrift_{0, 0};          // Accumulated drift estimate

    // Keyframe storage for relocalization
    struct Keyframe {
        cv::Mat frame;
        cv::Mat descriptors;
        std::vector<cv::KeyPoint> keypoints;
        cv::Point2d position;
        int tileIndex;
    };
    std::vector<Keyframe> keyframes_;
    bool trackingLost_ = false;
    int consecutiveFailures_ = 0;

    // Exposure compensation
    double referenceMeanBrightness_ = -1.0;
    double currentExposureGain_ = 1.0;
    bool exposureInitialized_ = false;

    // Featureless area handling
    int consecutiveFeaturelessFrames_ = 0;

    // Global alignment - pose graph constraints
    struct PoseConstraint {
        int fromIdx;
        int toIdx;
        cv::Point2d translation;  // Measured translation from 'from' to 'to'
        double weight;            // Confidence weight (based on match count)
    };
    std::vector<PoseConstraint> poseConstraints_;
    int lastGlobalAlignmentTile_ = 0;

    // Performance stats
    double avgProcessingTime_ = 0.0;
    int processedFrames_ = 0;

    // Preview caching - ToupView-style incremental updates
    // Instead of re-exporting entire canvas, we maintain a preview buffer
    // and only add new tiles to it
    mutable cv::Mat cachedPreview_;
    mutable cv::Point2d cachedPreviewOrigin_{0, 0};
    mutable double cachedPreviewScale_ = 1.0;
    mutable int cachedPreviewMaxSize_ = 0;
    mutable int cachedPreviewTileCount_ = -1;  // Track when cache becomes dirty
    mutable bool previewDirty_ = true;
    
    // Incremental preview: track last inserted tile position for efficient update
    mutable cv::Mat lastInsertedTile_;
    mutable cv::Point2d lastInsertedPosition_{0, 0};
    mutable bool hasIncrementalUpdate_ = false;

    // Thread safety
    mutable std::mutex mutex_;

    // Callbacks
    ProgressCallback progressCallback_;
    CanvasUpdateCallback canvasUpdateCallback_;
};

} // namespace wsi
