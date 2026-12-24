cmake_minimum_required(VERSION 3.22)
project(codereader_host_tests LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CODEREADER_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")

if(NOT ZLIB_INCLUDE_DIR OR NOT ZLIB_LIBRARY)
    find_path(_SYS_ZLIB_INC zlib.h)
    if(NOT _SYS_ZLIB_INC)
        set(_NDK_INC "${CODEREADER_ROOT}/../harmonyos-tools/command-line-tools/sdk/default/openharmony/native/sysroot/usr/include")
        if(EXISTS "${_NDK_INC}/zlib.h" AND EXISTS "${_NDK_INC}/zconf.h")
            file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/zlib_inc")
            configure_file("${_NDK_INC}/zlib.h" "${CMAKE_CURRENT_BINARY_DIR}/zlib_inc/zlib.h" COPYONLY)
            configure_file("${_NDK_INC}/zconf.h" "${CMAKE_CURRENT_BINARY_DIR}/zlib_inc/zconf.h" COPYONLY)
            set(ZLIB_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/zlib_inc" CACHE PATH "" FORCE)
        endif()
    endif()
    if(NOT ZLIB_LIBRARY AND EXISTS "/lib/x86_64-linux-gnu/libz.so.1")
        set(ZLIB_LIBRARY "/lib/x86_64-linux-gnu/libz.so.1" CACHE FILEPATH "" FORCE)
    endif()
endif()

add_subdirectory("${CODEREADER_ROOT}/entry/src/main/cpp" "${CMAKE_CURRENT_BINARY_DIR}/codereader_cpp_build")

enable_testing()

add_executable(m1_core_tests
    "${CMAKE_CURRENT_LIST_DIR}/m1_core_tests.cpp"
)
target_link_libraries(m1_core_tests PRIVATE codereader_m1_core)
target_compile_options(m1_core_tests PRIVATE -Wall -Wextra)
add_test(NAME m1_core_tests COMMAND m1_core_tests)

add_executable(m2_viewport_tests
    "${CMAKE_CURRENT_LIST_DIR}/m2_viewport_tests.cpp"
)
target_link_libraries(m2_viewport_tests PRIVATE codereader_m2_core)
target_compile_options(m2_viewport_tests PRIVATE -Wall -Wextra)
add_test(NAME m2_viewport_tests COMMAND m2_viewport_tests)

add_executable(m3_syntax_search_nav_tests
    "${CMAKE_CURRENT_LIST_DIR}/m3_syntax_search_nav_tests.cpp"
)
target_link_libraries(m3_syntax_search_nav_tests PRIVATE codereader_m3_core)
target_compile_options(m3_syntax_search_nav_tests PRIVATE -Wall -Wextra)
add_test(NAME m3_syntax_search_nav_tests COMMAND m3_syntax_search_nav_tests)

add_executable(m4_index_and_p0_semantic_tests
    "${CMAKE_CURRENT_LIST_DIR}/m4_index_and_p0_semantic_tests.cpp"
)
target_link_libraries(m4_index_and_p0_semantic_tests PRIVATE codereader_m4_core)
target_compile_options(m4_index_and_p0_semantic_tests PRIVATE -Wall -Wextra)
add_test(NAME m4_index_and_p0_semantic_tests COMMAND m4_index_and_p0_semantic_tests)

add_executable(m5_cpp_c_semantic_tests
    "${CMAKE_CURRENT_LIST_DIR}/m5_cpp_c_semantic_tests.cpp"
)
target_link_libraries(m5_cpp_c_semantic_tests PRIVATE codereader_m4_core)
target_compile_options(m5_cpp_c_semantic_tests PRIVATE -Wall -Wextra)
add_test(NAME m5_cpp_c_semantic_tests COMMAND m5_cpp_c_semantic_tests)

add_executable(m6_java_python_semantic_tests
    "${CMAKE_CURRENT_LIST_DIR}/m6_java_python_semantic_tests.cpp"
)
target_link_libraries(m6_java_python_semantic_tests PRIVATE codereader_m4_core)
target_compile_options(m6_java_python_semantic_tests PRIVATE -Wall -Wextra)
add_test(NAME m6_java_python_semantic_tests COMMAND m6_java_python_semantic_tests)

add_executable(m7_rust_jsts_e2e_tests
    "${CMAKE_CURRENT_LIST_DIR}/m7_rust_jsts_e2e_tests.cpp"
)
target_link_libraries(m7_rust_jsts_e2e_tests PRIVATE codereader_m4_core)
target_compile_options(m7_rust_jsts_e2e_tests PRIVATE -Wall -Wextra)
add_test(NAME m7_rust_jsts_e2e_tests COMMAND m7_rust_jsts_e2e_tests)
