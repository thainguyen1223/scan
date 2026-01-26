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
    // Ensure mask is float in [0,1]
    cv::Mat maskF;
    if (mask.type() != CV_32F) {
        mask.convertTo(maskF, CV_32F, 1.0 / 255.0);
    } else {
        maskF = mask;
    }

    // Build Gaussian pyramids for mask
    std::vector<cv::Mat> gpMask(levels);
    gpMask[0] = maskF.clone();
    for (int i = 1; i < levels; ++i) {
        cv::pyrDown(gpMask[i - 1], gpMask[i]);
    }

    // Build Laplacian pyramids for images
    std::vector<cv::Mat> lp1, lp2;
    cv::Mat cur1 = img1.clone();
    cv::Mat cur2 = img2.clone();
    for (int i = 0; i < levels; ++i) {
        cv::Mat down1, down2, up1, up2;
        cv::pyrDown(cur1, down1);
        cv::pyrDown(cur2, down2);
        cv::pyrUp(down1, up1, cur1.size());
        cv::pyrUp(down2, up2, cur2.size());
        lp1.push_back(cur1 - up1);
        lp2.push_back(cur2 - up2);
        cur1 = down1;
        cur2 = down2;
    }
    lp1.push_back(cur1);
    lp2.push_back(cur2);

    // Blend pyramids using mask at each level
    std::vector<cv::Mat> blendedPyr;
    for (int i = 0; i <= levels; ++i) {
        cv::Mat maskLevel = gpMask[std::min(i, levels - 1)];
        cv::Mat blended = lp1[i].mul(1.0 - maskLevel) + lp2[i].mul(maskLevel);
        blendedPyr.push_back(blended);
    }

    // Reconstruct image
    cv::Mat result = blendedPyr.back();
    for (int i = levels - 1; i >= 0; --i) {
        cv::pyrUp(result, result, blendedPyr[i].size());
        result += blendedPyr[i];
    }
    output = result;
}

} // namespace wsi
