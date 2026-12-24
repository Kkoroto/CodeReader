cmake_minimum_required(VERSION 3.22)
project(codereader_poc_core LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(TP_DIR "${CMAKE_CURRENT_LIST_DIR}/../third_party")

# 1. Configure minizip-ng (strictly ZLIB deflate decompression only, no OpenSSL/bzip2/lzma/zstd)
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

# 2. Tree-sitter core + P0/P1 language grammars (GDScript, C#, JSON, JSON5)
add_library(poc_treesitter STATIC
    "${TP_DIR}/tree-sitter/lib/src/lib.c"
    "${TP_DIR}/tree-sitter-gdscript/src/parser.c"
    "${TP_DIR}/tree-sitter-gdscript/src/scanner.c"
    "${TP_DIR}/tree-sitter-c-sharp/src/parser.c"
    "${TP_DIR}/tree-sitter-c-sharp/src/scanner.c"
    "${TP_DIR}/tree-sitter-json/src/parser.c"
    "${TP_DIR}/tree-sitter-json5/src/parser.c"
)
target_include_directories(poc_treesitter PUBLIC
    "${TP_DIR}/tree-sitter/lib/include"
    "${TP_DIR}/tree-sitter/lib/src"
)
target_compile_options(poc_treesitter PRIVATE -O2 -w)

# 3. SQLite 3.55.0 Amalgamation (Multi-thread WAL, in-memory temp store, zero external write)
add_library(poc_sqlite3 STATIC
    "${TP_DIR}/sqlite-amalgamation-3550000/sqlite3.c"
)
target_include_directories(poc_sqlite3 PUBLIC
    "${TP_DIR}/sqlite-amalgamation-3550000"
)
target_compile_definitions(poc_sqlite3 PUBLIC
    SQLITE_THREADSAFE=2
    SQLITE_OMIT_LOAD_EXTENSION=1
    SQLITE_DEFAULT_MEMSTATUS=0
    SQLITE_TEMP_STORE=2
    SQLITE_LIKE_DOESNT_MATCH_BLOBS=1
)
target_compile_options(poc_sqlite3 PRIVATE -O2 -w)

# 4. Unified PoC Core Static Library (shared between Linux Host Unit Tests and OHOS arm64-v8a HAP)
find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)

add_library(codereader_poc_core STATIC
    "${CMAKE_CURRENT_LIST_DIR}/poc_core.cpp"
)
target_include_directories(codereader_poc_core PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}"
    "${TP_DIR}/minizip-ng"
)
target_link_libraries(codereader_poc_core PUBLIC
    poc_treesitter
    poc_sqlite3
    MINIZIP::minizip
    ZLIB::ZLIB
    Threads::Threads
)
if(UNIX AND NOT APPLE AND NOT OHOS)
    target_link_libraries(codereader_poc_core PUBLIC dl)
endif()

option(POC_BUILD_HOST_TESTS "Build standalone host verification test runner" ON)
if(POC_BUILD_HOST_TESTS AND NOT OHOS)
    add_executable(poc_host_tests
        "${CMAKE_CURRENT_LIST_DIR}/poc_host_tests.cpp"
    )
    target_link_libraries(poc_host_tests PRIVATE codereader_poc_core)
endif()
