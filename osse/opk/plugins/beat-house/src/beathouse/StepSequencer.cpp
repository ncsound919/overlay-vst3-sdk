#include "StepSequencer.h"

#include "Pads.h"

#include <algorithm>

namespace beathouse
{

void StepSequencer::addHit (const Hit& hit)
{
    // Steps may span several bars: the session player and DrumScheduler both
    // address a `bars`-long loop, so only negative positions are invalid.
    if (hit.padIndex < 0 || hit.step < 0)
        return;
    grid_.push_back (hit);
    std::sort (grid_.begin(), grid_.end(),
               [] (const Hit& a, const Hit& b) { return a.step < b.step; });
}

void StepSequencer::clearStep (int step)
{
    grid_.erase (std::remove_if (grid_.begin(), grid_.end(),
                                 [step] (const Hit& h) { return h.step == step; }),
                 grid_.end());
}

bool StepSequencer::isEmpty() const noexcept
{
    return grid_.empty();
}

std::vector<StepSequencer::MidiNote> StepSequencer::toMidiNotes() const
{
    std::vector<MidiNote> notes;
    notes.reserve (grid_.size());

    for (const Hit& hit : grid_)
    {
        MidiNote note;
        note.step = hit.step;
        note.velocity = hit.velocity;
        note.stepLength = 1;
        notes.push_back (note);
    }
    return notes;
}

void StepSequencer::addGhostHit (const GhostHit& ghost)
{
    if (ghost.padIndex < 0 || ghost.step < 0)
        return;
    ghostLayer_.push_back (ghost);
    std::sort (ghostLayer_.begin(), ghostLayer_.end(),
               [] (const GhostHit& a, const GhostHit& b) { return a.step < b.step; });
}

void StepSequencer::clearGhostStep (int step)
{
    ghostLayer_.erase (std::remove_if (ghostLayer_.begin(), ghostLayer_.end(),
                                       [step] (const GhostHit& g) { return g.step == step; }),
                       ghostLayer_.end());
}

bool StepSequencer::isStepGhost (int step) const noexcept
{
    return std::any_of (ghostLayer_.begin(), ghostLayer_.end(),
                        [step] (const GhostHit& g) { return g.step == step; });
}

void StepSequencer::setDownbeat (int step)
{
    if (step < 0 || step >= kStepsPerBar)
        return;
    if (std::find (downbeats_.begin(), downbeats_.end(), step) == downbeats_.end())
    {
        downbeats_.push_back (step);
        std::sort (downbeats_.begin(), downbeats_.end());
    }
}

void StepSequencer::clearDownbeat (int step)
{
    downbeats_.erase (std::remove (downbeats_.begin(), downbeats_.end(), step), downbeats_.end());
}

int StepSequencer::snapToDownbeat (int step) const noexcept
{
    if (downbeats_.empty())
        return step;
    const auto it = std::lower_bound (downbeats_.begin(), downbeats_.end(), step);
    return it != downbeats_.end() ? *it : downbeats_.front();
}

} // namespace beathouse
