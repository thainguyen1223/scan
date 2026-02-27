#include "ome_tiff_writer.h"
#include "stitching_canvas.h"
#include "tile_pyramid.h"
#include "preprocess.h"
#include <tiffio.h>
#include <opencv2/imgproc.hpp>
#include <iostream>
#include <sstream>
#include <iomanip>
#include <cstdlib>
#include <ctime>

#ifndef _WIN32
#include <uuid/uuid.h>
#endif

namespace wsi {

// Helper to generate UUID
static std::string generateUUID() {
    // Use random-based UUID (works on all platforms)
    static bool seeded = false;
    if (!seeded) {
        std::srand(static_cast<unsigned int>(std::time(nullptr)));
        seeded = true;
    }

    std::stringstream ss;
    ss << std::hex << std::setfill('0');
    for (int i = 0; i < 4; ++i) ss << std::setw(2) << (std::rand() % 256);
    ss << "-";
    for (int i = 0; i < 2; ++i) ss << std::setw(2) << (std::rand() % 256);
    ss << "-4";  // Version 4 UUID
    for (int i = 0; i < 1; ++i) ss << std::setw(2) << (std::rand() % 256);
    ss << "-";
    ss << std::setw(1) << (8 + std::rand() % 4);  // Variant
    for (int i = 0; i < 1; ++i) ss << std::setw(2) << (std::rand() % 256);
    ss << "-";
    for (int i = 0; i < 6; ++i) ss << std::setw(2) << (std::rand() % 256);
    return ss.str();
}

// Helper to escape XML special characters
static std::string escapeXml(const std::string& str) {
    std::string result;
    for (char c : str) {
        switch (c) {
            case '&':  result += "&amp;";  break;
            case '<':  result += "&lt;";   break;
            case '>':  result += "&gt;";   break;
            case '"':  result += "&quot;"; break;
            case '\'': result += "&apos;"; break;
            default:   result += c;        break;
        }
    }
    return result;
}

std::string generateOmeXml(const OmeMetadata& metadata,
                           int width, int height, int channels,
                           int bitsPerSample, int pyramidLevels) {
    std::string uuid = "urn:uuid:" + generateUUID();

    // Determine pixel type based on bits per sample
    std::string pixelType;
    switch (bitsPerSample) {
        case 8:  pixelType = "uint8";  break;
        case 16: pixelType = "uint16"; break;
        case 32: pixelType = "float";  break;
        default: pixelType = "uint8";  break;
    }

    // Determine dimension order and channel semantics
    std::string dimensionOrder = "XYCZT";
    int sizeZ = 1, sizeT = 1;

    std::ostringstream xml;
    xml << std::fixed << std::setprecision(6);

    // OME-XML header
    xml << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    xml << "<OME xmlns=\"http://www.openmicroscopy.org/Schemas/OME/2016-06\"\n";
    xml << "     xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"\n";
    xml << "     xsi:schemaLocation=\"http://www.openmicroscopy.org/Schemas/OME/2016-06 ";
    xml << "http://www.openmicroscopy.org/Schemas/OME/2016-06/ome.xsd\"\n";
    xml << "     UUID=\"" << uuid << "\">\n";

    // Instrument information
    xml << "  <Instrument ID=\"Instrument:0\">\n";
    xml << "    <Microscope Manufacturer=\"PathoCam\" Model=\"" << escapeXml(metadata.instrumentModel) << "\"/>\n";
    xml << "    <Objective ID=\"Objective:0\" Model=\"" << escapeXml(metadata.objectiveLens) << "\" ";
    xml << "NominalMagnification=\"" << metadata.magnification << "\" ";
    xml << "LensNA=\"" << metadata.numericalAperture << "\"/>\n";
    xml << "  </Instrument>\n";

    // Image element (main image)
    xml << "  <Image ID=\"Image:0\" Name=\"" << escapeXml(metadata.imageName) << "\">\n";
    xml << "    <AcquisitionDate>" << metadata.acquisitionDate << "</AcquisitionDate>\n";

    if (!metadata.imageDescription.empty()) {
        xml << "    <Description>" << escapeXml(metadata.imageDescription) << "</Description>\n";
    }

    xml << "    <InstrumentRef ID=\"Instrument:0\"/>\n";
    xml << "    <ObjectiveSettings ID=\"Objective:0\"/>\n";

    // Pixels element with physical size
    xml << "    <Pixels ID=\"Pixels:0\" ";
    xml << "DimensionOrder=\"" << dimensionOrder << "\" ";
    xml << "Type=\"" << pixelType << "\" ";
    xml << "SizeX=\"" << width << "\" ";
    xml << "SizeY=\"" << height << "\" ";
    xml << "SizeZ=\"" << sizeZ << "\" ";
    xml << "SizeC=\"" << channels << "\" ";
    xml << "SizeT=\"" << sizeT << "\" ";
    xml << "PhysicalSizeX=\"" << metadata.pixelSizeX << "\" PhysicalSizeXUnit=\"µm\" ";
    xml << "PhysicalSizeY=\"" << metadata.pixelSizeY << "\" PhysicalSizeYUnit=\"µm\" ";
    xml << "PhysicalSizeZ=\"" << metadata.pixelSizeZ << "\" PhysicalSizeZUnit=\"µm\" ";
    xml << "Interleaved=\"true\" ";
    xml << "BigEndian=\"false\">\n";

    // Channel information
    for (int c = 0; c < channels; ++c) {
        std::string channelId = "Channel:0:" + std::to_string(c);
        std::string channelName;
        std::string color;

        if (channels == 3) {
            // RGB channels
            switch (c) {
                case 0: channelName = "Red";   color = "-16776961"; break;  // 0xFF0000FF (RGBA)
                case 1: channelName = "Green"; color = "-16711936"; break;  // 0x00FF00FF
                case 2: channelName = "Blue";  color = "-65536";    break;  // 0x0000FFFF
            }
        } else if (channels == 1) {
            channelName = metadata.channelName;
            color = "-1";  // White
        } else {
            channelName = "Channel " + std::to_string(c);
            color = "-1";
        }

        xml << "      <Channel ID=\"" << channelId << "\" Name=\"" << channelName << "\" ";
        xml << "SamplesPerPixel=\"1\" ";
        xml << "IlluminationType=\"" << metadata.illuminationType << "\" ";
        xml << "Color=\"" << color << "\"/>\n";
    }

    // TiffData elements for each pyramid level
    for (int lvl = 0; lvl < pyramidLevels; ++lvl) {
        int lvlWidth = width >> lvl;
        int lvlHeight = height >> lvl;
        if (lvlWidth < 1) lvlWidth = 1;
        if (lvlHeight < 1) lvlHeight = 1;

        xml << "      <TiffData IFD=\"" << lvl << "\" FirstC=\"0\" FirstT=\"0\" FirstZ=\"0\" PlaneCount=\"1\">\n";
        xml << "        <UUID FileName=\"" << escapeXml(metadata.imageName) << ".ome.tiff\">" << uuid << "</UUID>\n";
        xml << "      </TiffData>\n";
    }

    xml << "    </Pixels>\n";
    xml << "  </Image>\n";

    // StructuredAnnotations for pyramid info
    xml << "  <StructuredAnnotations>\n";
    xml << "    <XMLAnnotation ID=\"Annotation:Resolution:0\">\n";
    xml << "      <Value>\n";
    xml << "        <OriginalMetadata>\n";
    xml << "          <Key>openslide.level-count</Key>\n";
    xml << "          <Value>" << pyramidLevels << "</Value>\n";
    xml << "        </OriginalMetadata>\n";
    xml << "      </Value>\n";
    xml << "    </XMLAnnotation>\n";

    // Add pyramid level dimensions
    for (int lvl = 0; lvl < pyramidLevels; ++lvl) {
        int lvlWidth = width >> lvl;
        int lvlHeight = height >> lvl;
        if (lvlWidth < 1) lvlWidth = 1;
        if (lvlHeight < 1) lvlHeight = 1;

        xml << "    <XMLAnnotation ID=\"Annotation:Level:" << lvl << "\">\n";
        xml << "      <Value>\n";
        xml << "        <OriginalMetadata>\n";
        xml << "          <Key>openslide.level[" << lvl << "].width</Key>\n";
        xml << "          <Value>" << lvlWidth << "</Value>\n";
        xml << "        </OriginalMetadata>\n";
        xml << "        <OriginalMetadata>\n";
        xml << "          <Key>openslide.level[" << lvl << "].height</Key>\n";
        xml << "          <Value>" << lvlHeight << "</Value>\n";
        xml << "        </OriginalMetadata>\n";
        xml << "        <OriginalMetadata>\n";
        xml << "          <Key>openslide.level[" << lvl << "].downsample</Key>\n";
        xml << "          <Value>" << (1 << lvl) << "</Value>\n";
        xml << "        </OriginalMetadata>\n";
        xml << "      </Value>\n";
        xml << "    </XMLAnnotation>\n";
    }

    xml << "  </StructuredAnnotations>\n";
    xml << "</OME>\n";

    return xml.str();
}

bool writeOmeTiff(const std::string& outputPath,
                  const StitchingCanvas& canvas,
                  int levels) {
    // Use default metadata
    OmeMetadata defaultMetadata;
    return writeOmeTiff(outputPath, canvas, defaultMetadata, levels);
}

bool writeOmeTiff(const std::string& outputPath,
                  const StitchingCanvas& canvas,
                  const OmeMetadata& metadata,
                  int levels) {
    // Open TIFF file for writing
    TIFF* tif = TIFFOpen(outputPath.c_str(), "w");
    if (!tif) {
        std::cerr << "Failed to open OME-TIFF for writing: " << outputPath << std::endl;
        return false;
    }

    // Get base level image to determine dimensions for OME-XML
    cv::Mat baseLevelBgr = canvas.exportLevel(0);
    if (baseLevelBgr.empty()) {
        std::cerr << "Base level is empty, cannot write OME-TIFF" << std::endl;
        TIFFClose(tif);
        return false;
    }

    // Convert BGR (OpenCV) to RGB (TIFF standard) for correct color display
    cv::Mat baseLevel;
    cv::cvtColor(baseLevelBgr, baseLevel, cv::COLOR_BGR2RGB);

    int baseWidth = baseLevel.cols;
    int baseHeight = baseLevel.rows;
    int samplesPerPixel = baseLevel.channels();
    int bitsPerSample = static_cast<int>(baseLevel.elemSize1() * 8);

    // Generate OME-XML metadata
    std::string omeXml = generateOmeXml(metadata, baseWidth, baseHeight,
                                         samplesPerPixel, bitsPerSample, levels);

    // For each pyramid level, export the canvas and write as tiled IFD
    cv::Mat prevLevel = baseLevel;  // Track previous level for downscaling fallback
    for (int lvl = 0; lvl < levels; ++lvl) {
        cv::Mat levelImg;
        if (lvl == 0) {
            levelImg = baseLevel;
        } else {
            cv::Mat levelBgr = canvas.exportLevel(lvl);
            // If level is empty, generate by downscaling previous level
            if (levelBgr.empty() && !prevLevel.empty()) {
                cv::resize(prevLevel, levelImg, cv::Size(prevLevel.cols / 2, prevLevel.rows / 2),
                           0, 0, cv::INTER_AREA);
                std::cout << "Level " << lvl << " generated by downscaling" << std::endl;
            } else if (!levelBgr.empty()) {
                // Convert BGR to RGB
                cv::cvtColor(levelBgr, levelImg, cv::COLOR_BGR2RGB);
            }
        }

        if (levelImg.empty()) {
            if (lvl == 0) {
                std::cerr << "Base level (0) is empty, cannot write OME-TIFF" << std::endl;
                TIFFClose(tif);
                return false;
            }
            std::cerr << "Level " << lvl << " is empty and cannot be generated, skipping..." << std::endl;
            continue;
        }

        prevLevel = levelImg;  // Update for potential next level fallback

        int width = levelImg.cols;
        int height = levelImg.rows;
        int tileSize = 256; // fixed tile size

        // Set TIFF fields for this IFD
        TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, width);
        TIFFSetField(tif, TIFFTAG_IMAGELENGTH, height);
        TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, bitsPerSample);
        TIFFSetField(tif, TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_UINT);
        TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, samplesPerPixel);
        TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
        TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
        TIFFSetField(tif, TIFFTAG_COMPRESSION, COMPRESSION_LZW);
        TIFFSetField(tif, TIFFTAG_TILEWIDTH, tileSize);
        TIFFSetField(tif, TIFFTAG_TILELENGTH, tileSize);

        // Set subfile type - first IFD is full resolution, others are reduced
        if (lvl == 0) {
            TIFFSetField(tif, TIFFTAG_SUBFILETYPE, 0);
            // Add OME-XML as ImageDescription in first IFD only
            TIFFSetField(tif, TIFFTAG_IMAGEDESCRIPTION, omeXml.c_str());
            TIFFSetField(tif, TIFFTAG_SOFTWARE, "PathoCam WSI Core");
        } else {
            TIFFSetField(tif, TIFFTAG_SUBFILETYPE, FILETYPE_REDUCEDIMAGE);
        }

        // Write tiles
        tsize_t tileBufSize = TIFFTileSize(tif);
        std::vector<unsigned char> buffer(tileBufSize);

        for (uint32_t y = 0; y < static_cast<uint32_t>(height); y += tileSize) {
            for (uint32_t x = 0; x < static_cast<uint32_t>(width); x += tileSize) {
                int roiWidth = std::min(tileSize, width - static_cast<int>(x));
                int roiHeight = std::min(tileSize, height - static_cast<int>(y));
                cv::Rect roi(x, y, roiWidth, roiHeight);
                cv::Mat tile = levelImg(roi);

                // Ensure contiguous data and copy into buffer (pad if needed)
                cv::Mat padded;
                if (tile.cols != tileSize || tile.rows != tileSize) {
                    padded = cv::Mat::zeros(tileSize, tileSize, levelImg.type());
                    if (!tile.empty()) {
                        tile.copyTo(padded(cv::Rect(0, 0, tile.cols, tile.rows)));
                    }
                } else {
                    padded = tile.clone();  // Ensure contiguous memory
                }

                // Verify data is continuous before copying
                if (!padded.isContinuous()) {
                    padded = padded.clone();  // Force continuous memory layout
                }

                size_t dataSize = static_cast<size_t>(tileSize) * tileSize * samplesPerPixel * (bitsPerSample / 8);
                size_t actualDataSize = padded.total() * padded.elemSize();
                if (actualDataSize < dataSize) {
                    std::cerr << "Warning: Tile data size mismatch at (" << x << "," << y << "): expected "
                              << dataSize << ", got " << actualDataSize << std::endl;
                    // Fill buffer with zeros for safety
                    std::memset(buffer.data(), 0, buffer.size());
                }
                std::memcpy(buffer.data(), padded.data, std::min(dataSize, actualDataSize));

                if (TIFFWriteTile(tif, buffer.data(), x, y, 0, 0) < 0) {
                    std::cerr << "Failed to write tile at (" << x << "," << y << ")" << std::endl;
                    TIFFClose(tif);
                    return false;
                }
            }
        }

        // Write the directory for this level and move to next IFD
        if (!TIFFWriteDirectory(tif)) {
            std::cerr << "Failed to write TIFF directory for level " << lvl << std::endl;
            TIFFClose(tif);
            return false;
        }
    }

    TIFFClose(tif);
    std::cout << "OME-TIFF written successfully: " << outputPath << std::endl;
    return true;
}

// Generate SVS-compatible metadata string (Aperio format)
static std::string generateSvsDescription(const OmeMetadata& metadata,
                                          int width, int height,
                                          double mpp, int jpegQuality = 92) {
    std::ostringstream desc;

    // Aperio SVS format metadata — must start with "Aperio" for OpenSlide
    desc << "Aperio Image Library v12.0.15\n";
    desc << width << "x" << height;
    desc << " [0,100 " << width << "x" << (height - 100) << "]";
    desc << " (" << width << "x" << height << ")";
    desc << " JPEG/RGB Q=" << jpegQuality;
    desc << "|AppMag = " << static_cast<int>(metadata.magnification);
    desc << "|MPP = " << std::fixed << std::setprecision(4) << mpp;
    desc << "|Date = " << metadata.acquisitionDate;
    desc << "|Filename = " << metadata.imageName;
    desc << "|User = PathoCam";
    desc << "|ScanScope ID = PathoCam";
    desc << "|StripeWidth = 256";

    return desc.str();
}

bool writeSvs(const std::string& outputPath,
              const StitchingCanvas& canvas,
              int levels,
              int jpegQuality) {
    OmeMetadata defaultMetadata;
    return writeSvs(outputPath, canvas, defaultMetadata, levels, jpegQuality);
}

bool writeSvs(const std::string& outputPath,
              const StitchingCanvas& canvas,
              const OmeMetadata& metadata,
              int levels,
              int jpegQuality) {
    // Open BigTIFF file for writing (SVS uses BigTIFF for large files)
    TIFF* tif = TIFFOpen(outputPath.c_str(), "w8");  // "w8" = BigTIFF
    if (!tif) {
        std::cerr << "Failed to open SVS for writing: " << outputPath << std::endl;
        return false;
    }

    // Get base level image
    cv::Mat baseLevelBgr = canvas.exportLevel(0);
    if (baseLevelBgr.empty()) {
        std::cerr << "Base level is empty, cannot write SVS" << std::endl;
        TIFFClose(tif);
        return false;
    }

    // Convert BGR (OpenCV) to RGB (TIFF/SVS standard) for correct color display
    cv::Mat baseLevelRgb;
    cv::cvtColor(baseLevelBgr, baseLevelRgb, cv::COLOR_BGR2RGB);

    // Apply export sharpening to base level for crisp output
    cv::Mat baseLevel = sharpenForExport(baseLevelRgb);

    int baseWidth = baseLevel.cols;
    int baseHeight = baseLevel.rows;
    int samplesPerPixel = baseLevel.channels();

    // Calculate microns per pixel from metadata
    double mpp = metadata.pixelSizeX;

    // Generate SVS description
    std::string svsDesc = generateSvsDescription(metadata, baseWidth, baseHeight, mpp, jpegQuality);

    const int tileSize = 256;

    // ============================================================
    // Aperio SVS IFD layout:
    //   IFD 0 = full resolution (tiled, JPEG YCbCr)
    //   IFD 1 = thumbnail      (stripped, JPEG RGB)
    //   IFD 2+ = pyramid sub-resolution levels (tiled, JPEG YCbCr)
    // ============================================================

    // ---- IFD 0: Full resolution tiled ----
    {
        int width = baseLevel.cols;
        int height = baseLevel.rows;

        TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, width);
        TIFFSetField(tif, TIFFTAG_IMAGELENGTH, height);
        TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
        TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, samplesPerPixel);
        TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
        TIFFSetField(tif, TIFFTAG_COMPRESSION, COMPRESSION_JPEG);
        TIFFSetField(tif, TIFFTAG_JPEGQUALITY, jpegQuality);
        TIFFSetField(tif, TIFFTAG_TILEWIDTH, tileSize);
        TIFFSetField(tif, TIFFTAG_TILELENGTH, tileSize);
        TIFFSetField(tif, TIFFTAG_SUBFILETYPE, 0);
        TIFFSetField(tif, TIFFTAG_IMAGEDESCRIPTION, svsDesc.c_str());
        TIFFSetField(tif, TIFFTAG_SOFTWARE, "Aperio Image Library v12.0.15");
        TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_YCBCR);
        TIFFSetField(tif, TIFFTAG_JPEGCOLORMODE, JPEGCOLORMODE_RGB);

        tsize_t tileBufSize = TIFFTileSize(tif);
        std::vector<unsigned char> buffer(tileBufSize > 0 ? tileBufSize : tileSize * tileSize * 3);

        for (uint32_t y = 0; y < static_cast<uint32_t>(height); y += tileSize) {
            for (uint32_t x = 0; x < static_cast<uint32_t>(width); x += tileSize) {
                int roiWidth = std::min(tileSize, width - static_cast<int>(x));
                int roiHeight = std::min(tileSize, height - static_cast<int>(y));
                cv::Mat tile = baseLevel(cv::Rect(x, y, roiWidth, roiHeight));

                cv::Mat padded;
                if (tile.cols != tileSize || tile.rows != tileSize) {
                    padded = cv::Mat::zeros(tileSize, tileSize, baseLevel.type());
                    tile.copyTo(padded(cv::Rect(0, 0, tile.cols, tile.rows)));
                } else {
                    padded = tile.clone();
                }
                if (!padded.isContinuous()) padded = padded.clone();

                size_t dataSize = static_cast<size_t>(tileSize) * tileSize * samplesPerPixel;
                std::memcpy(buffer.data(), padded.data, std::min(dataSize, buffer.size()));
                if (TIFFWriteTile(tif, buffer.data(), x, y, 0, 0) < 0) {
                    std::cerr << "Failed to write SVS base tile" << std::endl;
                    TIFFClose(tif);
                    return false;
                }
            }
        }
        if (!TIFFWriteDirectory(tif)) { TIFFClose(tif); return false; }
    }

    // ---- IFD 1: Thumbnail (stripped, JPEG RGB) — MUST be second IFD ----
    {
        int thumbW = 512;
        int thumbH = static_cast<int>(512.0 * baseHeight / baseWidth);
        if (thumbH < 1) thumbH = 1;

        cv::Mat thumbnail;
        cv::resize(baseLevel, thumbnail, cv::Size(thumbW, thumbH), 0, 0, cv::INTER_AREA);
        if (!thumbnail.isContinuous()) thumbnail = thumbnail.clone();

        TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, thumbW);
        TIFFSetField(tif, TIFFTAG_IMAGELENGTH, thumbH);
        TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
        TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, samplesPerPixel);
        TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
        TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
        TIFFSetField(tif, TIFFTAG_COMPRESSION, COMPRESSION_JPEG);
        TIFFSetField(tif, TIFFTAG_JPEGQUALITY, 80);
        TIFFSetField(tif, TIFFTAG_SUBFILETYPE, FILETYPE_REDUCEDIMAGE);
        TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, thumbH);

        for (int row = 0; row < thumbH; ++row) {
            if (TIFFWriteScanline(tif, thumbnail.ptr(row), row, 0) < 0) {
                std::cerr << "Failed to write SVS thumbnail" << std::endl;
                break;
            }
        }
        if (!TIFFWriteDirectory(tif)) { TIFFClose(tif); return false; }
    }

    // ---- IFD 2+: Pyramid sub-resolution levels (tiled, JPEG YCbCr) ----
    cv::Mat prevLevel = baseLevel;
    for (int lvl = 1; lvl < levels; ++lvl) {
        int newWidth = prevLevel.cols / 2;
        int newHeight = prevLevel.rows / 2;
        if (newWidth < tileSize || newHeight < tileSize) break;

        cv::Mat levelImg;
        cv::resize(prevLevel, levelImg, cv::Size(newWidth, newHeight), 0, 0, cv::INTER_AREA);

        int width = levelImg.cols;
        int height = levelImg.rows;

        TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, width);
        TIFFSetField(tif, TIFFTAG_IMAGELENGTH, height);
        TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
        TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, samplesPerPixel);
        TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
        TIFFSetField(tif, TIFFTAG_COMPRESSION, COMPRESSION_JPEG);
        TIFFSetField(tif, TIFFTAG_JPEGQUALITY, jpegQuality);
        TIFFSetField(tif, TIFFTAG_TILEWIDTH, tileSize);
        TIFFSetField(tif, TIFFTAG_TILELENGTH, tileSize);
        TIFFSetField(tif, TIFFTAG_SUBFILETYPE, FILETYPE_REDUCEDIMAGE);
        TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_YCBCR);
        TIFFSetField(tif, TIFFTAG_JPEGCOLORMODE, JPEGCOLORMODE_RGB);

        tsize_t tileBufSize = TIFFTileSize(tif);
        std::vector<unsigned char> buffer(tileBufSize > 0 ? tileBufSize : tileSize * tileSize * 3);

        for (uint32_t y = 0; y < static_cast<uint32_t>(height); y += tileSize) {
            for (uint32_t x = 0; x < static_cast<uint32_t>(width); x += tileSize) {
                int roiWidth = std::min(tileSize, width - static_cast<int>(x));
                int roiHeight = std::min(tileSize, height - static_cast<int>(y));
                cv::Mat tile = levelImg(cv::Rect(x, y, roiWidth, roiHeight));

                cv::Mat padded;
                if (tile.cols != tileSize || tile.rows != tileSize) {
                    padded = cv::Mat::zeros(tileSize, tileSize, levelImg.type());
                    tile.copyTo(padded(cv::Rect(0, 0, tile.cols, tile.rows)));
                } else {
                    padded = tile.clone();
                }
                if (!padded.isContinuous()) padded = padded.clone();

                size_t dataSize = static_cast<size_t>(tileSize) * tileSize * samplesPerPixel;
                std::memcpy(buffer.data(), padded.data, std::min(dataSize, buffer.size()));
                if (TIFFWriteTile(tif, buffer.data(), x, y, 0, 0) < 0) {
                    std::cerr << "Failed to write SVS pyramid tile" << std::endl;
                    TIFFClose(tif);
                    return false;
                }
            }
        }
        if (!TIFFWriteDirectory(tif)) { TIFFClose(tif); return false; }
        prevLevel = levelImg;
    }

    TIFFClose(tif);
    std::cout << "SVS written successfully: " << outputPath << std::endl;
    return true;
}

// ===== TilePyramid-based export functions =====

cv::Mat exportPyramidToMat(const TilePyramid& pyramid) {
    int minX, minY, maxX, maxY;
    if (!pyramid.getWorldBounds(minX, minY, maxX, maxY)) {
        std::cerr << "Pyramid is empty, cannot export" << std::endl;
        return cv::Mat();
    }

    int width = maxX - minX;
    int height = maxY - minY;
    int tileSize = pyramid.getTileSize();

    // Memory safety check
    const long long MAX_PIXELS = 20000LL * 20000LL;
    long long totalPixels = static_cast<long long>(width) * height;
    if (totalPixels > MAX_PIXELS) {
        std::cerr << "Image too large (" << width << "x" << height << "), reducing" << std::endl;
        double scale = std::sqrt(static_cast<double>(MAX_PIXELS) / totalPixels);
        width = static_cast<int>(width * scale);
        height = static_cast<int>(height * scale);
    }

    cv::Mat result;
    try {
        result = cv::Mat::zeros(height, width, CV_8UC3);
    } catch (...) {
        std::cerr << "Failed to allocate " << width << "x" << height << " image" << std::endl;
        return cv::Mat();
    }

    int minCol = minX / tileSize;
    int minRow = minY / tileSize;

    pyramid.iterateTiles(0, [&](int col, int row, const cv::Mat& tile) {
        if (tile.empty()) return;
        int x = (col - minCol) * tileSize;
        int y = (row - minRow) * tileSize;
        if (x < 0 || y < 0 || x >= width || y >= height) return;

        int roiW = std::min(tileSize, width - x);
        int roiH = std::min(tileSize, height - y);
        cv::Rect srcRoi(0, 0, std::min(roiW, tile.cols), std::min(roiH, tile.rows));
        cv::Rect dstRoi(x, y, srcRoi.width, srcRoi.height);
        tile(srcRoi).copyTo(result(dstRoi));
    });

    return result;
}

// Helper: write a single pyramid level from TilePyramid to TIFF (tiled)
static bool writePyramidLevelToTiff(TIFF* tif, const TilePyramid& pyramid, int level,
                                     int tileSize, bool isFirst,
                                     const std::string& omeXml = "",
                                     int compression = COMPRESSION_LZW,
                                     int jpegQuality = 92,
                                     bool isSvs = false) {
    int minCol, minRow, maxCol, maxRow;
    if (!pyramid.getBounds(level, minCol, minRow, maxCol, maxRow)) {
        std::cerr << "No tiles at level " << level << std::endl;
        return false;
    }

    int width = (maxCol - minCol + 1) * tileSize;
    int height = (maxRow - minRow + 1) * tileSize;

    TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, width);
    TIFFSetField(tif, TIFFTAG_IMAGELENGTH, height);
    TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
    TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 3);
    TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
    TIFFSetField(tif, TIFFTAG_TILEWIDTH, tileSize);
    TIFFSetField(tif, TIFFTAG_TILELENGTH, tileSize);

    if (compression == COMPRESSION_JPEG) {
        TIFFSetField(tif, TIFFTAG_COMPRESSION, COMPRESSION_JPEG);
        TIFFSetField(tif, TIFFTAG_JPEGQUALITY, jpegQuality);
        TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_YCBCR);
        TIFFSetField(tif, TIFFTAG_JPEGCOLORMODE, JPEGCOLORMODE_RGB);
    } else {
        TIFFSetField(tif, TIFFTAG_COMPRESSION, COMPRESSION_LZW);
        TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
    }

    if (isFirst) {
        TIFFSetField(tif, TIFFTAG_SUBFILETYPE, 0);
        if (!omeXml.empty()) {
            TIFFSetField(tif, TIFFTAG_IMAGEDESCRIPTION, omeXml.c_str());
        }
        TIFFSetField(tif, TIFFTAG_SOFTWARE, isSvs ? "Aperio Image Library v12.0.15" : "PathoCam WSI Core");
    } else {
        TIFFSetField(tif, TIFFTAG_SUBFILETYPE, FILETYPE_REDUCEDIMAGE);
    }

    // Apply export sharpening only to level 0 (full resolution)
    bool applySharpening = (level == 0 && isSvs);

    tsize_t tileBufSize = TIFFTileSize(tif);
    std::vector<unsigned char> buffer(tileBufSize > 0 ? tileBufSize : tileSize * tileSize * 3);

    // Write tiles in row-major order
    for (int row = minRow; row <= maxRow; ++row) {
        for (int col = minCol; col <= maxCol; ++col) {
            const cv::Mat& tile = pyramid.getTile(level, col, row);

            // Sharpen tile for export (level 0 only)
            cv::Mat processedTile;
            if (applySharpening && !tile.empty()) {
                processedTile = sharpenForExport(tile);
            } else {
                processedTile = tile;
            }

            // Convert BGR to RGB
            cv::Mat rgbTile;
            if (!processedTile.empty() && processedTile.cols == tileSize && processedTile.rows == tileSize) {
                cv::cvtColor(processedTile, rgbTile, cv::COLOR_BGR2RGB);
            } else if (!processedTile.empty()) {
                cv::Mat padded = cv::Mat::zeros(tileSize, tileSize, CV_8UC3);
                processedTile.copyTo(padded(cv::Rect(0, 0, processedTile.cols, processedTile.rows)));
                cv::cvtColor(padded, rgbTile, cv::COLOR_BGR2RGB);
            } else {
                rgbTile = cv::Mat::zeros(tileSize, tileSize, CV_8UC3);
            }

            if (!rgbTile.isContinuous()) rgbTile = rgbTile.clone();

            size_t dataSize = static_cast<size_t>(tileSize) * tileSize * 3;
            std::memcpy(buffer.data(), rgbTile.data, std::min(dataSize, buffer.size()));

            uint32_t x = static_cast<uint32_t>((col - minCol) * tileSize);
            uint32_t y = static_cast<uint32_t>((row - minRow) * tileSize);

            if (TIFFWriteTile(tif, buffer.data(), x, y, 0, 0) < 0) {
                std::cerr << "Failed to write tile at (" << x << "," << y << ") level " << level << std::endl;
                return false;
            }
        }
    }

    if (!TIFFWriteDirectory(tif)) {
        std::cerr << "Failed to write TIFF directory for level " << level << std::endl;
        return false;
    }

    return true;
}

bool writeOmeTiffFromPyramid(const std::string& outputPath,
                              const TilePyramid& pyramid,
                              int levels) {
    OmeMetadata defaultMetadata;
    return writeOmeTiffFromPyramid(outputPath, pyramid, defaultMetadata, levels);
}

bool writeOmeTiffFromPyramid(const std::string& outputPath,
                              const TilePyramid& pyramid,
                              const OmeMetadata& metadata,
                              int levels) {
    if (pyramid.isEmpty()) {
        std::cerr << "Pyramid is empty, cannot write OME-TIFF" << std::endl;
        return false;
    }

    TIFF* tif = TIFFOpen(outputPath.c_str(), "w8");
    if (!tif) {
        std::cerr << "Failed to open OME-TIFF for writing: " << outputPath << std::endl;
        return false;
    }

    int tileSize = pyramid.getTileSize();
    int minCol, minRow, maxCol, maxRow;
    pyramid.getBounds(0, minCol, minRow, maxCol, maxRow);
    int baseWidth = (maxCol - minCol + 1) * tileSize;
    int baseHeight = (maxRow - minRow + 1) * tileSize;

    // Clamp levels to what the pyramid actually has
    int actualLevels = std::min(levels, TilePyramid::MAX_LEVELS);
    for (int lvl = actualLevels - 1; lvl >= 1; --lvl) {
        if (pyramid.tileCount(lvl) == 0) actualLevels = lvl;
    }
    if (actualLevels < 1) actualLevels = 1;

    std::string omeXml = generateOmeXml(metadata, baseWidth, baseHeight, 3, 8, actualLevels);

    std::cout << "Writing OME-TIFF: " << baseWidth << "x" << baseHeight
              << ", " << actualLevels << " levels, " << pyramid.tileCount(0) << " tiles" << std::endl;

    for (int lvl = 0; lvl < actualLevels; ++lvl) {
        if (pyramid.tileCount(lvl) == 0) {
            std::cout << "Level " << lvl << " has no tiles, stopping" << std::endl;
            break;
        }
        std::string xml = (lvl == 0) ? omeXml : "";
        if (!writePyramidLevelToTiff(tif, pyramid, lvl, tileSize, (lvl == 0), xml)) {
            TIFFClose(tif);
            return false;
        }
        std::cout << "  Level " << lvl << " written (" << pyramid.tileCount(lvl) << " tiles)" << std::endl;
    }

    TIFFClose(tif);
    std::cout << "OME-TIFF written successfully: " << outputPath << std::endl;
    return true;
}

bool writeSvsFromPyramid(const std::string& outputPath,
                          const TilePyramid& pyramid,
                          int levels,
                          int jpegQuality) {
    OmeMetadata defaultMetadata;
    return writeSvsFromPyramid(outputPath, pyramid, defaultMetadata, levels, jpegQuality);
}

bool writeSvsFromPyramid(const std::string& outputPath,
                          const TilePyramid& pyramid,
                          const OmeMetadata& metadata,
                          int levels,
                          int jpegQuality) {
    if (pyramid.isEmpty()) {
        std::cerr << "Pyramid is empty, cannot write SVS" << std::endl;
        return false;
    }

    TIFF* tif = TIFFOpen(outputPath.c_str(), "w8");
    if (!tif) {
        std::cerr << "Failed to open SVS for writing: " << outputPath << std::endl;
        return false;
    }

    int tileSize = pyramid.getTileSize();
    int minCol, minRow, maxCol, maxRow;
    pyramid.getBounds(0, minCol, minRow, maxCol, maxRow);
    int baseWidth = (maxCol - minCol + 1) * tileSize;
    int baseHeight = (maxRow - minRow + 1) * tileSize;

    double mpp = metadata.pixelSizeX;
    std::string svsDesc = generateSvsDescription(metadata, baseWidth, baseHeight, mpp, jpegQuality);

    // Clamp levels
    int actualLevels = std::min(levels, TilePyramid::MAX_LEVELS);
    for (int lvl = actualLevels - 1; lvl >= 1; --lvl) {
        if (pyramid.tileCount(lvl) == 0) actualLevels = lvl;
    }
    if (actualLevels < 1) actualLevels = 1;

    std::cout << "Writing SVS: " << baseWidth << "x" << baseHeight
              << ", " << actualLevels << " levels, JPEG Q=" << jpegQuality << std::endl;

    // ============================================================
    // Aperio SVS IFD layout:
    //   IFD 0 = full resolution (tiled, JPEG YCbCr)
    //   IFD 1 = thumbnail      (stripped, JPEG RGB)
    //   IFD 2+ = pyramid sub-resolution levels (tiled, JPEG YCbCr)
    // ============================================================

    // ---- IFD 0: Full resolution (level 0) ----
    if (pyramid.tileCount(0) > 0) {
        if (!writePyramidLevelToTiff(tif, pyramid, 0, tileSize, true, svsDesc,
                                      COMPRESSION_JPEG, jpegQuality, true)) {
            TIFFClose(tif);
            return false;
        }
        std::cout << "  Level 0 written (" << pyramid.tileCount(0) << " tiles)" << std::endl;
    }

    // ---- IFD 1: Thumbnail (stripped, JPEG RGB) ----
    {
        int thumbW = 512;
        int thumbH = std::max(1, static_cast<int>(512.0 * baseHeight / baseWidth));

        // Compose thumbnail from level-0 tiles
        cv::Mat thumbCanvas = cv::Mat::zeros(baseHeight, baseWidth, CV_8UC3);
        pyramid.iterateTiles(0, [&](int col, int row, const cv::Mat& tile) {
            if (tile.empty()) return;
            int x = (col - minCol) * tileSize;
            int y = (row - minRow) * tileSize;
            if (x < 0 || y < 0 || x >= baseWidth || y >= baseHeight) return;
            int roiW = std::min(tileSize, baseWidth - x);
            int roiH = std::min(tileSize, baseHeight - y);
            cv::Rect srcRoi(0, 0, std::min(roiW, tile.cols), std::min(roiH, tile.rows));
            cv::Rect dstRoi(x, y, srcRoi.width, srcRoi.height);
            tile(srcRoi).copyTo(thumbCanvas(dstRoi));
        });

        cv::Mat thumbnail;
        cv::resize(thumbCanvas, thumbnail, cv::Size(thumbW, thumbH), 0, 0, cv::INTER_AREA);
        // Convert BGR to RGB
        cv::cvtColor(thumbnail, thumbnail, cv::COLOR_BGR2RGB);
        if (!thumbnail.isContinuous()) thumbnail = thumbnail.clone();

        TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, thumbW);
        TIFFSetField(tif, TIFFTAG_IMAGELENGTH, thumbH);
        TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
        TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 3);
        TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
        TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
        TIFFSetField(tif, TIFFTAG_COMPRESSION, COMPRESSION_JPEG);
        TIFFSetField(tif, TIFFTAG_JPEGQUALITY, 80);
        TIFFSetField(tif, TIFFTAG_SUBFILETYPE, FILETYPE_REDUCEDIMAGE);
        TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, thumbH);

        for (int r = 0; r < thumbH; ++r) {
            if (TIFFWriteScanline(tif, thumbnail.ptr(r), r, 0) < 0) {
                std::cerr << "Failed to write SVS thumbnail" << std::endl;
                break;
            }
        }
        if (!TIFFWriteDirectory(tif)) { TIFFClose(tif); return false; }
        std::cout << "  Thumbnail written (" << thumbW << "x" << thumbH << ")" << std::endl;
    }

    // ---- IFD 2+: Pyramid sub-resolution levels ----
    for (int lvl = 1; lvl < actualLevels; ++lvl) {
        if (pyramid.tileCount(lvl) == 0) break;
        if (!writePyramidLevelToTiff(tif, pyramid, lvl, tileSize, false, "",
                                      COMPRESSION_JPEG, jpegQuality, true)) {
            TIFFClose(tif);
            return false;
        }
        std::cout << "  Level " << lvl << " written (" << pyramid.tileCount(lvl) << " tiles)" << std::endl;
    }

    TIFFClose(tif);
    std::cout << "SVS written successfully: " << outputPath << std::endl;
    return true;
}

} // namespace wsi
