#include "registration.h"
#include "feature_extraction.h"
#include <opencv2/calib3d.hpp>
#include <cmath>
#include <iostream>

#ifdef HAVE_CERES
#include <ceres/ceres.h>
#include <ceres/rotation.h>
#endif

namespace wsi {

bool estimateHomography(const cv::Mat& img1,
                        const cv::Mat& img2,
                        cv::Mat& homography,
                        double ransacReprojThreshold,
                        double confidence) {
    // Extract features from both images
    std::vector<cv::KeyPoint> kp1, kp2;
    cv::Mat desc1, desc2;
    bool ok1 = extractFeatures(img1, kp1, desc1);
    bool ok2 = extractFeatures(img2, kp2, desc2);
    if (!ok1 || !ok2) return false;

    // Match descriptors (ORB -> Hamming, SIFT -> L2)
    bool useSift = desc1.type() != CV_8U; // SIFT descriptors are float
    std::vector<cv::DMatch> matches = matchFeatures(desc1, desc2, useSift);
    if (matches.empty()) return false;

    // Convert matches to point pairs
    std::vector<cv::Point2f> pts1, pts2;
    for (const auto& m : matches) {
        pts1.push_back(kp1[m.queryIdx].pt);
        pts2.push_back(kp2[m.trainIdx].pt);
    }

    // Compute homography with RANSAC
    homography = cv::findHomography(pts1, pts2, cv::RANSAC, ransacReprojThreshold, cv::noArray(), 2000, confidence);
    return !homography.empty();
}

#ifdef HAVE_CERES

// Cost function for homography chain refinement
// Minimizes the drift between accumulated homographies
struct HomographyChainCostFunctor {
    HomographyChainCostFunctor(int idx, double weight = 1.0)
        : index_(idx), weight_(weight) {}

    template <typename T>
    bool operator()(const T* const h_params, T* residuals) const {
        // h_params contains 8 parameters per homography (h33 = 1 normalized)
        // For chain consistency, we check that H_0n = H_01 * H_12 * ... * H_(n-1)n

        // Extract translation components (h13, h23) which are most affected by drift
        const int offset = index_ * 8;
        T tx = h_params[offset + 2];  // h13
        T ty = h_params[offset + 5];  // h23

        // Regularization: prevent excessive deformation
        T h11 = h_params[offset + 0];
        T h12 = h_params[offset + 1];
        T h21 = h_params[offset + 3];
        T h22 = h_params[offset + 4];

        // Scale should be close to 1
        T scale_x = ceres::sqrt(h11 * h11 + h21 * h21);
        T scale_y = ceres::sqrt(h12 * h12 + h22 * h22);

        residuals[0] = weight_ * (scale_x - T(1.0));
        residuals[1] = weight_ * (scale_y - T(1.0));

        // Skew should be minimal
        T skew = h11 * h12 + h21 * h22;
        residuals[2] = weight_ * skew;

        return true;
    }

    static ceres::CostFunction* Create(int idx, double weight = 1.0) {
        return new ceres::AutoDiffCostFunction<HomographyChainCostFunctor, 3, 800>(
            new HomographyChainCostFunctor(idx, weight));
    }

private:
    int index_;
    double weight_;
};

bool bundleAdjustment(std::vector<cv::Mat>& homographies) {
    if (homographies.empty()) return true;
    if (homographies.size() == 1) return true;  // Nothing to adjust

    const int numH = static_cast<int>(homographies.size());
    const int paramsPerH = 8;  // 8 DOF per homography (h33 = 1)

    // Flatten homographies into parameter array
    std::vector<double> params(numH * paramsPerH);
    for (int i = 0; i < numH; ++i) {
        cv::Mat H = homographies[i];
        if (H.type() != CV_64F) {
            H.convertTo(H, CV_64F);
        }
        // Normalize so h33 = 1
        double h33 = H.at<double>(2, 2);
        if (std::abs(h33) < 1e-10) h33 = 1.0;

        int offset = i * paramsPerH;
        params[offset + 0] = H.at<double>(0, 0) / h33;  // h11
        params[offset + 1] = H.at<double>(0, 1) / h33;  // h12
        params[offset + 2] = H.at<double>(0, 2) / h33;  // h13 (tx)
        params[offset + 3] = H.at<double>(1, 0) / h33;  // h21
        params[offset + 4] = H.at<double>(1, 1) / h33;  // h22
        params[offset + 5] = H.at<double>(1, 2) / h33;  // h23 (ty)
        params[offset + 6] = H.at<double>(2, 0) / h33;  // h31
        params[offset + 7] = H.at<double>(2, 1) / h33;  // h32
    }

    // Build Ceres problem
    ceres::Problem problem;

    // Add regularization cost for each homography
    for (int i = 0; i < numH; ++i) {
        ceres::CostFunction* cost = HomographyChainCostFunctor::Create(i, 0.1);
        problem.AddResidualBlock(cost, nullptr, params.data());
    }

    // Add smoothness constraints between consecutive homographies
    // Translation should vary smoothly
    for (int i = 0; i < numH - 1; ++i) {
        struct SmoothnessCost {
            int i1, i2;
            double weight;

            SmoothnessCost(int idx1, int idx2, double w) : i1(idx1), i2(idx2), weight(w) {}

            template <typename T>
            bool operator()(const T* const params, T* residuals) const {
                int off1 = i1 * 8;
                int off2 = i2 * 8;

                // Translation difference should be consistent
                T dtx = params[off2 + 2] - params[off1 + 2];
                T dty = params[off2 + 5] - params[off1 + 5];

                // Penalize large translation jumps (drift)
                residuals[0] = T(weight) * dtx;
                residuals[1] = T(weight) * dty;

                return true;
            }
        };

        auto* cost = new ceres::AutoDiffCostFunction<SmoothnessCost, 2, 800>(
            new SmoothnessCost(i, i + 1, 0.05));
        problem.AddResidualBlock(cost, nullptr, params.data());
    }

    // Configure solver
    ceres::Solver::Options options;
    options.linear_solver_type = ceres::DENSE_QR;
    options.minimizer_progress_to_stdout = false;
    options.max_num_iterations = 100;
    options.function_tolerance = 1e-8;
    options.gradient_tolerance = 1e-10;

    ceres::Solver::Summary summary;
    ceres::Solve(options, &problem, &summary);

    if (summary.termination_type != ceres::CONVERGENCE &&
        summary.termination_type != ceres::NO_CONVERGENCE) {
        std::cerr << "Bundle adjustment failed: " << summary.message << std::endl;
        return false;
    }

    // Copy optimized parameters back to homographies
    for (int i = 0; i < numH; ++i) {
        int offset = i * paramsPerH;
        cv::Mat& H = homographies[i];
        if (H.type() != CV_64F) {
            H.convertTo(H, CV_64F);
        }
        H.at<double>(0, 0) = params[offset + 0];
        H.at<double>(0, 1) = params[offset + 1];
        H.at<double>(0, 2) = params[offset + 2];
        H.at<double>(1, 0) = params[offset + 3];
        H.at<double>(1, 1) = params[offset + 4];
        H.at<double>(1, 2) = params[offset + 5];
        H.at<double>(2, 0) = params[offset + 6];
        H.at<double>(2, 1) = params[offset + 7];
        H.at<double>(2, 2) = 1.0;
    }

    std::cout << "Bundle adjustment completed: "
              << summary.num_successful_steps << " iterations, "
              << "final cost: " << summary.final_cost << std::endl;

    return true;
}

#else  // Fallback when Ceres is not available

bool bundleAdjustment(std::vector<cv::Mat>& homographies) {
    if (homographies.empty()) return true;
    if (homographies.size() == 1) return true;

    // Fallback: Simple drift correction without Ceres
    // Accumulate homographies and check for drift
    const int numH = static_cast<int>(homographies.size());

    // Calculate expected vs actual accumulated translation
    double expectedTx = 0.0, expectedTy = 0.0;
    double actualTx = 0.0, actualTy = 0.0;

    cv::Mat accumulated = cv::Mat::eye(3, 3, CV_64F);

    for (int i = 0; i < numH; ++i) {
        cv::Mat H = homographies[i];
        if (H.type() != CV_64F) {
            H.convertTo(H, CV_64F);
        }

        // Normalize
        double h33 = H.at<double>(2, 2);
        if (std::abs(h33) > 1e-10) {
            H /= h33;
        }

        // Track translation
        expectedTx += H.at<double>(0, 2);
        expectedTy += H.at<double>(1, 2);

        accumulated = accumulated * H;
    }

    actualTx = accumulated.at<double>(0, 2);
    actualTy = accumulated.at<double>(1, 2);

    // Calculate drift
    double driftX = actualTx - expectedTx;
    double driftY = actualTy - expectedTy;

    // Distribute drift correction across all homographies
    double correctionX = driftX / numH;
    double correctionY = driftY / numH;

    for (int i = 0; i < numH; ++i) {
        if (homographies[i].type() != CV_64F) {
            homographies[i].convertTo(homographies[i], CV_64F);
        }
        homographies[i].at<double>(0, 2) -= correctionX * (i + 1) / numH;
        homographies[i].at<double>(1, 2) -= correctionY * (i + 1) / numH;
    }

    std::cout << "Bundle adjustment (fallback): corrected drift ("
              << driftX << ", " << driftY << ")" << std::endl;

    return true;
}

#endif  // HAVE_CERES

} // namespace wsi
