#pragma once

// Reverb half of Overlay Space. Hosts the Overlay Reverb plugin in its own
// translation unit so the two engines never share a generated-parameter
// namespace (each section has its own opk_params.generated.h copy).

#include <memory>
#include <string>
#include <string_view>

#include <opk/plugin.h>

namespace opk::space {

class ReverbSection {
  public:
    ReverbSection();
    ~ReverbSection();

    ReverbSection(const ReverbSection&) = delete;
    ReverbSection& operator=(const ReverbSection&) = delete;

    void prepare(double sampleRate, int maxBlockSize);
    void reset();

    void setParamValue(ParamIndex index, float plainValue) noexcept;
    float paramValue(ParamIndex index) const noexcept;
    ParamIndex paramIndex(std::string_view id) const noexcept;

    void process(const ProcessContext& context, float* left, float* right,
                 int frames) noexcept;

    int latencySamples() const noexcept;
    float meterValue(std::string_view id) const noexcept;
    ResponseCurve* response() noexcept;

    void saveState(StateWriter& writer) const;
    bool loadState(StateReader& reader);

    std::string uiStateJson();
    std::string uiAction(std::string_view actionId, std::string_view payload);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace opk::space
