cmake_minimum_required(VERSION 3.15)
project(wsi_core LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Fetch nlohmann/json for JSON parsing (LandingMed format support)
include(FetchContent)
FetchContent_Declare(
    json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
)
FetchContent_MakeAvailable(json)

# Find OpenCV (with optional CUDA)
find_package(OpenCV REQUIRED)

# Find Ceres Solver for bundle adjustment
find_package(Ceres QUIET)
if(Ceres_FOUND)
    message(STATUS "Ceres Solver found - Bundle adjustment enabled")
    add_definitions(-DHAVE_CERES)
else()
    message(WARNING "Ceres Solver not found - Bundle adjustment will use fallback")
endif()

# Find libtiff for OME-TIFF writing
find_package(TIFF REQUIRED)

# Find AWS SDK (optional)
find_package(AWSSDK QUIET COMPONENTS s3)
if(AWSSDK_FOUND)
    message(STATUS "AWS SDK found - Cloud upload enabled")
    add_definitions(-DHAVE_AWS_SDK)
else()
    message(WARNING "AWS SDK not found - Cloud upload will be limited")
endif()

# Find libcurl for fallback HTTP upload
find_package(CURL REQUIRED)
if(CURL_FOUND)
    message(STATUS "libcurl found - fallback Cloud upload enabled")
    add_definitions(-DHAVE_CURL)
else()
    message(WARNING "libcurl not found - Cloud upload will be unavailable")
endif()

# Find OpenSSL for crypto operations
find_package(OpenSSL REQUIRED)

add_library(wsi_core
    src/camera_acquisition.cpp
    src/preprocess.cpp
    src/feature_extraction.cpp
    src/registration.cpp
    src/stitching_canvas.cpp
    src/blending.cpp
    src/ome_tiff_writer.cpp
    src/roi_processor.cpp
    src/scan_controller.cpp
    src/manual_stitcher.cpp
    src/landingmed_importer.cpp
    src/grbl_stage.cpp
)

target_include_directories(wsi_core PUBLIC include)

target_link_libraries(wsi_core PUBLIC
    ${OpenCV_LIBS}
    TIFF::TIFF
    OpenSSL::SSL
    OpenSSL::Crypto
    CURL::libcurl
    nlohmann_json::nlohmann_json
)

# Link Ceres if available
if(Ceres_FOUND)
    target_link_libraries(wsi_core PUBLIC Ceres::ceres)
endif()

# Link AWS SDK if available
if(AWSSDK_FOUND)
    target_link_libraries(wsi_core PUBLIC ${AWSSDK_LINK_LIBRARIES})
endif()

# Export a C API header
install(TARGETS wsi_core DESTINATION lib)
install(DIRECTORY include/ DESTINATION include)
