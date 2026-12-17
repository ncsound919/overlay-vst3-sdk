#include "smokin/midi/midi.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <tuple>

namespace smokin::midi {
namespace {

void putU16(std::vector<std::uint8_t> &out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>(value & 0xFFU));
}

void putU32(std::vector<std::uint8_t> &out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>((value >> 24U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((value >> 16U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>(value & 0xFFU));
}

void putVarLen(std::vector<std::uint8_t> &out, std::uint32_t value) {
    std::uint8_t buffer[5]{};
    int count = 0;
    buffer[count++] = static_cast<std::uint8_t>(value & 0x7FU);
    while ((value >>= 7U) != 0U) {
        buffer[count++] = static_cast<std::uint8_t>((value & 0x7FU) | 0x80U);
    }
    while (count > 0) {
        out.push_back(buffer[--count]);
    }
}

void putChunk(std::vector<std::uint8_t> &out, const char *id, const std::vector<std::uint8_t> &body) {
    out.insert(out.end(), id, id + 4);
    putU32(out, static_cast<std::uint32_t>(body.size()));
    out.insert(out.end(), body.begin(), body.end());
}

void putTrackName(std::vector<std::uint8_t> &track, const std::string &name) {
    putVarLen(track, 0);
    track.push_back(0xFF);
    track.push_back(0x03);
    putVarLen(track, static_cast<std::uint32_t>(name.size()));
    track.insert(track.end(), name.begin(), name.end());
}

struct TimedEvent {
    std::uint32_t tick = 0;
    int order = 0; // note-offs (0) sort before note-ons (1) at the same tick
    std::vector<std::uint8_t> bytes;
};

auto toTick(double beats, int ppq) -> std::uint32_t {
    const auto ticks = std::llround(beats * static_cast<double>(ppq));
    return ticks < 0 ? 0U : static_cast<std::uint32_t>(ticks);
}

} // namespace

auto Song::toSmf() const -> std::vector<std::uint8_t> {
    std::vector<std::uint8_t> out;
    out.reserve(1024);

    std::vector<std::uint8_t> header;
    putU16(header, 1);                                       // format 1
    putU16(header, static_cast<std::uint32_t>(tracks.size() + 1)); // tempo track + tracks
    putU16(header, static_cast<std::uint32_t>(ppq));
    putChunk(out, "MThd", header);

    // Tempo / meta track.
    std::vector<std::uint8_t> tempo;
    putTrackName(tempo, "Overlay Melody");
    putVarLen(tempo, 0);
    const auto micros = static_cast<std::uint32_t>(std::llround(60'000'000.0 / std::max(bpm, 1)));
    tempo.push_back(0xFF);
    tempo.push_back(0x51);
    tempo.push_back(0x03);
    tempo.push_back(static_cast<std::uint8_t>((micros >> 16U) & 0xFFU));
    tempo.push_back(static_cast<std::uint8_t>((micros >> 8U) & 0xFFU));
    tempo.push_back(static_cast<std::uint8_t>(micros & 0xFFU));
    putVarLen(tempo, 0);
    tempo.push_back(0xFF);
    tempo.push_back(0x58);
    tempo.push_back(0x04);
    tempo.push_back(0x04); // 4/4
    tempo.push_back(0x02); // denominator = 2^2
    tempo.push_back(0x18); // 24 clocks per metronome click
    tempo.push_back(0x08); // 8 32nds per quarter
    putVarLen(tempo, 0);
    tempo.push_back(0xFF);
    tempo.push_back(0x2F);
    tempo.push_back(0x00);
    putChunk(out, "MTrk", tempo);

    for (const auto &track : tracks) {
        std::vector<TimedEvent> events;
        events.reserve(track.notes.size() * 2);
        for (const auto &note : track.notes) {
            const auto channel = static_cast<std::uint8_t>(std::clamp(note.channel, 1, 16) - 1);
            const auto pitch = static_cast<std::uint8_t>(std::clamp(note.pitch, 0, 127));
            const auto velocity = static_cast<std::uint8_t>(std::clamp(note.velocity, 1, 127));

            TimedEvent on;
            on.tick = toTick(note.startBeats, ppq);
            on.order = 1;
            on.bytes = {static_cast<std::uint8_t>(0x90U | channel), pitch, velocity};
            events.push_back(std::move(on));

            TimedEvent off;
            off.tick = toTick(note.startBeats + std::max(note.lengthBeats, 1e-3), ppq);
            off.order = 0;
            off.bytes = {static_cast<std::uint8_t>(0x80U | channel), pitch, 0x40};
            events.push_back(std::move(off));
        }

        std::sort(events.begin(), events.end(), [](const TimedEvent &a, const TimedEvent &b) {
            return std::tie(a.tick, a.order) < std::tie(b.tick, b.order);
        });

        std::vector<std::uint8_t> body;
        putTrackName(body, track.name);
        std::uint32_t lastTick = 0;
        for (const auto &event : events) {
            putVarLen(body, event.tick - lastTick);
            body.insert(body.end(), event.bytes.begin(), event.bytes.end());
            lastTick = event.tick;
        }
        putVarLen(body, 0);
        body.push_back(0xFF);
        body.push_back(0x2F);
        body.push_back(0x00);
        putChunk(out, "MTrk", body);
    }

    return out;
}

bool Song::writeSmf(const std::filesystem::path &path) const {
    const auto bytes = toSmf();
    std::ofstream file(path, std::ios::binary);
    if (!file) {
        return false;
    }
    file.write(reinterpret_cast<const char *>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(file);
}

} // namespace smokin::midi
