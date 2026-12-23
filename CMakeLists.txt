cmake_minimum_required(VERSION 3.21)
project(FrameDeck VERSION 0.3.0 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Concurrent Multimedia Test)

# Data folder for deps/, cache/ (proxies, thumbnails), tmp/ and testmedia/. Default: the folder above the sources.
# FD_PORTABLE=ON (scripts\package.ps1): the app keeps its data in "data" next to the exe instead.
get_filename_component(_fd_parent "${CMAKE_SOURCE_DIR}/.." ABSOLUTE)
option(FD_PORTABLE "Keep app data next to the exe" OFF)
set(FD_DATA_DIR "${_fd_parent}" CACHE PATH "FrameDeck data folder (deps, cache, tmp, testmedia)")
set(FFMPEG_DIR "${FD_DATA_DIR}/deps/ffmpeg-8.1" CACHE PATH "FFmpeg shared dev build")
set(_fd_data "${FD_DATA_DIR}")
if(FD_PORTABLE)
    set(_fd_data "")
endif()

# Everything except the window: shared by the app and the tests.
add_library(fdcore STATIC
    src/model.cpp src/media.cpp src/library.cpp src/audio.cpp src/compositor.cpp
    src/exporter.cpp src/project.cpp src/playback.cpp src/keymap.cpp src/subtitles.cpp)
target_include_directories(fdcore PUBLIC ${FFMPEG_DIR}/include src)
target_compile_definitions(fdcore PUBLIC FD_DATA_DIR="${_fd_data}")
target_link_directories(fdcore PUBLIC ${FFMPEG_DIR}/lib)
target_link_libraries(fdcore PUBLIC Qt6::Gui Qt6::Concurrent Qt6::Multimedia avformat avcodec avfilter avutil swscale swresample)

# FFmpeg DLLs + ffmpeg.exe (proxies, export) next to every exe; all targets share one build folder.
file(GLOB FFMPEG_RUNTIME "${FFMPEG_DIR}/bin/*.dll" "${FFMPEG_DIR}/bin/ffmpeg.exe")
add_custom_command(TARGET fdcore POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FFMPEG_RUNTIME} ${CMAKE_BINARY_DIR})

# The window's parts, shared by the app and the tests that need them.
add_library(fdui STATIC src/dialogs.cpp src/timeline.cpp src/inspector.cpp src/theme.cpp src/mediapanel.cpp
    src/startscreen.cpp src/keysdialog.cpp src/meters.cpp src/prefs.cpp
    src/preview.cpp src/keypanel.cpp)
target_link_libraries(fdui PUBLIC fdcore Qt6::Widgets winmm)
target_compile_definitions(fdui PRIVATE FD_VERSION="${PROJECT_VERSION}")

add_executable(FrameDeck WIN32 src/main.cpp src/framedeck.rc)
target_link_libraries(FrameDeck PRIVATE fdui)

foreach(t model_test pipeline_test audio_test compositor_test project_test library_test keymap_test)
    add_executable(${t} tests/${t}.cpp)
    target_link_libraries(${t} PRIVATE fdcore)
endforeach()

# app_test, qa_test (edge cases of the shortcuts and edit commands) and perf_test (headless benchmark, metrics as
# "name value unit") include main.cpp with main renamed, to reach the real MainWindow.
foreach(t inspector_test timeline_test app_test qa_test perf_test)
    add_executable(${t} tests/${t}.cpp)
    target_link_libraries(${t} PRIVATE fdui Qt6::Test)
endforeach()
target_link_libraries(perf_test PRIVATE psapi)
