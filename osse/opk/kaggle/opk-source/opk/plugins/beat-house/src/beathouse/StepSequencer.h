#pragma once

#include "Hit.h"

#include <cstdint>
#include <vector>

namespace beathouse
{

/** Step sequencer for drums - 16th-note grid plus a drum piano roll mode.

    The grid is kStepsPerBar 16th-note steps per bar; hits may be placed on
    any non-negative step. A `bars`-long loop (session player, scheduler)
    simply addresses steps beyond the first bar. Drum piano roll mode
    converts the grid into MIDI notes (one per hit) so hits can be dragged,
    retriggered and extended like any piano-roll clip.
*/
class StepSequencer final
{
public:
    static constexpr int kStepsPerBar = 16; // 16th notes per bar

    void addHit (const Hit& hit);
    void clearStep (int step);
    bool isEmpty() const noexcept;

    const std::vector<Hit>& hits() const noexcept { return grid_; }

    /** Drum piano roll: grid -> MIDI notes (step + stepLength + velocity). */
    struct MidiNote
    {
        int step = 0;
        int stepLength = 1;  // retrigger length in steps (piano roll mode)
        int velocity = 100;
    };

    std::vector<MidiNote> toMidiNotes() const;

    /** Ghost-note layer (FL ghost-note editing + drum ghost strokes). */
    struct GhostHit
    {
        int padIndex = -1;
        int step = 0;
        int velocity = 40;     // typically lower than main hits
        double strength = 0.5; // ghost stroke strength 0..1
    };

    void addGhostHit (const GhostHit& ghost);
    void clearGhostStep (int step);
    bool isStepGhost (int step) const noexcept;
    const std::vector<GhostHit>& ghostHits() const noexcept { return ghostLayer_; }

    /** Downbeat markers (grid editing, snap). Steps are 0-based grid positions. */
    void setDownbeat (int step);
    void clearDownbeat (int step);
    const std::vector<int>& downbeats() const noexcept { return downbeats_; }
    /** Nearest downbeat at-or-after step; falls back to the first downbeat. */
    int snapToDownbeat (int step) const noexcept;

private:
    std::vector<Hit> grid_;
    std::vector<GhostHit> ghostLayer_;
    std::vector<int> downbeats_;
};

} // namespace beathouse
