cmake_minimum_required(VERSION 3.18)
project(rasto VERSION 0.2.0 LANGUAGES C)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
include(cmake/codecs.cmake)

set(rasto_sources src/image.c src/c_api.c src/geometry.c src/codec.c src/enhance.c src/print.c)
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_C_VISIBILITY_PRESET hidden)
if(EMSCRIPTEN)
    add_executable(rasto_wasm ${rasto_sources})
    target_compile_features(rasto_wasm PRIVATE c_std_99)
    target_include_directories(rasto_wasm PRIVATE include)
    link_codecs(rasto_wasm)
    target_compile_options(rasto_wasm PRIVATE -Wall -Wextra -ffp-contract=off)
    set_target_properties(rasto_wasm PROPERTIES OUTPUT_NAME rasto SUFFIX ".mjs")
    set(rasto_wasm_exports
        _malloc _free _rasto_v1_abi_version _rasto_v1_last_error
        _rasto_v1_decode _rasto_v1_from_pixels _rasto_v1_apply _rasto_v1_encode
        _rasto_v1_pack _rasto_v1_pixels _rasto_v1_bytes_data _rasto_v1_bytes_size
        _rasto_v1_bytes_free _rasto_v1_image_free)
    list(JOIN rasto_wasm_exports "," rasto_wasm_exports)
    target_link_options(rasto_wasm PRIVATE --no-entry
        "SHELL:-sEXPORTED_FUNCTIONS=${rasto_wasm_exports}"
        -sEXPORTED_RUNTIME_METHODS=UTF8ToString
        -sMODULARIZE=1 -sEXPORT_ES6=1 -sENVIRONMENT=web,node
        -sALLOW_MEMORY_GROWTH=1 -sFILESYSTEM=0)
    return()
endif()

add_library(rasto ${rasto_sources})
add_library(rasto::rasto ALIAS rasto)
target_compile_features(rasto PUBLIC c_std_99)
target_compile_definitions(rasto PRIVATE RASTO_EXPORTS)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(rasto PRIVATE -Wall -Wextra -ffp-contract=off -fno-math-errno)
endif()
target_include_directories(rasto PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
link_codecs(rasto)
if(UNIX)
    target_link_libraries(rasto PRIVATE m)
endif()
if(NOT BUILD_SHARED_LIBS)
    install(FILES "${jpeg_archive}" DESTINATION ${CMAKE_INSTALL_LIBDIR} RENAME librasto_jpeg.a)
elseif(ANDROID OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(rasto PRIVATE -Wl,--gc-sections)
endif()
set_target_properties(rasto PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)

install(TARGETS rasto EXPORT RastoTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
set(package_dir ${CMAKE_INSTALL_LIBDIR}/cmake/rasto)
configure_package_config_file(cmake/rastoConfig.cmake.in ${CMAKE_CURRENT_BINARY_DIR}/rastoConfig.cmake
    INSTALL_DESTINATION ${package_dir})
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/rastoConfigVersion.cmake
    COMPATIBILITY SameMinorVersion)
install(EXPORT RastoTargets NAMESPACE rasto:: DESTINATION ${package_dir})
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/rastoConfig.cmake
              ${CMAKE_CURRENT_BINARY_DIR}/rastoConfigVersion.cmake DESTINATION ${package_dir})
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/rasto)

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    include(CTest)
    if(BUILD_TESTING)
        enable_language(CXX)
        set(CMAKE_CXX_STANDARD 17)
        find_package(Threads REQUIRED)
        add_executable(rasto_tests tests/core.cpp)
        target_link_libraries(rasto_tests PRIVATE rasto Threads::Threads)
        add_test(NAME core COMMAND rasto_tests)
        add_executable(rasto_c_tests tests/c_api.c)
        target_link_libraries(rasto_c_tests PRIVATE rasto)
        add_test(NAME c_abi COMMAND rasto_c_tests)
        add_executable(rasto_parity_reference tests/parity_reference.cpp)
        target_link_libraries(rasto_parity_reference PRIVATE rasto)
    endif()
endif()
option(RASTO_BUILD_BENCHMARK "Build the standalone processing benchmark" OFF)
if(RASTO_BUILD_BENCHMARK)
    enable_language(CXX)
    add_executable(rasto_bench bench/pipeline.cpp)
    target_compile_features(rasto_bench PRIVATE cxx_std_17)
    target_link_libraries(rasto_bench PRIVATE rasto)
endif()

set(license_dir ${CMAKE_INSTALL_DATADIR}/licenses/rasto)
install(FILES ${rasto_png_src}/LICENSE DESTINATION ${license_dir} RENAME LICENSE-libpng)
install(FILES ${rasto_z_src}/LICENSE DESTINATION ${license_dir} RENAME LICENSE-zlib)
install(FILES ${rasto_jpeg_src}/LICENSE.md ${rasto_jpeg_src}/README.ijg DESTINATION ${license_dir})
