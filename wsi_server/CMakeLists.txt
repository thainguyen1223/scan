cmake_minimum_required(VERSION 3.15)
project(wsi_server LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Find dependencies
find_package(OpenCV REQUIRED)
find_package(TIFF REQUIRED)

# cpp-httplib is header-only, fetch it
include(FetchContent)
FetchContent_Declare(
    httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG v0.14.3
)
FetchContent_MakeAvailable(httplib)

# Link wsi_core library (built by parent project or standalone)
if(NOT TARGET wsi_core)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../wsi_core ${CMAKE_BINARY_DIR}/wsi_core)
endif()

# Server executable
add_executable(wsi_server
    src/main.cpp
    src/iiif_server.cpp
    src/tile_cache.cpp
)

target_include_directories(wsi_server PRIVATE
    include
    ${httplib_SOURCE_DIR}
)

target_link_libraries(wsi_server PRIVATE
    wsi_core
    ${OpenCV_LIBS}
    TIFF::TIFF
)

# Install
install(TARGETS wsi_server DESTINATION bin)
install(DIRECTORY web/ DESTINATION share/wsi_server/web)
