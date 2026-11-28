import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { resolve } from 'node:path';
import { pathToFileURL } from 'node:url';

const [, , bundle, reference] = process.argv;
const { default: createRasto } = await import(pathToFileURL(resolve(bundle)));
const wasm = await createRasto();
const fixtures = JSON.parse(execFileSync(resolve(reference), { maxBuffer: 32 * 1024 * 1024 }));
assert.equal(wasm._rasto_v1_abi_version(), 1);

function memory(size, callback) {
  const ptr = wasm._malloc(size);
  assert.ok(ptr);
  try {
    return callback(ptr);
  } finally {
    wasm._free(ptr);
  }
}

function check(status) {
  assert.equal(status, 0, wasm.UTF8ToString(wasm._rasto_v1_last_error()));
}

function handle(call, free, callback) {
  return memory(4, (out) => {
    check(call(out));
    const ptr = wasm.HEAPU32[out / 4];
    assert.ok(ptr);
    try {
      return callback(ptr);
    } finally {
      free(ptr);
    }
  });
}

function withInput(hex, callback) {
  const input = Buffer.from(hex, 'hex');
  return memory(input.length, (ptr) => {
    wasm.HEAPU8.set(input, ptr);
    return callback(ptr, input.length);
  });
}

function compareBytes(actual, hex, label) {
  const expected = Buffer.from(hex, 'hex');
  assert.equal(actual.length, expected.length, `${label} length`);
  const difference = actual.findIndex((byte, offset) => byte !== expected[offset]);
  assert.equal(difference, -1, `${label}: first difference at byte ${difference}`);
}

function comparePixels(image, expected, label) {
  memory(20, (out) => {
    check(wasm._rasto_v1_pixels(image, out, out + 4, out + 8, out + 12, out + 16));
    const [data, w, h, c, stride] = wasm.HEAPU32.subarray(out / 4, out / 4 + 5);
    assert.deepEqual([w, h, c], [expected.width, expected.height, expected.channels], label);
    const actual = Buffer.alloc(w * h * c);
    for (let y = 0; y < h; y++) {
      actual.set(wasm.HEAPU8.subarray(data + y * stride, data + y * stride + w * c), y * w * c);
    }
    compareBytes(actual, expected.bytes, label);
  });
}

function bytes(call, expected, label) {
  handle(call, wasm._rasto_v1_bytes_free, (handle) => {
    const ptr = wasm._rasto_v1_bytes_data(handle);
    const length = wasm._rasto_v1_bytes_size(handle);
    compareBytes(wasm.HEAPU8.subarray(ptr, ptr + length), expected, label);
  });
}

let cases = 0;
for (const { input, png, jpeg, cases: samples } of fixtures) {
  withInput(input.bytes, (ptr, size) => {
    handle(
      (out) => wasm._rasto_v1_from_pixels(ptr, size, input.width, input.height, input.channels, input.stride, out),
      wasm._rasto_v1_image_free,
      (source) => {
        for (const [format, expected] of [[1, png], [2, jpeg]]) {
          const label = `${input.channels} channels, codec ${format}`;
          bytes((out) => wasm._rasto_v1_encode(source, format, 83, out), expected.bytes, label);
          withInput(expected.bytes, (encoded, length) =>
            handle((out) => wasm._rasto_v1_decode(encoded, length, 1, out), wasm._rasto_v1_image_free,
              (decoded) => comparePixels(decoded, expected.decoded, label)));
        }
        for (const { name, ops, pixels, packed } of samples) {
          const label = `${input.channels} channels, ${name} ${JSON.stringify(ops)}`;
          memory(Math.max(1, ops.length * 32), (ptr) => {
            const view = new DataView(wasm.HEAPU8.buffer);
            for (const [i, [code, a, b, c, d, degrees]] of ops.entries()) {
              const base = ptr + 32 * i;
              [code, a, b, c, d, 0].forEach((value, j) => view.setInt32(base + j * 4, value, true));
              view.setFloat64(base + 24, degrees, true);
            }
            handle((out) => wasm._rasto_v1_apply(source, ptr, ops.length, out), wasm._rasto_v1_image_free, (result) => {
              comparePixels(result, pixels, label);
              if (packed) bytes((out) => wasm._rasto_v1_pack(result, out), packed, label);
            });
          });
          cases++;
        }
      },
    );
  });
}

memory(4, (out) => {
  wasm.HEAPU32[out / 4] = 42;
  assert.equal(wasm._rasto_v1_decode(0, 0, 1, out), 1);
  assert.equal(wasm.HEAPU32[out / 4], 0);
  assert.match(wasm.UTF8ToString(wasm._rasto_v1_last_error()), /invalid encoded input/);
});
console.log(`Matched ${cases} native pixel cases, PNG and JPEG bytes and decoded pixels, and packed monochrome bytes.`);
