cmake_minimum_required(VERSION 3.15)
project(wsi_core LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# nlohmann/json for JSON parsing (LandingMed format support)
# Vendored locally under libs/nlohmann_json — avoids depending on GitHub being
# reachable at configure time (FetchContent's URL download was unreliable).
include(FetchContent)
FetchContent_Declare(
    json
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../libs/nlohmann_json
)
FetchContent_MakeAvailable(json)

# Find Qt6 Core (needed by StitcherPipeline which inherits QObject)
find_package(Qt6 REQUIRED COMPONENTS Core)
set(CMAKE_AUTOMOC ON)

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

# ToupTek Camera SDK
set(TOUPCAM_SDK_DIR "${CMAKE_SOURCE_DIR}/libs/toupcam")
if(EXISTS "${TOUPCAM_SDK_DIR}/include/toupcam.h")
    message(STATUS "ToupTek SDK found - ToupCam support enabled")
    set(TOUPCAM_FOUND TRUE)
    # Note: HAVE_TOUPCAM is added via target_compile_definitions below (PUBLIC)
    # This ensures dependent targets (like wsi_gui) also get the definition
else()
    message(WARNING "ToupTek SDK not found - ToupCam support disabled")
    set(TOUPCAM_FOUND FALSE)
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

set(WSI_CORE_SOURCES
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
    # New pipeline (Phase 1-4)
    src/tile_pyramid.cpp
    src/tile_blender.cpp
    src/phase_correlator.cpp
    src/stitcher_pipeline.cpp
    # Header with Q_OBJECT (must be listed for AUTOMOC)
    include/stitcher_pipeline.h
)

# Add ToupCam source if SDK is available
if(TOUPCAM_FOUND)
    list(APPEND WSI_CORE_SOURCES src/toupcam_acquisition.cpp)
endif()

add_library(wsi_core ${WSI_CORE_SOURCES})

target_include_directories(wsi_core PUBLIC include)

# Add ToupCam include directory and compile definition
if(TOUPCAM_FOUND)
    target_include_directories(wsi_core PUBLIC "${TOUPCAM_SDK_DIR}/include")
    # Use PUBLIC so that dependent targets (wsi_gui) also get HAVE_TOUPCAM defined
    target_compile_definitions(wsi_core PUBLIC HAVE_TOUPCAM)
endif()

target_link_libraries(wsi_core PUBLIC
    Qt6::Core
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

# Link ToupCam SDK if available
if(TOUPCAM_FOUND)
    target_link_libraries(wsi_core PUBLIC "${TOUPCAM_SDK_DIR}/lib/toupcam.lib")
endif()

# Export a C API header
install(TARGETS wsi_core DESTINATION lib)
install(DIRECTORY include/ DESTINATION include)
