cmake_minimum_required(VERSION 3.22)
project(codereader_poc LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(POC_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../../..")
set(PREBUILT_ARM64 "${POC_ROOT}/build_ohos_arm64")

add_library(codereader_poc SHARED
    poc_code_canvas.cpp
    poc_napi_bridge.cpp
)

target_include_directories(codereader_poc PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}"
    "${POC_ROOT}/native_core"
)

target_link_libraries(codereader_poc PRIVATE
    "${PREBUILT_ARM64}/libcodereader_poc_core.a"
    "${PREBUILT_ARM64}/libpoc_treesitter.a"
    "${PREBUILT_ARM64}/libpoc_sqlite3.a"
    "${PREBUILT_ARM64}/minizip-ng-build/libminizip-ng.a"
    ace_napi.z
    ace_ndk.z
    native_drawing
    native_window
    native_vsync
    hilog_ndk.z
    z
)
