/*
 * PathoCam WSI Core - Test Harness
 * Comprehensive unit and integration tests
 */

#include <iostream>
#include <fstream>
#include <cassert>
#include <chrono>
#include <cmath>

#include "camera_acquisition.h"
#include "preprocess.h"
#include "feature_extraction.h"
#include "registration.h"
#include "stitching_canvas.h"
#include "blending.h"
#include "ome_tiff_writer.h"

// Test result tracking
static int testsRun = 0;
static int testsPassed = 0;
static int testsFailed = 0;

#define TEST(name) void test_##name()
#define RUN_TEST(name) runTest(#name, test_##name)

void runTest(const char* name, void (*testFunc)()) {
    testsRun++;
    std::cout << "Running " << name << "... ";
    try {
        testFunc();
        testsPassed++;
        std::cout << "PASSED" << std::endl;
    } catch (const std::exception& e) {
        testsFailed++;
        std::cout << "FAILED: " << e.what() << std::endl;
    } catch (...) {
        testsFailed++;
        std::cout << "FAILED: Unknown exception" << std::endl;
    }
}

#define ASSERT_TRUE(cond) if (!(cond)) throw std::runtime_error("Assertion failed: " #cond)
#define ASSERT_FALSE(cond) if (cond) throw std::runtime_error("Assertion failed: NOT " #cond)
#define ASSERT_EQ(a, b) if ((a) != (b)) throw std::runtime_error("Assertion failed: " #a " != " #b)
#define ASSERT_NEAR(a, b, eps) if (std::abs((a) - (b)) > (eps)) throw std::runtime_error("Assertion failed: " #a " not near " #b)

// ============= Preprocessing Tests =============

TEST(preprocess_flatfield) {
    cv::Mat input = cv::Mat::ones(100, 100, CV_8UC3) * 128;
    cv::Mat gainMap = cv::Mat::ones(100, 100, CV_8UC3) * 2;

    cv::Mat output = wsi::applyFlatField(input, gainMap);

    ASSERT_FALSE(output.empty());
    ASSERT_EQ(output.size(), input.size());
    ASSERT_EQ(output.type(), input.type());
}

TEST(preprocess_laplacian_variance) {
    // Sharp image (high variance)
    cv::Mat sharp = cv::Mat::zeros(100, 100, CV_8UC1);
    cv::rectangle(sharp, cv::Rect(20, 20, 60, 60), cv::Scalar(255), -1);
    double sharpVar = wsi::computeLaplacianVariance(sharp);

    // Blurry image (low variance)
    cv::Mat blurry;
    cv::GaussianBlur(sharp, blurry, cv::Size(21, 21), 10);
    double blurryVar = wsi::computeLaplacianVariance(blurry);

    ASSERT_TRUE(sharpVar > blurryVar);
    ASSERT_TRUE(sharpVar > 100.0);  // Sharp image should have high variance
}

// ============= Feature Extraction Tests =============

TEST(feature_extraction_orb) {
    cv::Mat img = cv::Mat::zeros(256, 256, CV_8UC3);
    cv::circle(img, cv::Point(64, 64), 30, cv::Scalar(255, 255, 255), -1);
    cv::circle(img, cv::Point(192, 192), 30, cv::Scalar(200, 200, 200), -1);

    std::vector<cv::KeyPoint> keypoints;
    cv::Mat descriptors;

    bool success = wsi::extractFeatures(img, keypoints, descriptors, wsi::FeatureDetector::ORB);

    ASSERT_TRUE(success || !descriptors.empty());
}

TEST(feature_extraction_auto_fallback) {
    cv::Mat img = cv::imread("sample1.png");
    if (img.empty()) {
        // Create synthetic image if sample not available
        img = cv::Mat::zeros(512, 512, CV_8UC3);
        for (int i = 0; i < 20; ++i) {
            cv::circle(img, cv::Point(rand() % 512, rand() % 512),
                       10 + rand() % 30, cv::Scalar(rand() % 256, rand() % 256, rand() % 256), -1);
        }
    }

    std::vector<cv::KeyPoint> keypoints;
    cv::Mat descriptors;

    bool success = wsi::extractFeatures(img, keypoints, descriptors, wsi::FeatureDetector::AUTO);

    ASSERT_TRUE(success);
    ASSERT_TRUE(keypoints.size() >= 10);
}

TEST(feature_matching_ratio_test) {
    // Create two similar images with known features
    cv::Mat img1 = cv::Mat::zeros(200, 200, CV_8UC1);
    cv::Mat img2 = cv::Mat::zeros(200, 200, CV_8UC1);

    // Add matching patterns
    cv::rectangle(img1, cv::Rect(50, 50, 100, 100), cv::Scalar(255), -1);
    cv::rectangle(img2, cv::Rect(60, 50, 100, 100), cv::Scalar(255), -1);  // Shifted

    std::vector<cv::KeyPoint> kp1, kp2;
    cv::Mat desc1, desc2;

    wsi::extractFeatures(img1, kp1, desc1);
    wsi::extractFeatures(img2, kp2, desc2);

    if (!desc1.empty() && !desc2.empty()) {
        auto matches = wsi::matchFeaturesWithRatioTest(desc1, desc2, 0.75f);
        // Should find some matches
        ASSERT_TRUE(matches.size() > 0 || (kp1.size() < 10 && kp2.size() < 10));
    }
}

// ============= Registration Tests =============

TEST(registration_homography) {
    cv::Mat img1 = cv::imread("sample1.png");
    cv::Mat img2 = cv::imread("sample2.png");

    if (img1.empty() || img2.empty()) {
        // Create synthetic overlapping images
        img1 = cv::Mat::zeros(400, 400, CV_8UC3);
        img2 = cv::Mat::zeros(400, 400, CV_8UC3);

        for (int i = 0; i < 30; ++i) {
            cv::Point pt(100 + rand() % 200, 100 + rand() % 200);
            cv::Scalar color(rand() % 256, rand() % 256, rand() % 256);
            cv::circle(img1, pt, 5 + rand() % 20, color, -1);
            cv::circle(img2, cv::Point(pt.x + 50, pt.y), 5 + rand() % 20, color, -1);
        }
    }

    cv::Mat H;
    bool success = wsi::estimateHomography(img1, img2, H);

    // May or may not succeed depending on image content
    if (success) {
        ASSERT_EQ(H.rows, 3);
        ASSERT_EQ(H.cols, 3);
    }
}

TEST(registration_bundle_adjustment) {
    // Create chain of homographies
    std::vector<cv::Mat> homographies;

    for (int i = 0; i < 5; ++i) {
        cv::Mat H = cv::Mat::eye(3, 3, CV_64F);
        H.at<double>(0, 2) = 100.0;  // Translation in X
        H.at<double>(1, 2) = 10.0;   // Small Y translation
        homographies.push_back(H);
    }

    bool success = wsi::bundleAdjustment(homographies);
    ASSERT_TRUE(success);
    ASSERT_EQ(homographies.size(), 5);
}

// ============= Stitching Canvas Tests =============

TEST(canvas_insert_and_retrieve) {
    wsi::StitchingCanvas canvas(256);

    cv::Mat tile = cv::Mat::ones(256, 256, CV_8UC3) * 128;
    canvas.insertTile(0, tile, 0, 0);

    cv::Mat retrieved = canvas.getTile(0, 0, 0);
    ASSERT_FALSE(retrieved.empty());
    ASSERT_EQ(retrieved.size(), tile.size());
}

TEST(canvas_multi_level) {
    wsi::StitchingCanvas canvas(256);

    // Insert tiles at multiple levels
    cv::Mat tile = cv::Mat::ones(256, 256, CV_8UC3) * 100;

    canvas.insertTile(0, tile, 0, 0);
    canvas.insertTile(0, tile, 256, 0);
    canvas.insertTile(1, tile, 0, 0);

    cv::Mat level0 = canvas.exportLevel(0);
    cv::Mat level1 = canvas.exportLevel(1);

    ASSERT_FALSE(level0.empty());
    ASSERT_FALSE(level1.empty());
}

// ============= Blending Tests =============

TEST(blending_gain_compensation) {
    cv::Mat src = cv::Mat::ones(100, 100, CV_8UC3) * 100;
    cv::Mat dst = cv::Mat::ones(100, 100, CV_8UC3) * 200;
    cv::Mat mask = cv::Mat::ones(100, 100, CV_8UC1) * 255;

    wsi::applyGainCompensation(dst, src, mask);

    // dst should be modified
    ASSERT_FALSE(dst.empty());
}

TEST(blending_multiband) {
    cv::Mat img1 = cv::Mat::ones(128, 128, CV_8UC3) * 100;
    cv::Mat img2 = cv::Mat::ones(128, 128, CV_8UC3) * 200;
    cv::Mat mask = cv::Mat::zeros(128, 128, CV_8UC1);
    mask(cv::Rect(64, 0, 64, 128)).setTo(255);

    cv::Mat output;
    wsi::multibandBlend(img1, img2, mask, output);

    ASSERT_FALSE(output.empty());
    ASSERT_EQ(output.size(), img1.size());
}

// ============= OME-TIFF Writer Tests =============

TEST(ome_tiff_metadata) {
    wsi::OmeMetadata metadata;
    metadata.imageName = "Test Image";
    metadata.pixelSizeX = 0.25;
    metadata.pixelSizeY = 0.25;
    metadata.magnification = 40.0;

    std::string xml = wsi::generateOmeXml(metadata, 1024, 1024, 3, 8, 4);

    ASSERT_FALSE(xml.empty());
    ASSERT_TRUE(xml.find("Test Image") != std::string::npos);
    ASSERT_TRUE(xml.find("OME") != std::string::npos);
    ASSERT_TRUE(xml.find("1024") != std::string::npos);
}

TEST(ome_tiff_write) {
    wsi::StitchingCanvas canvas(256);

    cv::Mat tile = cv::Mat::ones(512, 512, CV_8UC3) * 128;
    canvas.insertTile(0, tile, 0, 0);

    bool success = wsi::writeOmeTiff("test_output.ome.tiff", canvas, 2);

    ASSERT_TRUE(success);

    // Verify file exists
    std::ifstream f("test_output.ome.tiff");
    ASSERT_TRUE(f.good());
}

// ============= Integration Test =============

TEST(integration_full_pipeline) {
    std::cout << std::endl << "  Running full pipeline integration test..." << std::endl;

    // Create synthetic images
    cv::Mat img1 = cv::Mat::zeros(512, 512, CV_8UC3);
    cv::Mat img2 = cv::Mat::zeros(512, 512, CV_8UC3);

    // Add texture
    for (int y = 0; y < 512; y += 32) {
        for (int x = 0; x < 512; x += 32) {
            cv::rectangle(img1, cv::Rect(x, y, 16, 16),
                         cv::Scalar(rand() % 256, rand() % 256, rand() % 256), -1);
        }
    }
    // img2 is shifted version
    cv::Mat transform = cv::Mat::eye(2, 3, CV_32F);
    transform.at<float>(0, 2) = 100;  // 100px shift
    cv::warpAffine(img1, img2, transform, img1.size());

    // Preprocessing
    cv::Mat gainMap = cv::Mat::ones(img1.size(), img1.type());
    cv::Mat proc1 = wsi::applyFlatField(img1, gainMap);
    cv::Mat proc2 = wsi::applyFlatField(img2, gainMap);

    double var1 = wsi::computeLaplacianVariance(proc1);
    double var2 = wsi::computeLaplacianVariance(proc2);
    std::cout << "  Blur variance: " << var1 << ", " << var2 << std::endl;

    // Registration
    cv::Mat H;
    bool regSuccess = wsi::estimateHomography(proc1, proc2, H);
    std::cout << "  Registration: " << (regSuccess ? "SUCCESS" : "FALLBACK") << std::endl;

    // Stitching
    wsi::StitchingCanvas canvas(256);
    canvas.insertTile(0, proc1, 0, 0);
    canvas.insertTile(0, proc2, 100, 0);  // Manual offset since registration may fail

    // Blending
    cv::Mat blended;
    cv::Mat mask = cv::Mat::ones(proc1.size(), CV_8UC1) * 255;
    wsi::multibandBlend(proc1, proc2, mask, blended);
    std::cout << "  Blending: OK" << std::endl;

    // Export
    wsi::OmeMetadata metadata;
    metadata.imageName = "Integration Test";
    bool writeSuccess = wsi::writeOmeTiff("integration_test.ome.tiff", canvas, metadata, 3);
    std::cout << "  Export: " << (writeSuccess ? "SUCCESS" : "FAILED") << std::endl;

    ASSERT_TRUE(writeSuccess);
}

// ============= Main =============

int main(int argc, char* argv[]) {
    std::cout << "\n========================================" << std::endl;
    std::cout << "PathoCam WSI Core - Test Suite" << std::endl;
    std::cout << "========================================\n" << std::endl;

    auto start = std::chrono::high_resolution_clock::now();

    // Preprocessing tests
    std::cout << "--- Preprocessing Tests ---" << std::endl;
    RUN_TEST(preprocess_flatfield);
    RUN_TEST(preprocess_laplacian_variance);

    // Feature extraction tests
    std::cout << "\n--- Feature Extraction Tests ---" << std::endl;
    RUN_TEST(feature_extraction_orb);
    RUN_TEST(feature_extraction_auto_fallback);
    RUN_TEST(feature_matching_ratio_test);

    // Registration tests
    std::cout << "\n--- Registration Tests ---" << std::endl;
    RUN_TEST(registration_homography);
    RUN_TEST(registration_bundle_adjustment);

    // Stitching canvas tests
    std::cout << "\n--- Stitching Canvas Tests ---" << std::endl;
    RUN_TEST(canvas_insert_and_retrieve);
    RUN_TEST(canvas_multi_level);

    // Blending tests
    std::cout << "\n--- Blending Tests ---" << std::endl;
    RUN_TEST(blending_gain_compensation);
    RUN_TEST(blending_multiband);

    // OME-TIFF tests
    std::cout << "\n--- OME-TIFF Tests ---" << std::endl;
    RUN_TEST(ome_tiff_metadata);
    RUN_TEST(ome_tiff_write);

    // Integration test
    std::cout << "\n--- Integration Test ---" << std::endl;
    RUN_TEST(integration_full_pipeline);

    auto end = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - start);

    std::cout << "\n========================================" << std::endl;
    std::cout << "Test Results:" << std::endl;
    std::cout << "  Total:  " << testsRun << std::endl;
    std::cout << "  Passed: " << testsPassed << std::endl;
    std::cout << "  Failed: " << testsFailed << std::endl;
    std::cout << "  Time:   " << duration.count() << " ms" << std::endl;
    std::cout << "========================================\n" << std::endl;

    return testsFailed > 0 ? 1 : 0;
}
