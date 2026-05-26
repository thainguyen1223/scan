cmake_minimum_required(VERSION 3.16)
project(wsi_gui VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

# Find Qt6
find_package(Qt6 REQUIRED COMPONENTS
    Core
    Gui
    Widgets
    Multimedia
    MultimediaWidgets
    OpenGL
    OpenGLWidgets
    Concurrent
)

# Optional: SerialPort for DIY stage control
find_package(Qt6 QUIET COMPONENTS SerialPort)
if(Qt6SerialPort_FOUND)
    message(STATUS "Qt6 SerialPort found - DIY stage support enabled")
    set(HAVE_SERIAL_PORT TRUE)
else()
    message(WARNING "Qt6 SerialPort not found - DIY stage support disabled. Install with: Qt Maintenance Tool > Add/Remove Components > Qt Serial Port")
    set(HAVE_SERIAL_PORT FALSE)
endif()

# Find OpenCV
find_package(OpenCV REQUIRED)

# Link wsi_core library (built by parent project or standalone)
if(NOT TARGET wsi_core)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../wsi_core ${CMAKE_BINARY_DIR}/wsi_core)
endif()

# Source files
set(SOURCES
    src/main.cpp
    src/mainwindow.cpp
    src/camerapreview.cpp
    src/stagecontrol.cpp
    src/acquisitionpanel.cpp
    src/exportdialog.cpp
    src/settingsdialog.cpp
    src/calibrationdialog.cpp
    src/imageviewer.cpp
    src/scanningcanvas.cpp
    src/gl_tile_renderer.cpp
    src/histogram_widget.cpp
)

# Header files
set(HEADERS
    src/mainwindow.h
    src/camerapreview.h
    src/stagecontrol.h
    src/acquisitionpanel.h
    src/exportdialog.h
    src/settingsdialog.h
    src/calibrationdialog.h
    src/imageviewer.h
    src/scanningcanvas.h
    src/gl_tile_renderer.h
    src/histogram_widget.h
)

# Add stage settings dialog only if SerialPort is available
if(HAVE_SERIAL_PORT)
    list(APPEND SOURCES src/stage_settings_dialog.cpp)
    list(APPEND HEADERS src/stage_settings_dialog.h)
endif()

# Resources
set(RESOURCES
    resources/resources.qrc
)

# Windows application icon
if(WIN32)
    set(WIN_RC ${CMAKE_CURRENT_SOURCE_DIR}/resources/app.rc)
endif()

# Create executable
add_executable(wsi_gui
    ${SOURCES}
    ${HEADERS}
    ${RESOURCES}
    ${WIN_RC}
)

target_include_directories(wsi_gui PRIVATE
    src
    ${CMAKE_CURRENT_SOURCE_DIR}/../wsi_core/include
)

target_link_libraries(wsi_gui PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Multimedia
    Qt6::MultimediaWidgets
    Qt6::OpenGL
    Qt6::OpenGLWidgets
    Qt6::Concurrent
    wsi_core
    ${OpenCV_LIBS}
)

# Link SerialPort if available
if(HAVE_SERIAL_PORT)
    target_link_libraries(wsi_gui PRIVATE Qt6::SerialPort)
    target_compile_definitions(wsi_gui PRIVATE HAVE_SERIAL_PORT)
endif()

# ── Copy HDSD file to build output directory automatically ──────────────────
set(HDSD_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../docs/ABT_Scanner_HDSD.html")
if(EXISTS "${HDSD_SRC}")
    add_custom_command(TARGET wsi_gui POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:wsi_gui>/docs"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${HDSD_SRC}"
            "$<TARGET_FILE_DIR:wsi_gui>/docs/ABT_Scanner_HDSD.html"
        COMMENT "Copying ABT_Scanner_HDSD.html to output/docs/"
    )
endif()

# Install
install(TARGETS wsi_gui DESTINATION bin)
install(FILES "${HDSD_SRC}" DESTINATION bin/docs OPTIONAL)

# Windows specific - GUI application (no console window)
# Set WSI_GUI_CONSOLE=ON to show console window for debugging
option(WSI_GUI_CONSOLE "Show console window for debugging" OFF)

if(WIN32 AND NOT WSI_GUI_CONSOLE)
    set_target_properties(wsi_gui PROPERTIES
        WIN32_EXECUTABLE TRUE
        OUTPUT_NAME "ABTScanner"
    )
endif()
