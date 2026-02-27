#pragma once

#include <opencv2/opencv.hpp>
#include <string>
#include <ctime>

namespace wsi {

// Forward declarations
class StitchingCanvas;
class TilePyramid;

// OME-TIFF metadata structure
struct OmeMetadata {
    // Image identification
    std::string imageName = "WSI Image";
    std::string imageDescription = "";

    // Physical dimensions (in micrometers)
    double pixelSizeX = 0.25;   // um per pixel
    double pixelSizeY = 0.25;   // um per pixel
    double pixelSizeZ = 1.0;    // um per z-slice (if applicable)

    // Acquisition info
    std::string instrumentModel = "Manual WSI Scanner";
    std::string objectiveLens = "40x";
    double magnification = 40.0;
    double numericalAperture = 0.95;

    // Channel info
    std::string channelName = "Brightfield";
    std::string illuminationType = "Transmitted";

    // Timestamp (auto-generated if empty)
    std::string acquisitionDate = "";

    // Constructor with defaults
    OmeMetadata() {
        // Generate current timestamp if not provided
        if (acquisitionDate.empty()) {
            time_t now = time(nullptr);
            char buf[32];
            strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S", localtime(&now));
            acquisitionDate = buf;
        }
    }
};

// Generate OME-XML metadata string
std::string generateOmeXml(const OmeMetadata& metadata,
                           int width, int height, int channels,
                           int bitsPerSample, int pyramidLevels);

// Write a pyramidal tiled OME-TIFF file from the stitching canvas.
// `outputPath` is the full file path for the OME-TIFF.
// `levels` is the number of pyramid levels to generate.
// Returns true on success.
bool writeOmeTiff(const std::string& outputPath,
                  const class StitchingCanvas& canvas,
                  int levels = 4);

// Write OME-TIFF with custom metadata
bool writeOmeTiff(const std::string& outputPath,
                  const class StitchingCanvas& canvas,
                  const OmeMetadata& metadata,
                  int levels = 4);

// Write SVS (Aperio-compatible) format for web viewers
// SVS is BigTIFF with JPEG tiles, widely supported by OpenSlide/QuPath/etc.
bool writeSvs(const std::string& outputPath,
              const class StitchingCanvas& canvas,
              int levels = 4,
              int jpegQuality = 92);

// Write SVS with custom metadata
bool writeSvs(const std::string& outputPath,
              const class StitchingCanvas& canvas,
              const OmeMetadata& metadata,
              int levels = 4,
              int jpegQuality = 92);

// ===== TilePyramid-based export (used by new pipeline) =====

// Write pyramidal OME-TIFF directly from TilePyramid tiles.
// Much more efficient than compositing into a single cv::Mat.
bool writeOmeTiffFromPyramid(const std::string& outputPath,
                              const TilePyramid& pyramid,
                              int levels = 4);

bool writeOmeTiffFromPyramid(const std::string& outputPath,
                              const TilePyramid& pyramid,
                              const OmeMetadata& metadata,
                              int levels = 4);

// Write SVS (Aperio-compatible) directly from TilePyramid tiles.
bool writeSvsFromPyramid(const std::string& outputPath,
                          const TilePyramid& pyramid,
                          int levels = 4,
                          int jpegQuality = 92);

bool writeSvsFromPyramid(const std::string& outputPath,
                          const TilePyramid& pyramid,
                          const OmeMetadata& metadata,
                          int levels = 4,
                          int jpegQuality = 92);

// Export TilePyramid level 0 as a single cv::Mat (composited image).
// Used for PNG/JPEG single-image export.
cv::Mat exportPyramidToMat(const TilePyramid& pyramid);

} // namespace wsi
