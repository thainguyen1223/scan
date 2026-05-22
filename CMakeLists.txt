cmake_minimum_required(VERSION 3.16)
project(ABTScanner VERSION 2.0.0 LANGUAGES CXX)
# Disable Vulkan detection (not needed)
set(Vulkan_FOUND OFF CACHE BOOL "Disable Vulkan" FORCE)
set(Vulkan_INCLUDE_DIR "" CACHE PATH "Vulkan include dir" FORCE)
set(Vulkan_LIBRARY "" CACHE FILEPATH "Vulkan library" FORCE)

set(CMAKE_CXX_STANDARD 17)
# Set OpenCV_DIR from environment if not already set via command line
if(NOT OpenCV_DIR AND DEFINED ENV{OPENCV_PATH})
    set(OpenCV_DIR "$ENV{OPENCV_PATH}\\x64\\vc16")
endif()
# Disable CUDA in OpenCV if present
set(OpenCV_CUDA OFF CACHE BOOL "Disable OpenCV CUDA" FORCE)

# ================= C++ OPTIMIZATIONS FOR SCANNER =================
# Default to Release mode if not specified (crucial for performance)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE "Release" CACHE STRING "Choose the type of build." FORCE)
endif()

# Hardware accelerations (AVX2, Multi-threading, Fast Math)
if(MSVC)
    message(STATUS "Configuring MSVC optimizations: AVX2, /fp:fast, /MP")
    add_compile_options(/O2 /Ob2 /Oi /Ot /arch:AVX2 /fp:fast /MP)
else()
    message(STATUS "Configuring GCC/Clang optimizations: -O3, -march=native")
    add_compile_options(-O3 -march=native -ffast-math)
endif()

# Enable OpenMP for parallel processing if available
find_package(OpenMP QUIET)
if(OpenMP_CXX_FOUND)
    message(STATUS "OpenMP found - Multi-threading enabled")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${OpenMP_CXX_FLAGS}")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} ${OpenMP_EXE_LINKER_FLAGS}")
    add_definitions(-DHAVE_OPENMP)
endif()
# =================================================================

# Build options
option(BUILD_GUI "Build Qt6 GUI application" ON)
option(BUILD_SERVER "Build IIIF tile server" ON)
option(BUILD_TESTS "Build test harness" ON)

# Add wsi_core library (always built)
add_subdirectory(wsi_core)

# Add GUI application
if(BUILD_GUI)
    add_subdirectory(wsi_gui)
endif()

# Add IIIF server
if(BUILD_SERVER)
    add_subdirectory(wsi_server)
endif()

# Add tests
if(BUILD_TESTS)
    enable_testing()
    add_executable(test_harness wsi_core/test/test_harness.cpp)
    target_link_libraries(test_harness PRIVATE wsi_core)
    add_test(NAME WSICoreTests COMMAND test_harness)
endif()

# Print configuration summary
message(STATUS "")
message(STATUS "=== ABT Scanner Build Configuration ===")
message(STATUS "  GUI Application: ${BUILD_GUI}")
message(STATUS "  IIIF Server:     ${BUILD_SERVER}")
message(STATUS "  Tests:           ${BUILD_TESTS}")
message(STATUS "====================================")
message(STATUS "")
