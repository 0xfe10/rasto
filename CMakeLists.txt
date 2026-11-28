cmake_minimum_required(VERSION 3.16)
project(rasto VERSION 0.1.0 LANGUAGES CXX)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
find_package(OpenCV 4 REQUIRED COMPONENTS core imgproc imgcodecs)

add_library(rasto src/c_api.cpp src/geometry.cpp src/codec.cpp src/enhance.cpp src/print.cpp)
add_library(rasto::rasto ALIAS rasto)
target_compile_features(rasto PUBLIC cxx_std_17)
target_compile_definitions(rasto PRIVATE RASTO_EXPORTS)
target_include_directories(rasto PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(rasto PUBLIC opencv_core PRIVATE opencv_imgproc opencv_imgcodecs)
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
        add_executable(rasto_tests tests/core.cpp)
        target_link_libraries(rasto_tests PRIVATE rasto)
        add_test(NAME core COMMAND rasto_tests)
        enable_language(C)
        add_executable(rasto_c_tests tests/c_api.c)
        target_link_libraries(rasto_c_tests PRIVATE rasto)
        add_test(NAME c_abi COMMAND rasto_c_tests)
    endif()
endif()
option(RASTO_BUILD_BENCHMARK "Build the standalone processing benchmark" OFF)
if(RASTO_BUILD_BENCHMARK)
    add_executable(rasto_bench bench/pipeline.cpp)
    target_link_libraries(rasto_bench PRIVATE rasto)
endif()
