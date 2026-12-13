#include "DrumClip.h"

namespace beathouse
{

void DrumClip::setBars (int bars)
{
    bars_ = bars > 0 ? bars : 1;
}

void DrumClip::setLoop (bool loop) noexcept
{
    loop_ = loop;
}

void DrumClip::setAutoScale (bool autoScale) noexcept
{
    autoScale_ = autoScale;
}

int DrumClip::slotInGrid (int step) const noexcept
{
    const int length = durationInSteps();
    if (length <= 0) return 0;
    int slot = step % length;
    return slot < 0 ? slot + length : slot;
}

std::vector<DrumClip::MidiNote> DrumClip::toMidiMessages (int barsPlayed) const
{
    std::vector<MidiNote> notes;
    if (barsPlayed <= 0) barsPlayed = 1;
    const int totalSteps = barsPlayed * StepSequencer::kStepsPerBar;
    const int gridLength = durationInSteps();
    if (gridLength <= 0) return notes;

    for (const Hit& hit : grid_.hits())
    {
        // Looping clips replay the grid on the played bars; one-shots export as-is.
        const int step = loop_ ? hit.step % gridLength : hit.step;
        if (step >= 0 && step < totalSteps)
        {
            MidiNote note;
            note.step = step;
            note.stepLength = 1;
            note.velocity = hit.velocity;
            notes.push_back (note);
        }
    }
    return notes;
}

} // namespace beathouse
