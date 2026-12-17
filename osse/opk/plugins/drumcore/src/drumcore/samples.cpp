#include "drum/samples.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "drum/dmath.h"
#include "drum/dsp.h"
#include "drum/wav.h"

namespace drum {
namespace {

constexpr double kMaxLayerSeconds = 8.0;

// dsp::saturate keeps a 45% wet floor even at drive 0; a sample layer at
// drive 0 must be untouched, so this variant bypasses cleanly at zero.
double softDrive(double x, double amount) {
  const double d = clampd(amount, 0.0, 1.0);
  if (d <= 0.0) return x;
  const double g = 1.0 + 4.0 * d;
  const double shaped = dmath::tanh(g * x) / dmath::tanh(g);
  return lerp(x, shaped, d);
}

double readLinearSample(const std::vector<double>& input, double position) {
  if (input.empty()) return 0.0;
  const double clamped = clampd(position, 0.0, static_cast<double>(input.size() - 1));
  const std::size_t i0 = static_cast<std::size_t>(clamped);
  const std::size_t i1 = std::min(i0 + 1, input.size() - 1);
  const double frac = clamped - static_cast<double>(i0);
  return input[i0] * (1.0 - frac) + input[i1] * frac;
}

double readLinearSampleOrZero(const std::vector<double>& input, double position) {
  if (input.empty() || position < 0.0 || position > static_cast<double>(input.size() - 1)) return 0.0;
  return readLinearSample(input, position);
}

std::vector<double> timeStretchWsola(const std::vector<double>& input, double stretchFactor) {
  if (input.empty() || stretchFactor == 1.0) return input;
  const double factor = clampd(stretchFactor, 0.25, 4.0);
  const std::size_t outputLength =
      std::max<std::size_t>(1, static_cast<std::size_t>(static_cast<double>(input.size()) * factor + 0.5));

  // Larger grain gives smoother tonal sustain; smaller keeps transients tighter.
  std::size_t grain = 2048;
  if (input.size() < 4096) grain = 1024;
  if (input.size() < 1024) grain = std::max<std::size_t>(64, input.size());
  if (grain > input.size()) grain = std::max<std::size_t>(64, input.size());

  const std::size_t hopOut = std::max<std::size_t>(1, grain / 2);  // 50% overlap
  const std::size_t overlapLen = grain > hopOut ? grain - hopOut : 1;
  const double hopIn = static_cast<double>(hopOut) / factor;
  const long tolerance = static_cast<long>(std::max<std::size_t>(hopOut / 2, 32));

  std::vector<double> out(outputLength + grain, 0.0);
  std::vector<double> norm(outputLength + grain, 0.0);
  std::vector<double> window(grain, 1.0);
  if (grain > 1) {
    for (std::size_t k = 0; k < grain; ++k) {
      // Hann window for smooth overlap-add.
      window[k] = 0.5 - 0.5 * dmath::cos_turn(static_cast<double>(k) / static_cast<double>(grain - 1));
    }
  }

  long previousInputPos = 0;
  bool havePrevious = false;
  for (std::size_t outputPos = 0; outputPos < outputLength; outputPos += hopOut) {
    long chosenInputPos = 0;
    if (!havePrevious) {
      chosenInputPos = 0;
    } else {
      const double nominal = static_cast<double>(previousInputPos) + hopIn;
      const long nominalLong = static_cast<long>(nominal + 0.5);
      const long searchLo = std::max(0L, nominalLong - tolerance);
      const long sourceLast = static_cast<long>(input.size() > 0 ? input.size() - 1 : 0);
      const long searchHi = std::min(sourceLast, nominalLong + tolerance);
      chosenInputPos = std::max(0L, std::min(sourceLast, nominalLong));

      if (searchLo <= searchHi) {
        // Normalized correlation over the overlap region (WSOLA).
        double referenceEnergy = 0.0;
        for (std::size_t k = 0; k < overlapLen; ++k) {
          const double v = readLinearSampleOrZero(
              input, static_cast<double>(previousInputPos + static_cast<long>(hopOut + k)));
          referenceEnergy += v * v;
        }
        double bestScore = -1e30;
        for (long candidate = searchLo; candidate <= searchHi; ++candidate) {
          double cross = 0.0;
          double candidateEnergy = 0.0;
          for (std::size_t k = 0; k < overlapLen; ++k) {
            const double ref = readLinearSampleOrZero(
                input, static_cast<double>(previousInputPos + static_cast<long>(hopOut + k)));
            const double cur = readLinearSampleOrZero(input, static_cast<double>(candidate + static_cast<long>(k)));
            cross += ref * cur;
            candidateEnergy += cur * cur;
          }
          const double denom = std::sqrt(referenceEnergy * candidateEnergy) + 1e-30;
          // Small bias toward nominal position to avoid drift on ambiguous regions.
          const double distance = std::fabs(static_cast<double>(candidate - nominalLong)) /
                                  static_cast<double>(std::max<long>(1, tolerance));
          const double score = (cross / denom) - 0.02 * distance;
          if (score > bestScore) {
            bestScore = score;
            chosenInputPos = candidate;
          }
        }
      }
    }

    const std::size_t inputPos = static_cast<std::size_t>(std::max(0L, chosenInputPos));
    for (std::size_t k = 0; k < grain; ++k) {
      const double sourcePos = static_cast<double>(inputPos + k);
      const double value = readLinearSampleOrZero(input, sourcePos);
      const double w = window[k];
      out[outputPos + k] += value * w;
      norm[outputPos + k] += w;
    }
    previousInputPos = chosenInputPos;
    havePrevious = true;
  }

  out.resize(outputLength);
  for (std::size_t i = 0; i < outputLength; ++i) {
    if (norm[i] > 1e-9) out[i] /= norm[i];
  }
  return out;
}

std::string findRubberBandExecutable() {
  if (const char* configured = std::getenv("DRUMCORE_RUBBERBAND")) {
    if (configured[0] != '\0' && std::filesystem::exists(configured)) return configured;
  }
  if (const char* configured = std::getenv("RUBBERBAND")) {
    if (configured[0] != '\0' && std::filesystem::exists(configured)) return configured;
  }
#ifdef _WIN32
  const char* names[] = {"rubberband.exe", "rubberband-r3.exe"};
  for (const char* name : names) {
    char buffer[MAX_PATH];
    DWORD n = SearchPathA(nullptr, name, nullptr, MAX_PATH, buffer, nullptr);
    if (n > 0 && n < MAX_PATH && std::filesystem::exists(buffer)) return std::string(buffer);
  }
#else
  const char* names[] = {"rubberband", "rubberband-r3"};
  for (const char* name : names) {
    std::string cmd = "command -v ";
    cmd += name;
    cmd += " 2>/dev/null";
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) continue;
    char buffer[1024];
    std::string out;
    while (std::fgets(buffer, sizeof(buffer), pipe)) out += buffer;
    pclose(pipe);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ')) out.pop_back();
    if (!out.empty() && std::filesystem::exists(out)) return out;
  }
#endif
  return "";
}

#ifdef _WIN32
static std::string quoteWinArg(const std::string& value) {
  return "\"" + value + "\"";
}
#endif

std::vector<double> rubberBandTimeStretch(const std::vector<double>& input, double srcRate, double stretchFactor,
                                          std::string* errorOut) {
  const std::string exe = findRubberBandExecutable();
  if (exe.empty()) {
    if (errorOut) *errorOut = "rubberband executable not configured";
    return {};
  }
  if (input.empty() || !(srcRate > 0.0)) {
    if (errorOut) *errorOut = "invalid input for rubberband stretch";
    return {};
  }

  const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
  const std::filesystem::path tmp = std::filesystem::temp_directory_path();
  const std::filesystem::path inPath = tmp / ("drumcore_rb_in_" + std::to_string(nonce) + ".wav");
  const std::filesystem::path outPath = tmp / ("drumcore_rb_out_" + std::to_string(nonce) + ".wav");

  std::string writeError;
  // Write as 24-bit mono.
  std::vector<float> floatIn;
  floatIn.reserve(input.size());
  for (double v : input) floatIn.push_back(static_cast<float>(v));
  if (!write_wav(inPath.string(), floatIn.data(), floatIn.size(), 1, srcRate, 24, &writeError)) {
    if (errorOut) *errorOut = "rubberband temp write failed: " + writeError;
    return {};
  }

  std::ostringstream cmd;
#ifdef _WIN32
  cmd << quoteWinArg(exe) << " -t " << stretchFactor << " --quiet "
      << quoteWinArg(inPath.string()) << " " << quoteWinArg(outPath.string());
  // Run without shell expansion.
  SECURITY_ATTRIBUTES security{};
  security.nLength = sizeof(security);
  security.bInheritHandle = TRUE;
  HANDLE readPipe = nullptr;
  HANDLE writePipe = nullptr;
  std::string output;
  if (CreatePipe(&readPipe, &writePipe, &security, 0) && SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0)) {
    STARTUPINFOA startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = writePipe;
    startup.hStdError = writePipe;
    PROCESS_INFORMATION process{};
    std::string command = cmd.str();
    std::vector<char> commandLine(command.begin(), command.end());
    commandLine.push_back('\0');
    const BOOL launched = CreateProcessA(nullptr, commandLine.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr,
                                         &startup, &process);
    CloseHandle(writePipe);
    if (launched) {
      char buffer[4096];
      DWORD count = 0;
      while (ReadFile(readPipe, buffer, static_cast<DWORD>(sizeof(buffer)), &count, nullptr) && count > 0) {
        output.append(buffer, count);
      }
      WaitForSingleObject(process.hProcess, 120000);
      CloseHandle(process.hProcess);
      CloseHandle(process.hThread);
    } else {
      if (errorOut) *errorOut = "failed to launch rubberband";
    }
    CloseHandle(readPipe);
  } else {
    if (readPipe) CloseHandle(readPipe);
    if (writePipe) CloseHandle(writePipe);
    if (errorOut) *errorOut = "failed to create pipe for rubberband";
  }
#else
  cmd << "'" << exe << "' -t " << stretchFactor << " --quiet '" << inPath.string() << "' '" << outPath.string() << "' 2>&1";
  FILE* pipe = popen(cmd.str().c_str(), "r");
  std::string output;
  if (pipe) {
    char buffer[4096];
    while (std::fgets(buffer, static_cast<int>(sizeof(buffer)), pipe)) output += buffer;
    pclose(pipe);
  }
#endif

  std::vector<double> mono;
  WavInfo info;
  std::string readError;
  const bool ok = read_wav_mono(outPath.string(), mono, &info, &readError);
  std::error_code ec;
  std::filesystem::remove(inPath, ec);
  std::filesystem::remove(outPath, ec);
  if (!ok) {
    if (errorOut) *errorOut = "rubberband output unreadable: " + readError + (output.empty() ? "" : (" / " + output));
    return {};
  }
  return mono;
}

// Time-stretch. Prefers Rubber Band when explicitly configured/selected,
// otherwise uses deterministic built-in WSOLA (transient-guarded).
std::vector<double> timeStretchPreservePitch(const std::vector<double>& input, double stretchFactor, double srcRate = 48000.0) {
  if (input.empty() || stretchFactor == 1.0) return input;
  const double factor = clampd(stretchFactor, 0.25, 4.0);

  const char* backendEnv = std::getenv("DRUMCORE_STRETCH_BACKEND");
  const std::string backend = backendEnv ? backendEnv : "";
  const bool forceWsola = (backend == "wsola" || backend == "builtin");
  const bool wantRubberBand = (!forceWsola && (backend == "rubberband" || backend == "rb" ||
                               std::getenv("DRUMCORE_RUBBERBAND") != nullptr || std::getenv("RUBBERBAND") != nullptr));
  if (wantRubberBand) {
    std::string rbError;
    std::vector<double> stretched = rubberBandTimeStretch(input, srcRate, factor, &rbError);
    if (!stretched.empty()) return stretched;
    const bool explicitConfig = (backend == "rubberband" || backend == "rb" ||
                                 std::getenv("DRUMCORE_RUBBERBAND") != nullptr || std::getenv("RUBBERBAND") != nullptr);
    if (explicitConfig) {
      throw std::runtime_error("rubberband stretch requested but failed: " + (rbError.empty() ? "unknown error" : rbError));
    }
    // Not explicitly configured: fall back to WSOLA.
  }
  if (input.size() < 256) return timeStretchWsola(input, factor);

  // Find attack peak and keep a short attack region mostly intact.
  std::size_t peakIndex = 0;
  double peak = 0.0;
  for (std::size_t i = 0; i < input.size(); ++i) {
    const double a = std::fabs(input[i]);
    if (a > peak) {
      peak = a;
      peakIndex = i;
    }
  }
  // Only apply transient guard when there is a clear attack near the start.
  const std::size_t maxGuardEnd = std::min(input.size(), static_cast<std::size_t>(input.size() / 4));
  if (!(peak > 1e-9) || peakIndex > maxGuardEnd) return timeStretchWsola(input, factor);

  const std::size_t guardSamples = std::min<std::size_t>(input.size() / 3, 2048);
  const std::size_t split = std::min(input.size() - 1, std::max(peakIndex + guardSamples / 2, guardSamples));
  if (split < 128 || input.size() - split < 128) return timeStretchWsola(input, factor);

  std::vector<double> head(input.begin(), input.begin() + static_cast<std::ptrdiff_t>(split));
  std::vector<double> tail(input.begin() + static_cast<std::ptrdiff_t>(split), input.end());

  // Keep head closer to original; absorb most stretch in tail.
  double headFactor = 1.0 + (factor - 1.0) * 0.2;
  headFactor = clampd(headFactor, 0.75, 1.35);
  const std::size_t targetTotal =
      std::max<std::size_t>(2, static_cast<std::size_t>(static_cast<double>(input.size()) * factor + 0.5));
  const std::size_t headTarget = std::max<std::size_t>(32, static_cast<std::size_t>(static_cast<double>(head.size()) * headFactor + 0.5));
  const std::size_t tailTarget = targetTotal > headTarget ? (targetTotal - headTarget)
                                                          : std::max<std::size_t>(32, targetTotal / 2);
  (void)tailTarget;

  std::vector<double> stretchedHead = (std::fabs(headFactor - 1.0) < 0.01) ? head : timeStretchWsola(head, headFactor);
  const std::size_t actualHead = stretchedHead.size();
  const std::size_t tailTargetAdjusted =
      targetTotal > actualHead ? (targetTotal - actualHead) : std::max<std::size_t>(32, tailTarget);
  const double tailFactorAdjusted =
      static_cast<double>(tailTargetAdjusted + std::min<std::size_t>(actualHead, 256)) /
      static_cast<double>(std::max<std::size_t>(1, tail.size()));
  std::vector<double> stretchedTail = timeStretchWsola(tail, clampd(tailFactorAdjusted, 0.25, 4.0));

  // Crossfade join to avoid a seam.
  const std::size_t join =
      std::min<std::size_t>({stretchedHead.size(), stretchedTail.size(), static_cast<std::size_t>(256)});
  std::vector<double> out;
  out.reserve(stretchedHead.size() + stretchedTail.size() - join);
  if (stretchedHead.size() > join)
    out.insert(out.end(), stretchedHead.begin(), stretchedHead.end() - static_cast<std::ptrdiff_t>(join));
  for (std::size_t i = 0; i < join; ++i) {
    const double t = (join > 1) ? static_cast<double>(i) / static_cast<double>(join - 1) : 1.0;
    const double a = stretchedHead[stretchedHead.size() - join + i];
    const double b = stretchedTail[i];
    out.push_back(a * (1.0 - t) + b * t);
  }
  if (stretchedTail.size() > join)
    out.insert(out.end(), stretchedTail.begin() + static_cast<std::ptrdiff_t>(join), stretchedTail.end());

  // Keep length close to requested target.
  if (out.size() > targetTotal) {
    out.resize(targetTotal);
  } else if (out.size() + 64 < targetTotal) {
    // Extend tail smoothly by stretching tail a bit more would be complex; pad with zeros
    // only as a last resort (should be rare).
    out.resize(targetTotal, 0.0);
  }
  return out;
}

}  // namespace

SampleCache::SampleCache(std::string root) : root_(std::move(root)) {
  if (root_.empty()) root_ = ".";
}

std::string SampleCache::resolve(const std::string& path) const {
  std::filesystem::path p(path);
  if (p.is_relative()) p = std::filesystem::path(root_) / p;
  return p.lexically_normal().string();
}

const SampleCache::Asset& SampleCache::load(const std::string& path) const {
  const std::string resolved = resolve(path);
  const auto it = assets_.find(resolved);
  if (it != assets_.end()) return it->second;

  Asset asset;
  asset.path = resolved;
  WavInfo info;
  std::string error;
  if (!read_wav_mono(resolved, asset.mono, &info, &error)) {
    throw std::runtime_error("sample '" + path + "': " + error);
  }
  if (asset.mono.empty() || !std::isfinite(info.sample_rate) || info.sample_rate <= 0.0) {
    throw std::runtime_error("sample '" + path + "': no audio frames");
  }
  for (const double sample : asset.mono) {
    if (!std::isfinite(sample)) {
      throw std::runtime_error("sample '" + path + "': contains a non-finite sample");
    }
  }
  asset.sample_rate = info.sample_rate;
  return assets_.emplace(resolved, std::move(asset)).first->second;
}

std::vector<double> renderSampleLayer(const SampleCache::Asset& asset, const SampleLayer& layer,
                                      double target_sample_rate) {
  auto fail = [&asset](const std::string& why) -> void {
    throw std::runtime_error("sample '" + asset.path + "': " + why);
  };
  if (asset.mono.size() < 2) fail("needs at least two audio frames");
  if (!(target_sample_rate > 0.0)) fail("invalid target sample rate");

  if (!std::isfinite(asset.sample_rate) || asset.sample_rate <= 0.0) fail("invalid source sample rate");
  const double src_rate = asset.sample_rate;
  const double pitch_ratio = dmath::pow(2.0, clampd(layer.pitch, -24.0, 24.0) / 12.0);
  const double step = (src_rate / target_sample_rate) * pitch_ratio;
  if (!(step > 0.0) || !std::isfinite(step)) fail("invalid pitch step");

  const double src_frames = static_cast<double>(asset.mono.size());

  const double endMs = clampd(layer.end_ms, 0.0, 10000.0);
  const double offsetMs = clampd(layer.offset_ms, 0.0, 10000.0);
  const double stretch = clampd(layer.stretch, 0.25, 4.0);
  if (endMs > 0.0 || stretch != 1.0) {
    if (endMs > 0.0 && endMs <= offsetMs) fail("end_ms must be greater than offset_ms");
    const double startPos = clampd(offsetMs * 0.001 * src_rate, 0.0, src_frames - 1.0);
    if (startPos >= src_frames - 1.0) fail("offset_ms is past the end");
    const double endPos = endMs > 0.0
                              ? clampd(endMs * 0.001 * src_rate, startPos + 1.0, src_frames - 1.0)
                              : src_frames - 1.0;
    if (!(endPos > startPos)) fail("source slice has no audio");
    const std::size_t regionCount =
        std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil(endPos - startPos)));
    std::vector<double> region;
    region.reserve(regionCount);
    for (std::size_t i = 0; i < regionCount; ++i) {
      const double pos = startPos + static_cast<double>(i);
      if (pos > endPos && !region.empty()) break;
      region.push_back(readLinearSample(asset.mono, pos));
    }
    if (region.empty()) region.push_back(readLinearSample(asset.mono, startPos));
    if (layer.reverse) std::reverse(region.begin(), region.end());

    SampleCache::Asset shapedSource;
    shapedSource.path = asset.path;
    shapedSource.sample_rate = src_rate;
    shapedSource.mono = timeStretchPreservePitch(region, stretch, src_rate);

    SampleLayer inner = layer;
    inner.offset_ms = 0.0;
    inner.end_ms = 0.0;
    inner.stretch = 1.0;
    inner.reverse = false;
    return renderSampleLayer(shapedSource, inner, target_sample_rate);
  }

  const double skip = offsetMs * 0.001 * src_rate;
  if (skip >= src_frames - 1.0) {
    fail("offset_ms " + std::to_string(layer.offset_ms) + " is past the end");
  }

  const double origin = layer.reverse ? (src_frames - 1.0 - skip) : skip;
  const double available = layer.reverse ? origin : (src_frames - 1.0 - skip);
  if (!(available > 0.0)) fail("no audio after offset");

  // +1 keeps the final source sample at unity pitch (available is the
  // distance between the first and last source frames).
  const double count = available / step + 1.0;
  const std::size_t max_frames =
      static_cast<std::size_t>(std::max(1.0, kMaxLayerSeconds * target_sample_rate));
  const std::size_t frames = static_cast<std::size_t>(
      std::min(count, static_cast<double>(max_frames)));
  if (frames < 2) fail("too short after pitch and offset");

  std::vector<double> out(frames, 0.0);

  const bool tone_active = std::fabs(layer.tone) > 0.01;
  Biquad tone_filter;
  if (tone_active) {
    if (layer.tone < 0.0) {
      const double cutoff =
          clampd(20000.0 * dmath::pow(2.0, layer.tone * 4.4), 200.0, target_sample_rate * 0.45);
      tone_filter.setLowpass(cutoff, 0.707, target_sample_rate);
    } else {
      const double cutoff =
          clampd(20.0 * dmath::pow(2.0, layer.tone * 7.6), 20.0, target_sample_rate * 0.45);
      tone_filter.setHighpass(cutoff, 0.707, target_sample_rate);
    }
  }

  TransientShaper shaper;
  const bool transient_active = layer.transient > 0.001;
  if (transient_active) shaper.set(target_sample_rate, layer.transient);

  DCBlocker dc;
  dc.set(target_sample_rate, 14.0);

  const double decay_mul =
      layer.decay > 0.0 ? Decay::multiplierFor(layer.decay, target_sample_rate) : 1.0;
  double envelope = 1.0;
  const double direction = layer.reverse ? -1.0 : 1.0;

  double peak = 0.0;
  for (std::size_t i = 0; i < frames; ++i) {
    double pos = origin + direction * static_cast<double>(i) * step;
    if (pos < 0.0) pos = 0.0;
    if (pos > src_frames - 1.0) pos = src_frames - 1.0;

    const std::size_t i0 = static_cast<std::size_t>(pos);
    const double frac = pos - static_cast<double>(i0);
    double value = asset.mono[i0];
    if (i0 + 1 < asset.mono.size()) {
      value = value * (1.0 - frac) + asset.mono[i0 + 1] * frac;
    }

    if (tone_active) value = tone_filter.process(value);
    if (transient_active) value = shaper.process(value);
    if (layer.drive > 0.0) value = softDrive(value, layer.drive);
    value = dc.process(value);

    if (layer.decay > 0.0) {
      value *= envelope;
      envelope *= decay_mul;
      if (envelope < 1e-9) envelope = 0.0;
    }

    if (!std::isfinite(value)) fail("produced a non-finite output sample");
    out[i] = value;
    peak = std::max(peak, std::fabs(out[i]));
  }

  // A configured layer that ends up silent is an error, not a reason to fall
  // back to the untouched synth. Fades only run at boundaries the source did
  // not design: a reversed or offset start, and the rendered end.
  if (peak <= 1e-9) fail("renders silent (source silent or fully filtered)");
  if (layer.reverse || layer.offset_ms > 0.0) {
    const std::size_t fade =
        std::min(frames, static_cast<std::size_t>(0.001 * target_sample_rate));
    for (std::size_t i = 0; i < fade; ++i) {
      out[i] *= static_cast<double>(i) / static_cast<double>(fade);
    }
  }
  {
    const std::size_t fade =
        std::min(frames, static_cast<std::size_t>(0.0015 * target_sample_rate));
    for (std::size_t i = 0; i < fade; ++i) {
      out[frames - 1 - i] *= static_cast<double>(i) / static_cast<double>(fade);
    }
  }

  double faded_peak = 0.0;
  for (const double x : out) faded_peak = std::max(faded_peak, std::fabs(x));
  if (faded_peak <= 1e-9) fail("renders silent after fades");
  const double gain = 1.0 / faded_peak;
  for (double& x : out) x *= gain;
  return out;
}

}  // namespace drum
