cmake_minimum_required(VERSION 3.21)
project(FrameDeck LANGUAGES CXX)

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

add_executable(FrameDeck WIN32 src/main.cpp src/dialogs.cpp src/timeline.cpp src/inspector.cpp src/theme.cpp
    src/mediapanel.cpp src/startscreen.cpp src/keysdialog.cpp src/meters.cpp src/prefs.cpp)
target_link_libraries(FrameDeck PRIVATE fdcore Qt6::Widgets winmm)

foreach(t model_test pipeline_test audio_test compositor_test project_test library_test keymap_test)
    add_executable(${t} tests/${t}.cpp)
    target_link_libraries(${t} PRIVATE fdcore)
endforeach()

add_executable(inspector_test tests/inspector_test.cpp src/inspector.cpp src/theme.cpp)
target_link_libraries(inspector_test PRIVATE fdcore Qt6::Widgets)

add_executable(timeline_test tests/timeline_test.cpp src/timeline.cpp src/theme.cpp)
target_link_libraries(timeline_test PRIVATE fdcore Qt6::Widgets Qt6::Test)

# app_test includes main.cpp (main renamed) to reach the real MainWindow.
add_executable(app_test tests/app_test.cpp src/dialogs.cpp src/timeline.cpp src/inspector.cpp src/theme.cpp
    src/mediapanel.cpp src/startscreen.cpp src/keysdialog.cpp src/meters.cpp src/prefs.cpp)
target_link_libraries(app_test PRIVATE fdcore Qt6::Widgets Qt6::Test winmm)

# qa_test: edge cases of the shortcuts and edit commands; includes main.cpp like app_test.
add_executable(qa_test tests/qa_test.cpp src/dialogs.cpp src/timeline.cpp src/inspector.cpp src/theme.cpp
    src/mediapanel.cpp src/startscreen.cpp src/keysdialog.cpp src/meters.cpp src/prefs.cpp)
target_link_libraries(qa_test PRIVATE fdcore Qt6::Widgets Qt6::Test winmm)

# perf_test: headless benchmark (metrics as "name value unit"); includes main.cpp like app_test to drive the real MainWindow.
add_executable(perf_test tests/perf_test.cpp src/dialogs.cpp src/timeline.cpp src/inspector.cpp src/theme.cpp
    src/mediapanel.cpp src/startscreen.cpp src/keysdialog.cpp src/meters.cpp src/prefs.cpp)
target_link_libraries(perf_test PRIVATE fdcore Qt6::Widgets Qt6::Test psapi winmm)
