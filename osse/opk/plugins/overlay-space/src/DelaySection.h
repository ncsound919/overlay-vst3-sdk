#pragma once

// Delay half of Overlay Space. Same isolation strategy as ReverbSection: the
// Overlay Delay plugin lives in its own translation unit with its own copy of
// the generated parameter header.

#include <memory>
#include <string>
#include <string_view>

#include <opk/plugin.h>

namespace opk::space {

class DelaySection {
  public:
    DelaySection();
    ~DelaySection();

    DelaySection(const DelaySection&) = delete;
    DelaySection& operator=(const DelaySection&) = delete;

    void prepare(double sampleRate, int maxBlockSize);
    void reset();

    void setParamValue(ParamIndex index, float plainValue) noexcept;
    float paramValue(ParamIndex index) const noexcept;
    ParamIndex paramIndex(std::string_view id) const noexcept;

    void process(const ProcessContext& context, float* left, float* right,
                 int frames) noexcept;

    int latencySamples() const noexcept;
    float meterValue(std::string_view id) const noexcept;

    void saveState(StateWriter& writer) const;
    bool loadState(StateReader& reader);

    std::string uiStateJson();
    std::string uiAction(std::string_view actionId, std::string_view payload);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace opk::space
