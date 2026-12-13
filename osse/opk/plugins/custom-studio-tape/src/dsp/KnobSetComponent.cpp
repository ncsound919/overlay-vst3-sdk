#include "Components.h"

namespace tape
{
namespace
{
    /* Cosmetic slot: knobs are drawn by the UI. The DSP node must exist so the
       chain has one entry per slot, and it must never touch a sample. */
    class KnobSetComponent final : public TapeComponent
    {
    public:
        KnobSetComponent (const ComponentSpec& spec, const nlohmann::json& globals)
        {
            juce::ignoreUnused (spec, globals);
        }

        void prepare (double, int, int) override {}
        void reset() override {}

        void process (juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
    };
} // namespace

std::unique_ptr<TapeComponent> makeKnobSet (const ComponentSpec& spec, const nlohmann::json& globals)
{
    return std::make_unique<KnobSetComponent> (spec, globals);
}
} // namespace tape
