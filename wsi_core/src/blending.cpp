#include "blending.h"
#include <opencv2/imgproc.hpp>
#include <opencv2/photo.hpp>

namespace wsi {

void applyGainCompensation(cv::Mat& dst, const cv::Mat& src, const cv::Mat& mask) {
    // Compute mean intensity of src and dst over the mask region
    cv::Scalar srcMean = cv::mean(src, mask);
    cv::Scalar dstMean = cv::mean(dst, mask);
    double scale = (dstMean[0] + 1e-6) / (srcMean[0] + 1e-6);
    src.convertTo(dst, src.type(), scale);
}

void multibandBlend(const cv::Mat& img1, const cv::Mat& img2, const cv::Mat& mask, cv::Mat& output, int levels) {
    // Convert to float to avoid unsigned subtraction wraparound in Laplacian
    cv::Mat im1f, im2f;
    if (img1.depth() == CV_32F) {
        im1f = img1.clone();
    } else {
        img1.convertTo(im1f, CV_32F);
    }
    if (img2.depth() == CV_32F) {
        im2f = img2.clone();
    } else {
        img2.convertTo(im2f, CV_32F);
    }

    // Ensure mask is single-channel float in [0,1]
    cv::Mat maskF;
    if (mask.type() == CV_32F) {
        maskF = mask;
    } else if (mask.type() == CV_8UC1) {
        mask.convertTo(maskF, CV_32F, 1.0 / 255.0);
    } else {
        mask.convertTo(maskF, CV_32F);
    }

    // Expand mask to match image channels for element-wise mul()
    int ch = im1f.channels();
    cv::Mat maskN;
    if (ch > 1) {
        std::vector<cv::Mat> mv(ch, maskF);
        cv::merge(mv, maskN);
    } else {
        maskN = maskF;
    }

    // Auto-select pyramid levels based on image size
    int minDim = std::min(im1f.cols, im1f.rows);
    int maxLevels = std::max(1, static_cast<int>(std::log2(minDim / 16.0)));
    levels = std::min(levels, maxLevels);

    // Build Gaussian pyramids for mask
    std::vector<cv::Mat> gpMask(levels + 1);
    gpMask[0] = maskN;
    for (int i = 1; i <= levels; ++i) {
        cv::pyrDown(gpMask[i - 1], gpMask[i]);
    }

    // Build Laplacian pyramids (float — no unsigned underflow)
    auto buildLaplacian = [&](const cv::Mat& img) {
        std::vector<cv::Mat> lp;
        cv::Mat cur = img.clone();
        for (int i = 0; i < levels; ++i) {
            cv::Mat down, up;
            cv::pyrDown(cur, down);
            cv::pyrUp(down, up, cur.size());
            lp.push_back(cur - up);
            cur = down;
        }
        lp.push_back(cur);
        return lp;
    };

    std::vector<cv::Mat> lp1 = buildLaplacian(im1f);
    std::vector<cv::Mat> lp2 = buildLaplacian(im2f);

    // Blend at each pyramid level
    std::vector<cv::Mat> blended(levels + 1);
    for (int i = 0; i <= levels; ++i) {
        cv::Mat invMask;
        cv::subtract(cv::Scalar::all(1.0), gpMask[i], invMask);
        blended[i] = lp1[i].mul(invMask) + lp2[i].mul(gpMask[i]);
    }

    // Reconstruct
    cv::Mat result = blended.back();
    for (int i = levels - 1; i >= 0; --i) {
        cv::pyrUp(result, result, blended[i].size());
        result += blended[i];
    }

    // Convert back to original depth
    if (img1.depth() == CV_8U) {
        cv::Mat clamped;
        cv::min(result, 255.0, clamped);
        cv::max(clamped, 0.0, clamped);
        clamped.convertTo(output, img1.type());
    } else {
        output = result;
    }
}

} // namespace wsi
