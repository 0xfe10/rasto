# Rasto

Rasto is a C99 image processing library for raster editing, document enhancement and monochrome printing. Decode an image once, apply any number of operations in memory, then encode the result or pack the dots for a printer.

## Build and use

Native and WebAssembly builds need no OpenCV installation. Use CMake 3.18+
and a C99 compiler. The optional header-only wrapper, C++ tests and benchmark use C++17. Set `-DBUILD_TESTING=OFF` for a C-only build. The first configure downloads
SHA-256-pinned libjpeg-turbo, libpng and zlib sources. For offline builds set
`FETCHCONTENT_SOURCE_DIR_RASTO_JPEG`, `FETCHCONTENT_SOURCE_DIR_RASTO_PNG` and
`FETCHCONTENT_SOURCE_DIR_RASTO_Z` to the corresponding extracted directories.
Install NASM for x86 JPEG SIMD. ARM builds use the toolchain assembler.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
cmake --install build --prefix /your/install/prefix
```

Consumers can use `find_package(rasto CONFIG REQUIRED)` and link `rasto::rasto`, or use the same target with `add_subdirectory`.

```cpp
#include <rasto/rasto.hpp>

rasto::Bytes print_photo(const rasto::Bytes& jpeg) {
    auto photo = rasto::decode(jpeg);
    auto paper = rasto::resize(photo, {576, 0});
    auto dots = rasto::print(paper, rasto::PrintStyle::floyd_plus);
    return rasto::pack_mono(dots);
}
```

## Image and output contracts

- The C++ API now uses Rasto’s own `Image`, `Size`, `Rect` and `Bgr` types. An image contains 8-bit gray, BGR or straight-alpha BGRA pixels. Use `Image(height, width, channels)` for shared storage or `Image(height, width, channels, data, stride)` for a borrowed buffer. Keep borrowed pixels alive for the lifetime of any views.
- Operations treat input pixels as read-only. A C++ crop shares storage. The C++ wrapper copies pixels between mutable images and opaque C handles. Use the C API to batch operations without these copies. Call `clone()` before changing shared pixels independently. Independent calls can run on separate threads. The caller chooses how to schedule work.
- The byte API reads 8-bit JPEG and PNG (including lower-bit-depth PNG) and writes JPEG or PNG. It reads EXIF orientation from JPEG APP1 or PNG eXIf. Disable automatic orientation with `decode(bytes, false)`. Encoded output discards metadata. Additional file formats can be decoded upstream and passed as pixels.
- Geometry bounds are 65,535 per dimension and 64 Mi pixels per image. Decode checks declared dimensions before handing bytes to the codec. Invalid arguments throw `std::invalid_argument`; codec and allocation errors may also propagate.
- Mirror axes describe the **direction of the flip**. A horizontal flip exchanges left and right. Rotations are clockwise, arbitrary angles expand the canvas, and quarter turns preserve exact pixels. Resize uses area sampling for downscaling and bilinear sampling otherwise. Interpolated BGRA edges use premultiplied color. Rotated uncovered pixels are white on gray/BGR and transparent on BGRA.
- PNG preserves alpha. JPEG, enhancement and printing composite transparent pixels onto white. Pass a custom BGR matte to `flatten` if needed. Grayscale output uses 0 for black and 255 for white. Packed output uses 1 for ink, MSB first, with byte-aligned rows and zero padding.

## Operation map

Rasto gives each operation one definition across platforms. The table maps the 24 former image_mirror operations to the C++ API.

| Previous operation | Rasto call or mode |
| --- | --- |
| mirror | mirror with horizontal or vertical Axis |
| rotate | rotate by clockwise degrees |
| rotate90 | turn by signed quarter turns |
| crop | crop using a source-pixel rectangle |
| resize | resize to dimensions or derive one from aspect ratio |
| fixOrientation | orient with any of the eight EXIF values, or decode with automatic orientation |
| removeTransparency | flatten onto a specified matte |
| operates | transform in size, quarter-turn, then flip order |
| sharpness | sharpen with Sharpen::strong |
| sharpness1 | sharpen with Sharpen::light |
| histogram | local_contrast with Contrast::normal (CLAHE) |
| histogram1 | local_contrast with Contrast::ink (stronger CLAHE and erosion) |
| adaptiveThreshold | scan_binary (Gaussian local threshold, 55-pixel window, offset 10) |
| grayFilter | enhance_gray (local contrast and sharpening) |
| scanEnhance | scan_enhance (illumination correction, local contrast and sharpening) |
| dither | dither with Diffusion::floyd_steinberg |
| jarvisJudiceNinkeDither | dither with Diffusion::jarvis_judice_ninke |
| stevensonArceDither | dither with Diffusion::stevenson_arce |
| jjnDitheredImage | print with PrintStyle::enhanced_jjn |
| tattooDither | print with PrintStyle::tattoo (contrast, sharpen, JJN) |
| floydPlus | print with PrintStyle::floyd_plus (tone curve, sharpen, Floyd–Steinberg) |
| sierraWithGamma | print with PrintStyle::sierra_gamma (brightness-dependent gamma and Sierra) |
| copybookDither | print with PrintStyle::copybook (darken midtones and diffuse) |
| textDarken | print with PrintStyle::dark_text (expand dark strokes, sharpen and diffuse) |

## Performance

For print output, resize to the actual paper width before dithering. Error diffusion scans from left to right and retains two to four rows of signed integer error, depending on the kernel. At width 4,000 this consumes at most 64,096 bytes of error storage (four rows, including guard columns). The input, output and any grayscale conversion are separate. Filters run on decoded pixels, so chaining effects introduces no intermediate JPEG or PNG.

Enable `-DRASTO_BUILD_BENCHMARK=ON` and run `build/rasto_bench` to measure Floyd–Steinberg, JJN, and a JPEG-to-packed-print path. Pass a JPEG path to benchmark decode, encode, area resize, quarter turn, arbitrary rotation, sharpening and Sierra printing on a photo. Without arguments it uses deterministic gray ramps. Each operation runs once to warm up, then reports the median of five samples.

## License

Rasto is distributed under the [MIT License](LICENSE). This software is based in part on the work of the Independent JPEG Group. libjpeg-turbo, libpng and zlib retain their respective licenses.

## Stable C ABI

Include `rasto/rasto.h` from C99 or another native consumer. Build with
`-DBUILD_SHARED_LIBS=ON` for dynamic loading. Both shared and static libraries link from C-only projects.
Windows uses the cdecl calling convention. All v1 symbols are prefixed
`rasto_v1_`; the v1 numeric identifiers, parameter layout and ownership rules
remain fixed. An incompatible interface needs a new symbol namespace.

Decode or import pixels into an owned image, apply a single operation or an
ordered batch, then encode or pack the result. The header lists parameters for
each operation. Free every returned image or byte handle once. Copy borrowed
bytes before freeing their owner. A failed operation returns a status and a
thread-local diagnostic without transferring ownership. Independent handles may
be used on separate threads; keep each input alive until its call completes.

## WebAssembly (wasm32)

Push and pull request builds upload `rasto-wasm32.tar.gz` as the `rasto-wasm32`
workflow artifact after native tests and WebAssembly parity checks pass.
Pushing a `v*` tag publishes a [GitHub Release](https://github.com/0xfe10/rasto/releases)
with the tested archive and its SHA-256 checksum once all build jobs pass.

To download and verify a pinned version on Linux, run in an empty directory

```sh
set -e
version=v0.2.0
base="https://github.com/0xfe10/rasto/releases/download/$version"
curl -fLO "$base/rasto-wasm32.tar.gz"
curl -fLO "$base/SHA256SUMS.txt"
sha256sum -c SHA256SUMS.txt
tar -xzf rasto-wasm32.tar.gz
```

Keep the bundled license notices when redistributing the module.
Serve `rasto.mjs` and `rasto.wasm` together, with
`application/wasm` for the binary. The loader works in browsers and Node.js.

```js
import createRasto from './rasto.mjs';

const rasto = await createRasto();
console.log(rasto._rasto_v1_abi_version()); // 1
```

The module exposes `_malloc`, `_free` and every entry point from
`rasto/rasto.h` with a leading underscore. View linear memory through
`HEAPU8` or `HEAPU32`, and read `_rasto_v1_last_error()` with
`UTF8ToString`. A C call can grow memory, so read the heap view again after
calls and copy returned bytes before releasing their handle. On wasm32,
pointers and `size_t` are 4 bytes and `rasto_op_v1` is 32 bytes, with
`degrees` at offset 24. Write fields in little-endian order.

To build locally, first build the native reference using the host instructions
above, then activate Emscripten 3.1.74 and run

```sh
emcmake cmake -S . -B build-wasm -DCMAKE_BUILD_TYPE=Release
cmake --build build-wasm --parallel 2
node tests/wasm_parity.mjs build-wasm/rasto.mjs build/rasto_parity_reference
```

The comparison covers pixels, packed monochrome, encoded PNG/JPEG bytes
and decoded pixels.
