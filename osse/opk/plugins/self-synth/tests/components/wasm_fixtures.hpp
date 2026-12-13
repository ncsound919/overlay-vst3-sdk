#pragma once

// WebAssembly fixtures for the sandbox tests, as hex strings decoded by the
// hex_decode() helper in components_test.cpp. The .wat sources of truth live
// in tests/components/fixtures/ (regenerate with: python -m pip install wabt).

#include <string_view>

namespace selfsynth::components::test {

// Halving-gain component: memory "memory" + process(left, right, frames).
inline constexpr std::string_view wasm_gain_hex =
    "0061736d0100000001070160037f7f7f00030201000503010001"
    "071402066d656d6f727902000770726f6365737300000a580156"
    "01017f4100210302400340200320024f0d012000200341046c6a"
    "2000200341046c6a2a0200430000003f94380200200120034104"
    "6c6a2001200341046c6a2a0200430000003f9438020020034101"
    "6a21030c000b0b0b";

// Declares a host import: the sandbox gate must reject it.
inline constexpr std::string_view wasm_imports_hex =
    "0061736d01000000010a0260000060037f7f7f00020d0103656e76"
    "0561626f72740000030201010503010001071402066d656d6f72"
    "7902000770726f6365737300010a040102000b";

// Self-contained but exports no "process" function.
inline constexpr std::string_view wasm_no_process_hex =
    "0061736d0100000001070160037f7f7f00030201000503010001"
    "071202066d656d6f72790200056f7468657200000a040102000b";

// Stores out of bounds on every call: each process() traps.
inline constexpr std::string_view wasm_trap_hex =
    "0061736d0100000001070160037f7f7f00030201000503010001"
    "071402066d656d6f727902000770726f6365737300000a120110"
    "0041fcffffff07430000803f3802000b";

} // namespace selfsynth::components::test
