#include "tile_blender.h"
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>

namespace wsi {

TileBlender::TileBlender(int borderWidth)
    : borderWidth_(borderWidth) {}

cv::Mat TileBlender::getFeatherMask(int width, int height) {
    cv::Size size(width, height);
    if (!cachedMask_.empty() && cachedMaskSize_ == size) {
        return cachedMask_;
    }

    cv::Mat mask(size, CV_32F, cv::Scalar(1.0f));

    if (borderWidth_ > 0) {
        int bw = std::min(borderWidth_, std::min(width, height) / 2);

        for (int y = 0; y < height; ++y) {
            float* row = mask.ptr<float>(y);
            int distTop = y;
            int distBottom = height - 1 - y;
            int distY = std::min(distTop, distBottom);

            for (int x = 0; x < width; ++x) {
                int distLeft = x;
                int distRight = width - 1 - x;
                int distX = std::min(distLeft, distRight);
                int minDist = std::min(distX, distY);

                if (minDist < bw) {
                    float t = static_cast<float>(minDist) / static_cast<float>(bw);
                    // Smooth hermite interpolation (faster than cosine, similar quality)
                    row[x] = t * t * (3.0f - 2.0f * t);
                }
            }
        }
    }

    cachedMask_ = mask;
    cachedMaskSize_ = size;
    return mask;
}

void TileBlender::blend(cv::Mat& dst, const cv::Mat& src,
                         const cv::Rect& dstROI, const cv::Rect& srcROI) {
    if (src.empty() || dst.empty()) return;
    if (srcROI.width <= 0 || srcROI.height <= 0) return;
    if (dstROI.width != srcROI.width || dstROI.height != srcROI.height) return;

    // Validate ROI bounds
    if (srcROI.x < 0 || srcROI.y < 0 ||
        srcROI.x + srcROI.width > src.cols ||
        srcROI.y + srcROI.height > src.rows) return;
    if (dstROI.x < 0 || dstROI.y < 0 ||
        dstROI.x + dstROI.width > dst.cols ||
        dstROI.y + dstROI.height > dst.rows) return;

    cv::Mat srcRegion = src(srcROI);
    cv::Mat dstRegion = dst(dstROI);

    // Fast empty check: sample center pixel — if black, do full sum to confirm
    const uchar* centerPx = dstRegion.ptr<uchar>(srcROI.height / 2) + (srcROI.width / 2) * 3;
    bool dstEmpty = (centerPx[0] == 0 && centerPx[1] == 0 && centerPx[2] == 0);
    if (dstEmpty) {
        cv::Scalar dstSum = cv::sum(dstRegion);
        dstEmpty = (dstSum[0] + dstSum[1] + dstSum[2]) < 1.0;
    }

    if (dstEmpty) {
        srcRegion.copyTo(dstRegion);
        return;
    }

    // Get feather mask
    cv::Mat fullMask = getFeatherMask(src.cols, src.rows);
    cv::Mat maskRegion = fullMask(srcROI);

    // Allocate/reuse blend buffers only when ROI size changes
    cv::Size roiSize(srcROI.width, srcROI.height);
    if (cachedBlendSize_ != roiSize) {
        blendSrcF_.create(roiSize, CV_32FC3);
        blendDstF_.create(roiSize, CV_32FC3);
        blendMask3_.create(roiSize, CV_32FC3);
        blendResult_.create(roiSize, CV_32FC3);
        cachedBlendSize_ = roiSize;
    }

    srcRegion.convertTo(blendSrcF_, CV_32FC3);
    dstRegion.convertTo(blendDstF_, CV_32FC3);

    // Expand 1-ch mask to 3-ch
    cv::merge(std::vector<cv::Mat>{maskRegion, maskRegion, maskRegion}, blendMask3_);

    // dst = src * alpha + dst * (1 - alpha), in-place on pre-allocated buffers
    cv::multiply(blendSrcF_, blendMask3_, blendSrcF_);
    cv::subtract(cv::Scalar(1.f, 1.f, 1.f), blendMask3_, blendMask3_);  // invMask in-place
    cv::multiply(blendDstF_, blendMask3_, blendDstF_);
    cv::add(blendSrcF_, blendDstF_, blendResult_);

    blendResult_.convertTo(dstRegion, CV_8UC3);
}

} // namespace wsi
