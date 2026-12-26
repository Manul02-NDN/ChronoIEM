cmake_minimum_required(VERSION 3.20)
project(ChronoIEM_iOS_Core VERSION 2.3.0 LANGUAGES CXX OBJCXX)

# Cross-check compilation of ChronoIEM iOS RemoteIO native core (arm64-apple-ios16.0)
# 100% Sovereign MIT. Links ONLY official Apple system frameworks.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(chrono_iem_ios_core STATIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/iem_client.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/ChronoIEMMonitor/iem_ios_remoteio.mm
)
target_include_directories(chrono_iem_ios_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src
)
target_compile_options(chrono_iem_ios_core PRIVATE -O3 -Wall -Wextra -Werror)

if(APPLE)
    target_link_libraries(chrono_iem_ios_core PUBLIC
        "-framework AudioToolbox"
        "-framework AVFAudio"
        "-framework AVFoundation"
        "-framework Foundation"
    )
endif()
