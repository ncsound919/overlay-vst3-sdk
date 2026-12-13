#pragma once
// Minimal stub to satisfy Percussion VST build when the real vst-unified lib
// is not present in this workspace. Methods are intentionally no-op / passthrough.
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace vstunified {

struct FxNode {
    std::string name;
    bool enabled = true;
    const char* id() const { return name.c_str(); }
    virtual ~FxNode() = default;
    virtual void prepare(double /*sr*/) {}
    virtual void process(float* /*data*/, size_t /*n*/, double /*sr*/) {}
};

// Registry items are owning node handles with metadata, matching caller usage
// (n->id(), n->enabled, chain.add(std::move(n))).
struct FxRegistryItem : std::unique_ptr<FxNode> {
    using std::unique_ptr<FxNode>::unique_ptr;
};

inline std::vector<FxRegistryItem> stockFxRegistry() { return {}; }

class FxChain {
public:
    void clear() { nodes_.clear(); }
    void add(std::unique_ptr<FxNode> n) { if (n) nodes_.push_back(std::move(n)); }
    void process(float* data, size_t n, double sr) {
        for (auto& node : nodes_) node->process(data, n, sr);
    }
private:
    std::vector<std::unique_ptr<FxNode>> nodes_;
};

class AutoGain {
public:
    bool enabled = true;
    void prepare(double /*sr*/) {}
    void reset() {}
    void processBlock(float* /*data*/, size_t /*n*/, float /*refRms*/) {}
};

class Oversampler {
public:
    void setFactor(int f) { factor_ = (f > 1 ? f : 1); }
    void reset() { buf_.clear(); }
    size_t upsample(const float* in, size_t n, float* out) {
        if (factor_ <= 1) { for (size_t i=0;i<n;++i) out[i]=in[i]; return n; }
        // simple zero-stuff hold (stub)
        size_t outN = n * (size_t)factor_;
        buf_.assign(outN, 0.0f);
        for (size_t i=0;i<n;++i) buf_[i*(size_t)factor_] = in[i];
        for (size_t i=0;i<outN;++i) out[i]=buf_[i];
        return outN;
    }
    void downsample(const float* in, size_t /*inN*/, float* out, size_t n) {
        if (factor_ <= 1) { for (size_t i=0;i<n;++i) out[i]=in[i]; return; }
        for (size_t i=0;i<n;++i) out[i]=in[i*(size_t)factor_];
    }
private:
    int factor_ = 1;
    std::vector<float> buf_;
};

class DcBlocker {
public:
    void prepare(double sr) {
        coeff_ = (float) std::exp(-2.0 * 3.14159265358979323846 * 5.0 / (sr > 0.0 ? sr : 48000.0));
        x1_ = 0; y1_ = 0;
    }
    float processSample(float x) {
        const float y = x - x1_ + coeff_ * y1_;
        x1_ = x; y1_ = y; return y;
    }
    float process(float x) { return processSample(x); }
private:
    float coeff_ = 0.9993f;
    float x1_ = 0.0f, y1_ = 0.0f;
};

class MasterVisualizer {
public:
    void feed(const std::string& /*id*/, const float* /*data*/, size_t /*n*/, double /*sr*/, double /*rms*/, double /*peak*/) {}
    void feed(const std::string& /*id*/, const float* /*data*/, size_t /*n*/, double /*sr*/, const char* /*label*/) {}
};

class MixologyBus {
public:
    void registerInstance(const std::string& /*id*/) {}
    void post(const std::string& /*id*/, float /*rms*/, float /*peak*/) {}
};

} // namespace vstunified
