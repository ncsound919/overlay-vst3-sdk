#pragma once

#include "StepSequencer.h"

#include <string>
#include <vector>

namespace beathouse
{

/** Drum clip - MPC/FL style container over a StepSequencer loop.

    MPC tier: loop, auto-scale, play modes.
    FL tier: clip editing, MIDI export, loop position.
*/
class DrumClip final
{
public:
    enum class PlayMode { Once, Loop, WhilePressed };

    void setBars (int bars);
    void setLoop (bool loop) noexcept;
    void setAutoScale (bool autoScale) noexcept;

    int bars() const noexcept { return bars_; }
    bool loops() const noexcept { return loop_; }
    bool autoScales() const noexcept { return autoScale_; }

    StepSequencer& grid() noexcept { return grid_; }
    const StepSequencer& grid() const noexcept { return grid_; }

    /** Duration in 16th-note steps (loop length). */
    int durationInSteps() const noexcept { return bars_ * StepSequencer::kStepsPerBar; }

    /** Grid position of a step within the (looping) clip. */
    int slotInGrid (int step) const noexcept;

    /** FL-style export: repeat the grid over the given bar count as MIDI notes. */
    struct MidiNote { int step; int stepLength; int velocity; };
    std::vector<MidiNote> toMidiMessages (int barsPlayed) const;

private:
    StepSequencer grid_;
    int bars_ = 4;
    bool loop_ = true;
    bool autoScale_ = true;
};

} // namespace beathouse
