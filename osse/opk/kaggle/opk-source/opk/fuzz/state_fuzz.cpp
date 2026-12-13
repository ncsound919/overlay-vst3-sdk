// libFuzzer entry point for the two parsers that consume untrusted bytes:
// opk::StateReader (host state chunks) and Plugin::loadState (a plugin's
// interpretation of that chunk).

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "HelloAnalog.h"
#include "opk/state.h"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const auto bytes = std::span<const std::byte>(reinterpret_cast<const std::byte*>(data), size);

    // Raw parser: every read must stay in bounds and never crash.
    opk::StateReader reader(bytes);
    if (reader.ok()) {
        std::uint32_t count = 0;
        reader.readU32(count);
        const std::uint32_t bounded = count > 64 ? 64 : count;
        for (std::uint32_t i = 0; i < bounded; ++i) {
            std::uint64_t id = 0;
            float value = 0.0f;
            std::string_view text;
            reader.readU64(id);
            reader.readF32(value);
            reader.readString(text);
        }
        std::uint8_t tail = 0;
        while (reader.readU8(tail)) {
        }
    }

    // Plugin-level: a valid chunk feeds the example's loadState, which must
    // reject bad counts/ids without over-reading.
    opk::examples::HelloAnalog plugin;
    opk::StateReader pluginReader(bytes);
    plugin.loadState(pluginReader);

    return 0;
}
