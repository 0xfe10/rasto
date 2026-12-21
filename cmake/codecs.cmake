include(FetchContent)
include(ExternalProject)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

# Populate sources only. Build the PNG and deflate objects into Rasto itself.
function(codec name repo tag hash)
    FetchContent_Declare(${name}
        URL https://codeload.github.com/${repo}/tar.gz/refs/tags/${tag}
        URL_HASH SHA256=${hash} SOURCE_SUBDIR unused)
    FetchContent_MakeAvailable(${name})
    set(${name}_src "${${name}_SOURCE_DIR}" PARENT_SCOPE)
endfunction()
codec(rasto_png pnggroup/libpng v1.6.58 a9d4df463d36a6e5f9c29bd6f4967312d17e996c1854f3511f833924eb1993cf)
codec(rasto_z madler/zlib v1.3.2 b99a0b86c0ba9360ec7e78c4f1e43b1cbdf1e6936c8fa0f6835c0cd694a495a1)
codec(rasto_jpeg libjpeg-turbo/libjpeg-turbo 3.1.3 3a13a5ba767dc8264bc40b185e41368a80d5d5f945944d1dbaa4b2fb0099f4e5)

configure_file(${rasto_png_src}/scripts/pnglibconf.h.prebuilt pnglibconf.h COPYONLY)
set(png_files png.c pngerror.c pngget.c pngmem.c pngpread.c pngread.c pngrio.c
    pngrtran.c pngrutil.c pngset.c pngtrans.c pngwio.c pngwrite.c pngwtran.c pngwutil.c)
set(z_files adler32.c compress.c crc32.c deflate.c infback.c inffast.c inflate.c
    inftrees.c trees.c uncompr.c zutil.c)
list(TRANSFORM png_files PREPEND "${rasto_png_src}/")
list(TRANSFORM z_files PREPEND "${rasto_z_src}/")
add_library(rasto_png_objects OBJECT ${png_files} ${z_files})
set_target_properties(rasto_png_objects PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
target_include_directories(rasto_png_objects PRIVATE ${rasto_png_src} ${rasto_z_src} ${CMAKE_CURRENT_BINARY_DIR})
target_compile_definitions(rasto_png_objects PRIVATE PNG_ARM_NEON_OPT=0)
target_compile_options(rasto_png_objects PRIVATE -Os -ffunction-sections -fdata-sections)

# libjpeg-turbo requires a standalone configuration. Forward the target toolchain.
set(jpeg_dir "${CMAKE_CURRENT_BINARY_DIR}/jpeg")
set(jpeg_archive "${jpeg_dir}/libjpeg.a")
set(jpeg_options)
foreach(var CMAKE_MAKE_PROGRAM CMAKE_TOOLCHAIN_FILE ANDROID_ABI ANDROID_PLATFORM
            CMAKE_OSX_ARCHITECTURES CMAKE_OSX_SYSROOT CMAKE_OSX_DEPLOYMENT_TARGET)
    if(${var})
        list(APPEND jpeg_options "-D${var}=${${var}}")
    endif()
endforeach()
# Setting the system name alone makes CMake treat native macOS as a cross
# build. For iOS, libjpeg-turbo also requires an explicit processor name.
if(APPLE AND CMAKE_CROSSCOMPILING)
    list(APPEND jpeg_options -DCMAKE_SYSTEM_NAME=${CMAKE_SYSTEM_NAME}
        -DCMAKE_SYSTEM_PROCESSOR=${CMAKE_OSX_ARCHITECTURES})
endif()
if(EMSCRIPTEN)
    list(APPEND jpeg_options -DWITH_SIMD=OFF)
endif()
ExternalProject_Add(rasto_jpeg_build
    SOURCE_DIR "${rasto_jpeg_src}" BINARY_DIR "${jpeg_dir}"
    CMAKE_ARGS ${jpeg_options} -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR> -DCMAKE_BUILD_TYPE=Release -DCMAKE_POSITION_INDEPENDENT_CODE=ON
        "-DCMAKE_C_FLAGS_RELEASE=-Os -DNDEBUG -ffunction-sections -fdata-sections -fvisibility=hidden"
        -DENABLE_SHARED=OFF -DWITH_TURBOJPEG=OFF -DWITH_TOOLS=OFF
    BUILD_COMMAND ${CMAKE_COMMAND} --build . --target jpeg-static --parallel 2
    BUILD_BYPRODUCTS "${jpeg_archive}" INSTALL_COMMAND "")

function(link_codecs target)
    add_dependencies(${target} rasto_jpeg_build)
    target_sources(${target} PRIVATE $<TARGET_OBJECTS:rasto_png_objects>)
    target_include_directories(${target} PRIVATE ${rasto_png_src} ${rasto_z_src}
        ${CMAKE_CURRENT_BINARY_DIR} ${rasto_jpeg_src}/src ${jpeg_dir})
    target_link_libraries(${target} PRIVATE "$<BUILD_INTERFACE:${jpeg_archive}>")
endfunction()
