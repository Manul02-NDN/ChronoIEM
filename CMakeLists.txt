cmake_minimum_required(VERSION 3.20)
project(ChronoIEM VERSION 2.0.0 LANGUAGES C CXX)

# ChronoIEM v2.0 — Ultra-Low-Latency (< 5 ms) Wi-Fi IEM Core (CMON2)
# 100% Sovereign MIT C++20 / C99. Zero third-party dependencies. OS system APIs only.

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    set(IEM_WARN /W4 /WX /permissive- /utf-8 /arch:AVX2 /wd4324)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
else()
    set(IEM_WARN -Wall -Wextra -Wpedantic -Werror)
endif()

add_library(chrono_iem STATIC
    src/iem_server.cpp
    src/iem_client.cpp
)
target_include_directories(chrono_iem PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_compile_options(chrono_iem PRIVATE ${IEM_WARN})
find_package(Threads REQUIRED)
target_link_libraries(chrono_iem PUBLIC Threads::Threads)

if(WIN32)
    target_link_libraries(chrono_iem PUBLIC ws2_32 qwave)
endif()

enable_testing()

foreach(t
    test_iem_5ms_budget_and_wifi_impairment
    test_iem_256ch_mixer_0smp_dsp_and_isolation
    test_iem_winsock_qos2_and_hmac_security
    test_iem_hardware_latency_chirp_probe)
    add_executable(${t} tests/${t}.cpp)
    target_link_libraries(${t} PRIVATE chrono_iem)
    target_compile_options(${t} PRIVATE ${IEM_WARN})
    add_test(NAME ${t} COMMAND ${t})
endforeach()

if(WIN32)
    add_test(NAME check_iem_license_imports_and_privacy
        COMMAND powershell -NoProfile -ExecutionPolicy Bypass
            -File ${CMAKE_SOURCE_DIR}/scripts/check_license_and_imports.ps1
            -SourceDir ${CMAKE_SOURCE_DIR}
            -BuildDir ${CMAKE_BINARY_DIR})
endif()
