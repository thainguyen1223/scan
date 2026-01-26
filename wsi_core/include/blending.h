#pragma once

#include <opencv2/opencv.hpp>

namespace wsi {

// Apply gain compensation to `dst` using the statistics of `src` within `mask`.
// The function computes the average intensity of the overlapping region and
// scales `src` so that its mean matches `dst`'s mean. This helps remove
// illumination seams before blending.
void applyGainCompensation(cv::Mat& dst, const cv::Mat& src, const cv::Mat& mask);

// Perform multiband blending of two images using a Laplacian pyramid.
// `mask` should be a single‑channel float mask where 0 = fully img1, 1 = fully img2.
// `levels` controls the number of pyramid levels (default 5).
void multibandBlend(const cv::Mat& img1, const cv::Mat& img2, const cv::Mat& mask, cv::Mat& output, int levels = 5);

} // namespace wsi
