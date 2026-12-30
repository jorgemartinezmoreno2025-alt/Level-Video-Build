cmake_minimum_required(VERSION 3.21)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
project(LevelMediaObjects VERSION 0.5.0)

add_library(${PROJECT_NAME} SHARED
    src/Media.cpp
    src/Hooks.cpp
    src/Popup.cpp
    src/Download.cpp
    src/Dots.cpp
    src/Embed.cpp
    src/VideoDecoder.cpp
    src/VideoDecoderAndroid.cpp
)

if (NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "Define la variable de entorno GEODE_SDK")
endif()

set_source_files_properties(src/VideoDecoder.cpp src/VideoDecoderAndroid.cpp
    PROPERTIES SKIP_PRECOMPILE_HEADERS ON)

add_subdirectory($ENV{GEODE_SDK} ${CMAKE_CURRENT_BINARY_DIR}/geode)
setup_geode_mod(${PROJECT_NAME})

if (WIN32)
    target_link_libraries(${PROJECT_NAME} mfplat mfreadwrite mfuuid ole32)
elseif (ANDROID)
    target_link_libraries(${PROJECT_NAME} mediandk GLESv2)
endif()
