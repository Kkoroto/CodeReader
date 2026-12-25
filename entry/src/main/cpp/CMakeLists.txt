cmake_minimum_required(VERSION 3.22)
project(codereader_native LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(CODEREADER_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../..")
set(TP_DIR "${CODEREADER_ROOT}/third_party")

# minizip-ng: strictly ZLIB deflate decompression only (no OpenSSL/bzip2/lzma/zstd/crypt/iconv/compat)
set(MZ_COMPAT OFF CACHE BOOL "" FORCE)
set(MZ_ZLIB ON CACHE BOOL "" FORCE)
set(MZ_BZIP2 OFF CACHE BOOL "" FORCE)
set(MZ_LZMA OFF CACHE BOOL "" FORCE)
set(MZ_ZSTD OFF CACHE BOOL "" FORCE)
set(MZ_PPMD OFF CACHE BOOL "" FORCE)
set(MZ_PKCRYPT OFF CACHE BOOL "" FORCE)
set(MZ_WZAES OFF CACHE BOOL "" FORCE)
set(MZ_OPENSSL OFF CACHE BOOL "" FORCE)
set(MZ_LIBBSD OFF CACHE BOOL "" FORCE)
set(MZ_ICONV OFF CACHE BOOL "" FORCE)
set(MZ_FETCH_LIBS OFF CACHE BOOL "" FORCE)
set(MZ_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MZ_BUILD_UNIT_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory("${TP_DIR}/minizip-ng" "${CMAKE_CURRENT_BINARY_DIR}/minizip-ng-build" EXCLUDE_FROM_ALL)

find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)

add_library(codereader_m1_core STATIC
    "${CMAKE_CURRENT_LIST_DIR}/common/fs_util.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/bridge/task_scheduler.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/vfs/readonly_vfs.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/vfs/sandbox_importer.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/project/sandbox_persistence.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/text/preview_decoder.cpp"
)

target_include_directories(codereader_m1_core PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}"
    "${TP_DIR}/minizip-ng"
)

target_link_libraries(codereader_m1_core PUBLIC
    MINIZIP::minizip
    ZLIB::ZLIB
    Threads::Threads
)

if(UNIX AND NOT APPLE AND NOT OHOS)
    target_link_libraries(codereader_m1_core PUBLIC dl)
endif()

add_library(codereader_m2_core STATIC
    "${CMAKE_CURRENT_LIST_DIR}/text/line_column_mapper.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/text/document_buffer.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/search_nav/in_file_search.cpp"
)

target_include_directories(codereader_m2_core PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}"
)

target_link_libraries(codereader_m2_core PUBLIC
    codereader_m1_core
)

if(OHOS)
    set(CR_TREESITTER_LIB "${CODEREADER_ROOT}/prebuilt/ohos-arm64/libcr_treesitter_m3.a")
    set(CR_TREESITTER_M5_LIB "${CODEREADER_ROOT}/prebuilt/ohos-arm64/libcr_treesitter_m5.a")
    set(CR_TREESITTER_M6_LIB "${CODEREADER_ROOT}/prebuilt/ohos-arm64/libcr_treesitter_m6.a")
    set(CR_TREESITTER_M7_LIB "${CODEREADER_ROOT}/prebuilt/ohos-arm64/libcr_treesitter_m7.a")
    set(CR_SQLITE3_LIB "${CODEREADER_ROOT}/prebuilt/ohos-arm64/libcr_sqlite3.a")
    set(CR_LIBCLANG_SO "${CODEREADER_ROOT}/entry/libs/arm64-v8a/libclang.so")
    set(CR_LIBCLANG_INC "${CODEREADER_ROOT}/prebuilt/arm64-v8a/poc05_libclang/include")
    set(CR_OXC_FFI_LIB "${CODEREADER_ROOT}/prebuilt/arm64-v8a/poc06_rust/lib/libcodereader_rust_ffi.a")
    set(CR_OXC_FFI_INC "${CODEREADER_ROOT}/prebuilt/arm64-v8a/poc06_rust/include")
    set(CR_GIT_FFI_SO "${CODEREADER_ROOT}/entry/libs/arm64-v8a/libcodereader_git_ffi.so")
    option(CODEREADER_BUILD_NAPI "Build HarmonyOS NAPI shared library libcodereader.so" ON)
else()
    set(CR_TREESITTER_LIB "${CODEREADER_ROOT}/prebuilt/host-x86_64/libcr_treesitter_m3.a")
    set(CR_TREESITTER_M5_LIB "${CODEREADER_ROOT}/prebuilt/host-x86_64/libcr_treesitter_m5.a")
    set(CR_TREESITTER_M6_LIB "${CODEREADER_ROOT}/prebuilt/host-x86_64/libcr_treesitter_m6.a")
    set(CR_TREESITTER_M7_LIB "${CODEREADER_ROOT}/prebuilt/host-x86_64/libcr_treesitter_m7.a")
    set(CR_SQLITE3_LIB "${CODEREADER_ROOT}/prebuilt/host-x86_64/libcr_sqlite3.a")
    option(CODEREADER_BUILD_NAPI "Build HarmonyOS NAPI shared library libcodereader.so" OFF)
endif()

add_library(codereader_m3_core STATIC
    "${CMAKE_CURRENT_LIST_DIR}/common/project_scope.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/render/fold_projection_map.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/parser/tree_sitter_engine.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/search_nav/project_text_search.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/search_nav/nav_history.cpp"
)

target_include_directories(codereader_m3_core PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}"
    "${TP_DIR}/tree-sitter/lib/include"
)

target_link_libraries(codereader_m3_core PUBLIC
    codereader_m2_core
    "${CR_TREESITTER_LIB}"
    "${CR_TREESITTER_M5_LIB}"
    "${CR_TREESITTER_M6_LIB}"
    "${CR_TREESITTER_M7_LIB}"
)

add_library(codereader_m4_core STATIC
    "${CMAKE_CURRENT_LIST_DIR}/semantic/semantic_types.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/index/sqlite_index_store.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/semantic/gdscript_semantic_adapter.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/semantic/csharp_semantic_adapter.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/semantic/compile_commands_db.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/semantic/cpp_semantic_adapter.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/semantic/java_semantic_adapter.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/semantic/python_semantic_adapter.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/semantic/rust_semantic_adapter.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/semantic/jsts_semantic_adapter.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/semantic/semantic_service.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/git/git_service.cpp"
)

target_include_directories(codereader_m4_core PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}"
    "${TP_DIR}/sqlite-amalgamation-3550000"
)

target_link_libraries(codereader_m4_core PUBLIC
    codereader_m3_core
    "${CR_SQLITE3_LIB}"
)

if(OHOS AND EXISTS "${CR_LIBCLANG_SO}")
    target_compile_definitions(codereader_m4_core PRIVATE CODEREADER_HAS_LIBCLANG=1)
    target_include_directories(codereader_m4_core PRIVATE "${CR_LIBCLANG_INC}")
    target_link_libraries(codereader_m4_core PUBLIC "${CR_LIBCLANG_SO}")
endif()

if(OHOS AND EXISTS "${CR_OXC_FFI_LIB}")
    target_compile_definitions(codereader_m4_core PRIVATE CODEREADER_HAS_OXC_FFI=1)
    target_include_directories(codereader_m4_core PRIVATE "${CR_OXC_FFI_INC}")
    target_link_libraries(codereader_m4_core PUBLIC "${CR_OXC_FFI_LIB}")
endif()

if(OHOS AND EXISTS "${CR_GIT_FFI_SO}")
    target_compile_definitions(codereader_m4_core PRIVATE CODEREADER_HAS_GIT_FFI=1)
    target_link_libraries(codereader_m4_core PUBLIC "${CR_GIT_FFI_SO}")
endif()

if(CODEREADER_BUILD_NAPI)
    add_library(codereader SHARED
        "${CMAKE_CURRENT_LIST_DIR}/bridge/napi_init.cpp"
        "${CMAKE_CURRENT_LIST_DIR}/render/code_display_canvas.cpp"
    )
    target_link_libraries(codereader PRIVATE
        codereader_m4_core
        codereader_m3_core
        codereader_m2_core
        codereader_m1_core
        ace_napi.z
        ace_ndk.z
        native_drawing
        native_window
        native_vsync
        hilog_ndk.z
        z
    )
endif()
