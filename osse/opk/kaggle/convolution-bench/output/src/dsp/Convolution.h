#pragma once

// Zero-latency partitioned convolution for a stereo impulse response.
//
// The IR is split into fixed partitions of B samples:
//   - partition 0 runs as a direct causal FIR, so the dry and wet paths stay
//     sample aligned (no latency to report to the host);
//   - partitions 1..P-1 run in the frequency domain with overlap-save. The
//     tail for output block m is assembled at the end of block m-1, so it is
//     always ready before the first sample that needs it.
//
// prepare()/loadIr() allocate and run on the message thread; process() is
// allocation-free and safe for the audio thread.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

#include "ConvolutionMac.h"
#include "Fft.h"

namespace overlay::reverb::dsp {

class Convolution {
  public:
    // Setup-time. partitionSize must be a power of two (128/256/512).
    void prepare(int partitionSize) {
        int b = 128;
        while (b * 2 <= partitionSize) b *= 2;
        blockSize_ = b;
        fftSize_ = blockSize_ * 2;
        bins_ = blockSize_ + 1;
        mask_ = blockSize_ - 1;
        fft_.prepare(fftSize_);
#ifdef OVERLAY_HAVE_AVX2
        const bool avx2 = cpuHasAvx2();
        mac_ = avx2 ? &complexMacAvx2 : &complexMacSse2;
        mac2_ = avx2 ? &complexMac2Avx2 : &complexMac2Fallback;
#else
        mac_ = &complexMacSse2;
        mac2_ = &complexMac2Fallback;
#endif
        work_.assign(static_cast<std::size_t>(fftSize_), Complex{});
        for (int ch = 0; ch < 2; ++ch) {
            accRe_[ch].assign(static_cast<std::size_t>(bins_), 0.0f);
            accIm_[ch].assign(static_cast<std::size_t>(bins_), 0.0f);
        }

        for (int ch = 0; ch < 2; ++ch) {
            head_[ch].clear();
            headHistory_[ch].assign(static_cast<std::size_t>(blockSize_), 0.0f);
            prevBlock_[ch].assign(static_cast<std::size_t>(blockSize_), 0.0f);
            curBlock_[ch].assign(static_cast<std::size_t>(blockSize_), 0.0f);
            tailOut_[ch].assign(static_cast<std::size_t>(blockSize_), 0.0f);
            irSpecRe_[ch].clear();
            irSpecIm_[ch].clear();
            windowRe_[ch].clear();
            windowIm_[ch].clear();
        }

        headTaps_ = 0;
        tailPartitions_ = 0;
        ringSize_ = 1;
        hasIr_ = false;
        reset();
    }

    bool hasIr() const noexcept { return hasIr_; }
    int partitionSize() const noexcept { return blockSize_; }

    // Message thread only. frames == 0 clears the IR. normalise scales the IR
    // peak to 1, reverse flips it in time, and leading/trailing silence is
    // trimmed so the reverb starts on the first audible sample.
    void loadIr(const float* left, const float* right, int frames, bool normalise, bool reverse) {
        frames = std::max(0, frames);
        std::vector<float> irL(static_cast<std::size_t>(frames));
        std::vector<float> irR(static_cast<std::size_t>(frames));
        for (int i = 0; i < frames; ++i) {
            irL[static_cast<std::size_t>(i)] = left[i];
            irR[static_cast<std::size_t>(i)] = right != nullptr ? right[i] : left[i];
        }

        if (reverse && frames > 1) {
            std::reverse(irL.begin(), irL.end());
            std::reverse(irR.begin(), irR.end());
        }

        int start = 0;
        while (start < frames && std::abs(irL[static_cast<std::size_t>(start)]) < 1.0e-7f &&
               std::abs(irR[static_cast<std::size_t>(start)]) < 1.0e-7f) {
            ++start;
        }
        int count = frames - start;
        while (count > 0 &&
               std::abs(irL[static_cast<std::size_t>(start + count - 1)]) < 1.0e-7f &&
               std::abs(irR[static_cast<std::size_t>(start + count - 1)]) < 1.0e-7f) {
            --count;
        }

        if (count <= 0) {
            clearIr();
            return;
        }

        if (normalise) {
            float peak = 0.0f;
            for (int i = 0; i < count; ++i) {
                peak = std::max({peak, std::abs(irL[static_cast<std::size_t>(start + i)]),
                                 std::abs(irR[static_cast<std::size_t>(start + i)])});
            }
            if (peak > 0.0f) {
                const float gain = 1.0f / peak;
                for (int i = 0; i < count; ++i) {
                    irL[static_cast<std::size_t>(start + i)] *= gain;
                    irR[static_cast<std::size_t>(start + i)] *= gain;
                }
            }
        }

        headTaps_ = std::min(count, blockSize_);
        for (int ch = 0; ch < 2; ++ch) {
            const std::vector<float>& ir = ch == 0 ? irL : irR;
            head_[ch].assign(static_cast<std::size_t>(headTaps_), 0.0f);
            for (int i = 0; i < headTaps_; ++i) {
                head_[ch][static_cast<std::size_t>(i)] =
                    ir[static_cast<std::size_t>(start + i)];
            }
        }

        const int tailFrames = count - blockSize_;
        tailPartitions_ = tailFrames > 0 ? (tailFrames + blockSize_ - 1) / blockSize_ : 0;
        ringSize_ = std::max(1, tailPartitions_);

        for (int ch = 0; ch < 2; ++ch) {
            const std::vector<float>& ir = ch == 0 ? irL : irR;
            const std::size_t spectrumSize =
                static_cast<std::size_t>(tailPartitions_) * static_cast<std::size_t>(bins_);
            const std::size_t ringSamples =
                static_cast<std::size_t>(ringSize_) * static_cast<std::size_t>(bins_);

            // Struct-of-arrays floats: the audio-thread MAC loop is then a
            // clean, vectorizable real/imaginary product.
            irSpecRe_[ch].assign(spectrumSize, 0.0f);
            irSpecIm_[ch].assign(spectrumSize, 0.0f);
            windowRe_[ch].assign(ringSamples, 0.0f);
            windowIm_[ch].assign(ringSamples, 0.0f);

            for (int t = 0; t < tailPartitions_; ++t) {
                std::fill(work_.begin(), work_.end(), Complex{});
                const int segmentStart = start + blockSize_ + t * blockSize_;
                const int available = std::min(blockSize_, start + count - segmentStart);
                for (int i = 0; i < available; ++i) {
                    work_[static_cast<std::size_t>(i)] =
                        Complex(ir[static_cast<std::size_t>(segmentStart + i)]);
                }
                fft_.forward(work_.data());

                const std::size_t offset =
                    static_cast<std::size_t>(t) * static_cast<std::size_t>(bins_);
                float* destinationRe = &irSpecRe_[ch][offset];
                float* destinationIm = &irSpecIm_[ch][offset];
                for (int bin = 0; bin < bins_; ++bin) {
                    destinationRe[bin] = static_cast<float>(work_[static_cast<std::size_t>(bin)].real());
                    destinationIm[bin] = static_cast<float>(work_[static_cast<std::size_t>(bin)].imag());
                }
            }
        }

        hasIr_ = true;
        reset();
    }

    // Audio thread: clears stream state, keeps the IR.
    void reset() noexcept {
        headPos_ = 0;
        blockPos_ = 0;
        historyWrite_ = 0;
        for (int ch = 0; ch < 2; ++ch) {
            std::fill(headHistory_[ch].begin(), headHistory_[ch].end(), 0.0f);
            std::fill(prevBlock_[ch].begin(), prevBlock_[ch].end(), 0.0f);
            std::fill(curBlock_[ch].begin(), curBlock_[ch].end(), 0.0f);
            std::fill(tailOut_[ch].begin(), tailOut_[ch].end(), 0.0f);
            std::fill(windowRe_[ch].begin(), windowRe_[ch].end(), 0.0f);
            std::fill(windowIm_[ch].begin(), windowIm_[ch].end(), 0.0f);
        }
    }

    // Audio thread: in place stereo convolution. Both pointers must be valid.
    void process(float* left, float* right, int frames) noexcept {
        for (int i = 0; i < frames; ++i) {
            for (int ch = 0; ch < 2; ++ch) {
                float* channel = ch == 0 ? left : right;
                const float x = channel[i];
                headHistory_[ch][static_cast<std::size_t>(headPos_)] = x;

                // Split the ring at headPos_ so both runs are contiguous and
                // the dot product vectorises without per-tap index math.
                const float* head = head_[ch].data();
                const float* history = headHistory_[ch].data();
                float acc = 0.0f;
                int index = headPos_;
                int j = 0;
                for (; j <= headPos_ && j < headTaps_; ++j, --index) {
                    acc += head[j] * history[index];
                }
                index = blockSize_ - 1;
                for (; j < headTaps_; ++j, --index) {
                    acc += head[j] * history[index];
                }

                curBlock_[ch][static_cast<std::size_t>(blockPos_)] = x;
                channel[i] = acc + tailOut_[ch][static_cast<std::size_t>(blockPos_)];
            }

            headPos_ = (headPos_ + 1) & mask_;
            if (++blockPos_ == blockSize_) {
                blockPos_ = 0;
                finishBlock();
            }
        }
    }

  private:
    void clearIr() noexcept {
        headTaps_ = 0;
        tailPartitions_ = 0;
        ringSize_ = 1;
        hasIr_ = false;
        for (int ch = 0; ch < 2; ++ch) {
            head_[ch].clear();
            irSpecRe_[ch].clear();
            irSpecIm_[ch].clear();
            windowRe_[ch].assign(static_cast<std::size_t>(bins_), 0.0f);
            windowIm_[ch].assign(static_cast<std::size_t>(bins_), 0.0f);
        }
        reset();
    }

    void finishBlock() noexcept {
        if (!hasIr_ || tailPartitions_ == 0) {
            for (int ch = 0; ch < 2; ++ch) {
                std::fill(tailOut_[ch].begin(), tailOut_[ch].end(), 0.0f);
                std::copy(curBlock_[ch].begin(), curBlock_[ch].end(), prevBlock_[ch].begin());
            }
            return;
        }

        // Pack L in the real part and R in the imaginary part: one FFT for
        // both channels, then unpack with conjugate symmetry
        //   L = (Z[k] + conj(Z[N-k])) / 2
        //   R = -i (Z[k] - conj(Z[N-k])) / 2
        for (int i = 0; i < blockSize_; ++i) {
            work_[static_cast<std::size_t>(i)] =
                Complex(prevBlock_[0][static_cast<std::size_t>(i)],
                        prevBlock_[1][static_cast<std::size_t>(i)]);
            work_[static_cast<std::size_t>(blockSize_ + i)] =
                Complex(curBlock_[0][static_cast<std::size_t>(i)],
                        curBlock_[1][static_cast<std::size_t>(i)]);
        }
        fft_.forward(work_.data());

        const std::size_t historyOffset =
            static_cast<std::size_t>(historyWrite_) * static_cast<std::size_t>(bins_);
        for (int bin = 0; bin < bins_; ++bin) {
            const Complex zk = work_[static_cast<std::size_t>(bin)];
            const Complex zm = std::conj(
                work_[static_cast<std::size_t>((fftSize_ - bin) % fftSize_)]);
            const Complex l = (zk + zm) * 0.5f;
            const Complex d = (zk - zm) * 0.5f;
            const Complex r(d.imag(), -d.real());

            const std::size_t offset = historyOffset + static_cast<std::size_t>(bin);
            windowRe_[0][offset] = l.real();
            windowIm_[0][offset] = l.imag();
            windowRe_[1][offset] = r.real();
            windowIm_[1][offset] = r.imag();
        }

        for (int ch = 0; ch < 2; ++ch) {
            std::fill(accRe_[ch].begin(), accRe_[ch].end(), 0.0f);
            std::fill(accIm_[ch].begin(), accIm_[ch].end(), 0.0f);
        }

        // Walk the ring backwards without a modulo per partition, both
        // channels in one pass so the CPU has two independent chains.
        int slotIndex = historyWrite_;
        for (int t = 0; t < tailPartitions_; ++t) {
            const std::size_t windowOffset =
                static_cast<std::size_t>(slotIndex) * static_cast<std::size_t>(bins_);
            const std::size_t spectrumOffset =
                static_cast<std::size_t>(t) * static_cast<std::size_t>(bins_);

            mac2_(accRe_[0].data(), accIm_[0].data(), accRe_[1].data(), accIm_[1].data(),
                  &windowRe_[0][windowOffset], &windowIm_[0][windowOffset],
                  &irSpecRe_[0][spectrumOffset], &irSpecIm_[0][spectrumOffset],
                  &windowRe_[1][windowOffset], &windowIm_[1][windowOffset],
                  &irSpecRe_[1][spectrumOffset], &irSpecIm_[1][spectrumOffset], bins_);

            if (--slotIndex < 0) slotIndex = ringSize_ - 1;
        }

        // Pack the two Hermitian product spectra back into one complex
        // spectrum Z = X + iY (upper half from the conjugate symmetry of X, Y)
        // and invert once. Real output is L, imaginary output is R.
        for (int bin = 0; bin < bins_; ++bin) {
            const std::size_t index = static_cast<std::size_t>(bin);
            work_[index] = Complex(accRe_[0][index] - accIm_[1][index],
                                   accIm_[0][index] + accRe_[1][index]);
        }
        for (int bin = 1; bin < blockSize_; ++bin) {
            const std::size_t index = static_cast<std::size_t>(bin);
            work_[static_cast<std::size_t>(fftSize_ - bin)] =
                Complex(accRe_[0][index] + accIm_[1][index],
                        -accIm_[0][index] + accRe_[1][index]);
        }
        fft_.inverse(work_.data());
        for (int i = 0; i < blockSize_; ++i) {
            const Complex value = work_[static_cast<std::size_t>(blockSize_ + i)];
            tailOut_[0][static_cast<std::size_t>(i)] = value.real();
            tailOut_[1][static_cast<std::size_t>(i)] = value.imag();
        }

        historyWrite_ = (historyWrite_ + 1) % ringSize_;
        for (int ch = 0; ch < 2; ++ch) {
            std::copy(curBlock_[ch].begin(), curBlock_[ch].end(), prevBlock_[ch].begin());
        }
    }

    int blockSize_ = 256;
    int fftSize_ = 512;
    int bins_ = 257;
    int mask_ = 255;

    Fft fft_;
    ComplexMacFn mac_ = &complexMacSse2;
    ComplexMac2Fn mac2_ = &complexMac2Fallback;
    std::vector<Complex> work_;

    int headTaps_ = 0;
    int tailPartitions_ = 0;
    int ringSize_ = 1;

    std::vector<float> head_[2];
    std::vector<float> headHistory_[2];
    int headPos_ = 0;

    // Float struct-of-arrays spectra: half the memory traffic of complex
    // doubles and a MAC loop the compiler can vectorise.
    std::vector<float> irSpecRe_[2];
    std::vector<float> irSpecIm_[2];
    std::vector<float> windowRe_[2];
    std::vector<float> windowIm_[2];
    std::vector<float> accRe_[2];
    std::vector<float> accIm_[2];
    int historyWrite_ = 0;

    std::vector<float> prevBlock_[2];
    std::vector<float> curBlock_[2];
    std::vector<float> tailOut_[2];
    int blockPos_ = 0;

    bool hasIr_ = false;
};

} // namespace overlay::reverb::dsp
