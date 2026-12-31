cmake_minimum_required(VERSION 3.20)
project(ChronoIEM VERSION 2.4.0 LANGUAGES C CXX)

# ChronoIEM v2.3 — Certified Ultra-Low-Latency (< 5 ms) Wi-Fi IEM System (CMON2 Turbo + 96kHz MMAP + Chirp + Quasi-TDMA)
# 100% Sovereign MIT C++20 / C99. Zero third-party dependencies. OS system APIs only.

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    set(IEM_WARN /W4 /WX /permissive- /utf-8 /wd4324)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
else()
    set(IEM_WARN -Wall -Wextra -Wpedantic -Werror)
endif()

set(_IEM_IS_X86_64 FALSE)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64" OR CMAKE_OSX_ARCHITECTURES MATCHES "x86_64" OR (MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT CMAKE_GENERATOR_PLATFORM MATCHES "ARM64"))
    set(_IEM_IS_X86_64 TRUE)
endif()

add_library(chrono_iem STATIC
    src/iem_server.cpp
    src/iem_client.cpp
)
if(_IEM_IS_X86_64)
    target_sources(chrono_iem PRIVATE src/iem_simd_avx2.cpp)
    target_compile_definitions(chrono_iem PUBLIC IEM_HAVE_RUNTIME_AVX2=1)
    if(MSVC)
        set_source_files_properties(src/iem_simd_avx2.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
    else()
        set_source_files_properties(src/iem_simd_avx2.cpp PROPERTIES COMPILE_OPTIONS "-mavx2;-mfma")
    endif()
endif()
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

set(_LV_SDK_INC "${CMAKE_CURRENT_SOURCE_DIR}/../sdk-win64/include")
foreach(_cand
    "${LANVID_SDK_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../sdk-win64/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../lanvid/sdk/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../sdk/include")
    if(NOT _cand STREQUAL "/include" AND EXISTS "${_cand}/lanvid/fs_utf8.hpp")
        set(_LV_SDK_INC "${_cand}")
        break()
    endif()
endforeach()

# Studio Hub UI Library & Executable + Headless Daemon
add_library(chrono_iem_hub_lib STATIC apps/hub/chronoiem_hub_ui.cpp)
target_link_libraries(chrono_iem_hub_lib PUBLIC chrono_iem)
target_include_directories(chrono_iem_hub_lib PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/apps/hub
    ${_LV_SDK_INC}
)
target_compile_options(chrono_iem_hub_lib PRIVATE ${IEM_WARN})

add_executable(ChronoIEM_Hub apps/hub/chronoiem_hub_main.cpp)
target_link_libraries(ChronoIEM_Hub PRIVATE chrono_iem_hub_lib)
target_compile_options(ChronoIEM_Hub PRIVATE ${IEM_WARN})
if(WIN32)
    target_sources(ChronoIEM_Hub PRIVATE assets/icons/ChronoIEM_Hub.rc)
    target_link_libraries(ChronoIEM_Hub PRIVATE d2d1 dwrite user32 gdi32 shell32 ole32 uuid)
endif()

add_executable(chrono_iemd apps/hub/chrono_iemd_main.cpp)
target_link_libraries(chrono_iemd PRIVATE chrono_iem)
target_compile_options(chrono_iemd PRIVATE ${IEM_WARN})

enable_testing()

foreach(t
    test_iem_5ms_budget_and_wifi_impairment
    test_iem_256ch_mixer_0smp_dsp_and_isolation
    test_iem_winsock_qos2_and_hmac_security
    test_iem_hardware_latency_chirp_probe
    test_iem_turbo_05ms_twintail_and_simd_speedup
    test_iem_mobile_direct_callback_hal_contract
    test_iem_quasi_tdma_8buses_and_minrtt_clock
    test_iem_96khz_dac_upsample_e2e
    test_iem_talent_ptt_talkback_return
    test_iem_seamless_wifi_ap_roaming
    test_arch03b_simd_cpuid_equivalence)
    add_executable(${t} tests/${t}.cpp)
    target_link_libraries(${t} PRIVATE chrono_iem)
    target_compile_options(${t} PRIVATE ${IEM_WARN} $<$<CXX_COMPILER_ID:GNU>:-Wno-mismatched-new-delete>)
    add_test(NAME ${t} COMMAND ${t})
endforeach()

add_executable(test_iem_qrcode_and_hub_ui_audit tests/test_iem_qrcode_and_hub_ui_audit.cpp)
target_link_libraries(test_iem_qrcode_and_hub_ui_audit PRIVATE chrono_iem_hub_lib)
target_compile_options(test_iem_qrcode_and_hub_ui_audit PRIVATE ${IEM_WARN})
add_test(NAME test_iem_qrcode_and_hub_ui_audit COMMAND test_iem_qrcode_and_hub_ui_audit)

add_executable(test_iem_shm_bridge_and_session_persistence tests/test_iem_shm_bridge_and_session_persistence.cpp)
target_link_libraries(test_iem_shm_bridge_and_session_persistence PRIVATE chrono_iem_hub_lib)
target_compile_options(test_iem_shm_bridge_and_session_persistence PRIVATE ${IEM_WARN} $<$<CXX_COMPILER_ID:GNU>:-Wno-mismatched-new-delete>)
add_test(NAME test_iem_shm_bridge_and_session_persistence COMMAND test_iem_shm_bridge_and_session_persistence)

add_executable(test_iem_cyrillic_paths_and_zero_cwd_writes tests/test_iem_cyrillic_paths_and_zero_cwd_writes.cpp)
target_link_libraries(test_iem_cyrillic_paths_and_zero_cwd_writes PRIVATE chrono_iem_hub_lib)
target_compile_options(test_iem_cyrillic_paths_and_zero_cwd_writes PRIVATE ${IEM_WARN})
add_test(NAME test_iem_cyrillic_paths_and_zero_cwd_writes COMMAND test_iem_cyrillic_paths_and_zero_cwd_writes)

if(WIN32)
    add_test(NAME check_iem_license_imports_and_privacy
        COMMAND powershell -NoProfile -ExecutionPolicy Bypass
            -File ${CMAKE_SOURCE_DIR}/scripts/check_license_and_imports.ps1
            -SourceDir ${CMAKE_SOURCE_DIR}
            -BuildDir ${CMAKE_BINARY_DIR})
    add_test(NAME test_iem_apk_artifact_and_dex_purity
        COMMAND powershell -NoProfile -ExecutionPolicy Bypass
            -File ${CMAKE_SOURCE_DIR}/scripts/test_apk_purity.ps1
            -SourceDir ${CMAKE_SOURCE_DIR})
endif()
