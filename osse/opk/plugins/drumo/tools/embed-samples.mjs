#!/usr/bin/env node
// Embeds the DrumO sample bank into the plugin binary.
//
//   node tools/embed-samples.mjs --manifest samples/manifest.json --out <dir>
//
// Reads every WAV/AIFF in the manifest, decodes it to mono 16-bit PCM at its
// native sample rate, concatenates the PCM into one blob, base64-encodes the
// blob and writes:
//
//   DrumoSampleBank.generated.h   metadata + declarations
//   DrumoSampleBank.cpp           kit/pad tables and the one-time decoder
//   DrumoSampleData_<n>.cpp       base64 chunks (one TU each, MSVC C1060)
//
// Only WAV and AIFF are accepted; anything else fails the build loudly.

import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { basename, dirname, join, resolve } from 'node:path';

const PAD_COUNT = 16;
const CHUNK_CHARS = 8000; // one MSVC string literal piece
const BYTES_PER_TU = 1024 * 1024;

// ------------------------------------------------------------------ args --
function arg(name, fallback) {
  const index = process.argv.indexOf(`--${name}`);
  return index >= 0 ? process.argv[index + 1] : fallback;
}

const manifestPath = resolve(arg('manifest', 'samples/manifest.json'));
const outDir = resolve(arg('out', 'build/drumo-samples'));
const requestedChunks = Number(arg('chunks', '0')) || 0;
const embedFx = Number(arg('fx', '1')) !== 0;
const manifest = JSON.parse(readFileSync(manifestPath, 'utf8'));

// ------------------------------------------------------------------ wav --
function parseWav(buffer) {
  if (buffer.toString('ascii', 0, 4) !== 'RIFF' || buffer.toString('ascii', 8, 12) !== 'WAVE') {
    throw new Error('not a RIFF/WAVE file');
  }
  let format = 0;
  let channels = 0;
  let sampleRate = 0;
  let bits = 0;
  let dataOffset = -1;
  let dataSize = 0;

  let offset = 12;
  while (offset + 8 <= buffer.length) {
    const id = buffer.toString('ascii', offset, offset + 4);
    const size = buffer.readUInt32LE(offset + 4);
    const body = offset + 8;
    if (id === 'fmt ') {
      format = buffer.readUInt16LE(body);
      channels = buffer.readUInt16LE(body + 2);
      sampleRate = buffer.readUInt32LE(body + 4);
      bits = buffer.readUInt16LE(body + 14);
      if (format === 0xfffe && size >= 40) {
        format = buffer.readUInt16LE(body + 24); // SubFormat GUID first two bytes
      }
    } else if (id === 'data') {
      dataOffset = body;
      dataSize = size;
    }
    offset = body + size + (size & 1);
  }
  if (dataOffset < 0 || channels < 1 || sampleRate < 1) throw new Error('missing fmt or data chunk');

  const bytesPerSample = Math.max(1, Math.ceil(bits / 8));
  const frames = Math.floor(dataSize / (bytesPerSample * channels));
  const out = new Float32Array(frames);

  const read = (i) => {
    const p = dataOffset + i * bytesPerSample;
    if (format === 3) {
      return bits === 64 ? buffer.readDoubleLE(p) : buffer.readFloatLE(p);
    }
    if (bits === 8) return (buffer.readUInt8(p) - 128) / 128;
    if (bits === 16) return buffer.readInt16LE(p) / 32768;
    if (bits === 24) {
      const v = (buffer[p] | (buffer[p + 1] << 8) | (buffer[p + 2] << 16)) << 8 >> 8;
      return v / 8388608;
    }
    if (bits === 32) return buffer.readInt32LE(p) / 2147483648;
    throw new Error(`unsupported WAV bit depth ${bits}`);
  };

  for (let f = 0; f < frames; f += 1) {
    let sum = 0;
    for (let c = 0; c < channels; c += 1) sum += read(f * channels + c);
    out[f] = sum / channels;
  }
  return { sampleRate, channels: 1, frames, data: out };
}

// ----------------------------------------------------------------- aiff --
function readExtended80(buffer, offset) {
  // 80-bit IEEE 754 extended: 1 sign bit, 15 exponent bits, explicit integer bit.
  const exponent = buffer.readUInt16BE(offset) & 0x7fff;
  const hi = buffer.readUInt32BE(offset + 2);
  const lo = buffer.readUInt32BE(offset + 6);
  if (exponent === 0 && hi === 0 && lo === 0) return 0;
  const value = hi * 2 ** 32 + lo;
  return value * 2 ** (exponent - 16383 - 63);
}

function parseAiff(buffer) {
  const form = buffer.toString('ascii', 0, 4);
  const kind = buffer.toString('ascii', 8, 12);
  if (form !== 'FORM' || (kind !== 'AIFF' && kind !== 'AIFC')) throw new Error('not an AIFF/AIFC file');

  let channels = 0;
  let frames = 0;
  let bits = 0;
  let sampleRate = 0;
  let compression = 'NONE';
  let ssndOffset = -1;
  let ssndSize = 0;

  let offset = 12;
  while (offset + 8 <= buffer.length) {
    const id = buffer.toString('ascii', offset, offset + 4);
    const size = buffer.readUInt32BE(offset + 4);
    const body = offset + 8;
    if (id === 'COMM') {
      channels = buffer.readUInt16BE(body);
      frames = buffer.readUInt32BE(body + 2);
      bits = buffer.readUInt16BE(body + 6);
      sampleRate = readExtended80(buffer, body + 8);
      if (kind === 'AIFC' && size >= 22) compression = buffer.toString('ascii', body + 18, body + 22);
    } else if (id === 'SSND') {
      const dataOffset = buffer.readUInt32BE(body);
      ssndOffset = body + 8 + dataOffset;
      ssndSize = size - 8 - dataOffset;
    }
    offset = body + size + (size & 1);
  }
  if (ssndOffset < 0 || channels < 1 || sampleRate < 1) throw new Error('missing COMM or SSND chunk');

  const littleEndian = compression === 'sowt';
  if (!['NONE', 'twos', 'sowt', 'raw '].includes(compression)) {
    throw new Error(`unsupported AIFC compression "${compression}"`);
  }
  const bytesPerSample = Math.max(1, Math.ceil(bits / 8));
  const available = Math.floor(ssndSize / (bytesPerSample * channels));
  const count = frames > 0 ? Math.min(frames, available) : available;
  const out = new Float32Array(count);

  const read = (i) => {
    const p = ssndOffset + i * bytesPerSample;
    if (bits === 8) return buffer.readInt8(p) / 128;
    if (bits === 16) return (littleEndian ? buffer.readInt16LE(p) : buffer.readInt16BE(p)) / 32768;
    if (bits === 24) {
      const b0 = buffer[p];
      const b1 = buffer[p + 1];
      const b2 = buffer[p + 2];
      const v = littleEndian ? (b0 | (b1 << 8) | (b2 << 16)) : ((b0 << 16) | (b1 << 8) | b2);
      return (v << 8 >> 8) / 8388608;
    }
    if (bits === 32) return (littleEndian ? buffer.readInt32LE(p) : buffer.readInt32BE(p)) / 2147483648;
    throw new Error(`unsupported AIFF bit depth ${bits}`);
  };

  for (let f = 0; f < count; f += 1) {
    let sum = 0;
    for (let c = 0; c < channels; c += 1) sum += read(f * channels + c);
    out[f] = sum / channels;
  }
  return { sampleRate: Math.round(sampleRate), channels: 1, frames: count, data: out };
}

function decode(file) {
  const buffer = readFileSync(file);
  const head = buffer.toString('ascii', 0, 4);
  if (head === 'RIFF') return parseWav(buffer);
  if (head === 'FORM') return parseAiff(buffer);
  throw new Error(`unsupported audio format (${basename(file)})`);
}

// ------------------------------------------------------------ pitch detect --
// YIN-style fundamental estimate for a drum one-shot. Returns 0 Hz when the
// sound is too short or too noisy to call (hats, snares, claps).
function detectPitch(data, sampleRate) {
  const factor = Math.max(1, Math.round(sampleRate / 8000));
  const decimated = [];
  for (let i = 0; i < data.length; i += factor) {
    let sum = 0;
    let count = 0;
    for (let j = i; j < Math.min(i + factor, data.length); j += 1) {
      sum += data[j];
      count += 1;
    }
    decimated.push(sum / count);
  }
  const rate = sampleRate / factor;
  const window = Math.min(1024, decimated.length);
  if (window < 256) return 0;

  const minLag = Math.max(2, Math.floor(rate / 1000)); // 1 kHz ceiling
  const maxLag = Math.min(Math.floor(rate / 25), window - 1); // 25 Hz floor
  if (maxLag <= minLag + 2) return 0;
  const start = Math.max(0, Math.min(Math.floor(decimated.length * 0.02), decimated.length - window - maxLag));

  const diff = new Float64Array(maxLag + 2);
  for (let tau = minLag; tau <= maxLag; tau += 1) {
    let sum = 0;
    for (let i = 0; i < window; i += 1) {
      const delta = decimated[start + i] - decimated[start + i + tau];
      sum += delta * delta;
    }
    diff[tau] = sum;
  }

  let running = 0;
  const cmnd = new Float64Array(maxLag + 2);
  for (let tau = minLag; tau <= maxLag; tau += 1) {
    running += diff[tau];
    cmnd[tau] = running > 0 ? (diff[tau] * (tau - minLag + 1)) / running : 1;
  }

  let tau = -1;
  for (let t = minLag + 1; t <= maxLag; t += 1) {
    if (cmnd[t] < 0.25) {
      while (t + 1 <= maxLag && cmnd[t + 1] < cmnd[t]) t += 1;
      tau = t;
      break;
    }
  }
  if (tau < 0) {
    let best = minLag;
    for (let t = minLag; t <= maxLag; t += 1) if (cmnd[t] < cmnd[best]) best = t;
    if (cmnd[best] > 0.6) return 0;
    tau = best;
  }

  const a = cmnd[tau - 1];
  const b = cmnd[tau];
  const c = cmnd[tau + 1] ?? b;
  const denominator = a - 2 * b + c;
  const shift = denominator !== 0 ? (a - c) / (2 * denominator) : 0;
  const period = tau + Math.max(-0.5, Math.min(0.5, shift));
  return period > 0 ? rate / period : 0;
}

// ------------------------------------------------------------------ main --
const samples = [];
const pads = [];
const kits = [];
let cursor = 0; // in int16 frames

const pcm = [];
for (const kit of manifest.kits) {
  if (kit.pads.length > PAD_COUNT) throw new Error(`${kit.id}: more than ${PAD_COUNT} pads`);
  const padEntries = [];
  for (let slot = 0; slot < PAD_COUNT; slot += 1) {
    const pad = kit.pads[slot];
    if (!pad) {
      // Machines with fewer than 16 sounds keep silent pads.
      padEntries.push({ label: '-', role: 'empty', sample: -1 });
      continue;
    }
    const decoded = decode(join(dirname(manifestPath), pad.local));
    if (decoded.frames === 0) throw new Error(`${pad.local}: no audio frames`);
    const index = samples.length;
    samples.push({
      offset: cursor,
      frames: decoded.frames,
      sampleRate: decoded.sampleRate,
      hz: detectPitch(decoded.data, decoded.sampleRate),
      file: pad.local,
    });
    for (let i = 0; i < decoded.frames; i += 1) {
      const v = Math.max(-1, Math.min(1, decoded.data[i]));
      pcm.push(Math.round(v * 32767));
    }
    cursor += decoded.frames;
    padEntries.push({ label: pad.label, role: pad.role, sample: index });
  }
  kits.push({ id: kit.id, name: kit.name, label: kit.label, pads: padEntries });
}

// FX bank pads share the sample blob with the drum kits. With --fx 0 the pads
// stay (labels, roles, notes) but carry no audio: the shipped build is empty
// and users load their own WAVs into the slots.
const fxPads = [];
for (const [index, pad] of (manifest.fx ?? []).entries()) {
  if (!embedFx) {
    // Shipped build: empty generic slots (no third-party names in the bank).
    fxPads.push({ label: `FX ${String(index + 1).padStart(2, '0')}`, role: pad.role ?? 'fx', sample: -1, index });
    continue;
  }
  const decoded = decode(join(dirname(manifestPath), pad.local));
  if (decoded.frames === 0) throw new Error(`${pad.local}: no audio frames`);
  const sample = samples.length;
  samples.push({
    offset: cursor,
    frames: decoded.frames,
    sampleRate: decoded.sampleRate,
    hz: detectPitch(decoded.data, decoded.sampleRate),
    file: pad.local,
  });
  for (let i = 0; i < decoded.frames; i += 1) {
    const v = Math.max(-1, Math.min(1, decoded.data[i]));
    pcm.push(Math.round(v * 32767));
  }
  cursor += decoded.frames;
  fxPads.push({ label: pad.label, role: pad.role ?? 'fx', sample, index });
}

const blob = Buffer.alloc(pcm.length * 2);
for (let i = 0; i < pcm.length; i += 1) blob.writeInt16LE(pcm[i], i * 2);
const base64 = blob.toString('base64');

// Split base64 at 4-char boundaries so every chunk decodes on its own.
const chunks = [];
if (requestedChunks > 0) {
  const totalGroups = Math.ceil(base64.length / 4);
  const groupsPerChunk = Math.ceil(totalGroups / requestedChunks);
  const charsPerChunk = groupsPerChunk * 4;
  for (let offset = 0; offset < base64.length; offset += charsPerChunk) {
    chunks.push(base64.slice(offset, offset + charsPerChunk));
  }
  while (chunks.length < requestedChunks) chunks.push('');
} else {
  const chunkBytes = Math.ceil(BYTES_PER_TU / 3) * 3;
  const chunkGroups = Math.ceil(chunkBytes / 3);
  const chunkChars = chunkGroups * 4;
  for (let offset = 0; offset < base64.length; offset += chunkChars) {
    chunks.push(base64.slice(offset, offset + chunkChars));
  }
}

mkdirSync(outDir, { recursive: true });

const cppString = (text) => JSON.stringify(text);

// ---------------------------------------------------------- chunk TUs --
const chunkDecodedBytes = [];
chunks.forEach((chunk, index) => {
  const padding = chunk.endsWith('==') ? 2 : chunk.endsWith('=') ? 1 : 0;
  chunkDecodedBytes.push((chunk.length / 4) * 3 - padding);
  let source = '// Generated by tools/embed-samples.mjs. Do not edit.\n';
  source += 'namespace drumo::bank {\n\n';
  source += `extern const char kChunk${index}[] =\n`;
  if (chunk.length === 0) {
    source += '    ""\n';
  }
  for (let inner = 0; inner < chunk.length; inner += CHUNK_CHARS) {
    source += `    R"DRUMO(${chunk.slice(inner, inner + CHUNK_CHARS)})DRUMO"\n`;
  }
  source += '    ;\n\n} // namespace drumo::bank\n';
  writeFileSync(join(outDir, `DrumoSampleData_${index}.cpp`), source);
});

// ------------------------------------------------------------ header --
let header = `// Generated by tools/embed-samples.mjs. Do not edit.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace drumo::bank {

inline constexpr int kNumKits = ${kits.length};
inline constexpr int kNumPads = ${PAD_COUNT};
inline constexpr int kNumFxPads = ${fxPads.length};
inline constexpr int kNumSamples = ${samples.length};
inline constexpr int kNumChunks = ${chunks.length};
inline constexpr std::uint64_t kBlobBytes = ${blob.length}ull;

struct SampleInfo {
    std::uint32_t offset;   // in int16 frames into the decoded blob
    std::uint32_t frames;
    float sampleRate;
    float detectedHz;       // 0 = no clear fundamental (noise-based drum)
};

struct PadInfo {
    const char* label;
    const char* role;
    int sample;
};

struct KitInfo {
    const char* id;
    const char* name;
    const char* label;
    PadInfo pads[kNumPads];
};

extern const KitInfo kKits[kNumKits];
extern const PadInfo kFxPads[kNumFxPads];
extern const SampleInfo kSamples[kNumSamples];

// Decoded little-endian 16-bit mono PCM, shared by every kit. Decoded once on
// first use (message thread; never call this from the audio thread).
std::span<const std::int16_t> sampleData();

} // namespace drumo::bank
`;
writeFileSync(join(outDir, 'DrumoSampleBank.generated.h'), header);

// --------------------------------------------------------------- tables --
let tables = `// Generated by tools/embed-samples.mjs. Do not edit.
#include "DrumoSampleBank.generated.h"

#include <vector>

namespace drumo::bank {

const SampleInfo kSamples[kNumSamples] = {
`;
for (const sample of samples) {
  tables += `    {${sample.offset}u, ${sample.frames}u, ${sample.sampleRate}.0f, ${sample.hz.toFixed(3)}f}, // ${sample.file}\n`;
}
tables += '};\n\nconst KitInfo kKits[kNumKits] = {\n';
for (const kit of kits) {
  tables += `    {"${kit.id}", "${kit.name}", "${kit.label}", {\n`;
  for (const pad of kit.pads) {
    tables += `        {${cppString(pad.label)}, ${cppString(pad.role)}, ${pad.sample}},\n`;
  }
  tables += '    }},\n';
}
tables += '};\n\nconst PadInfo kFxPads[kNumFxPads] = {\n';
for (const pad of fxPads) {
  tables += `    {${cppString(pad.label)}, ${cppString(pad.role)}, ${pad.sample}},\n`;
}
tables += `};

// ---------------------------------------------------------------- decode --
namespace {

int base64Value(char c) noexcept
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

std::size_t decodeChunk(const char* chunk, std::uint8_t* out) noexcept
{
    std::size_t written = 0;
    int accumulator = 0;
    int bits = 0;
    for (const char* p = chunk; *p != 0; ++p) {
        const int value = base64Value(*p);
        if (value < 0) continue;
        accumulator = (accumulator << 6) | value;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[written++] = static_cast<std::uint8_t>((accumulator >> bits) & 0xFF);
        }
    }
    return written;
}

} // namespace
`;
for (let i = 0; i < chunks.length; i += 1) {
  tables += `extern const char kChunk${i}[];\n`;
}
tables += `
std::span<const std::int16_t> sampleData()
{
    static const std::vector<std::int16_t> kData = [] {
        std::vector<std::int16_t> data(static_cast<std::size_t>(kBlobBytes / 2), 0);
        auto* bytes = reinterpret_cast<std::uint8_t*>(data.data());
`;
const offsets = [];
{
  let byteOffset = 0;
  for (let i = 0; i < chunks.length; i += 1) {
    offsets.push(byteOffset);
    byteOffset += chunkDecodedBytes[i];
  }
}
for (let i = 0; i < chunks.length; i += 1) {
  tables += `        decodeChunk(kChunk${i}, bytes + ${offsets[i]}u);\n`;
}
tables += `        return data;
    }();
    return kData;
}

} // namespace drumo::bank
`;
writeFileSync(join(outDir, 'DrumoSampleBank.cpp'), tables);

console.log(
  `DrumO: embedded ${samples.length} samples from ${kits.length} kits + ${fxPads.filter((p) => p.sample >= 0).length} FX pads ` +
    `(${(blob.length / 1024 / 1024).toFixed(2)} MB PCM, ${chunks.length} base64 chunks)`,
);
