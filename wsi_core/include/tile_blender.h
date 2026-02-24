#pragma once

#include <opencv2/core.hpp>

namespace wsi {

class TileBlender {
public:
    explicit TileBlender(int borderWidth = 32);

    // Blend source region into destination tile.
    // If destination region is empty (all black), just copy.
    // Otherwise, apply feather blending at edges.
    void blend(cv::Mat& dst, const cv::Mat& src,
               const cv::Rect& dstROI, const cv::Rect& srcROI);

    // Get the pre-computed feather mask for a given size
    cv::Mat getFeatherMask(int width, int height);

    int getBorderWidth() const { return borderWidth_; }

private:
    int borderWidth_;

    // Cached feather masks
    cv::Mat cachedMask_;
    cv::Size cachedMaskSize_;

    // Pre-allocated blend buffers (reused across calls, reallocated only when ROI size changes)
    cv::Mat blendSrcF_;
    cv::Mat blendDstF_;
    cv::Mat blendMask3_;
    cv::Mat blendResult_;
    cv::Size cachedBlendSize_;
};

} // namespace wsi
