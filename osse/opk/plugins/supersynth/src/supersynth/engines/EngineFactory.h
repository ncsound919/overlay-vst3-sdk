#pragma once
// Combinator layer engine factory: the eight native engines a layer can host.
// Mirrors the original EngineFactory.cpp, resolving ROM content through the
// shared RomPaths search order.

#include <memory>

#include "../Engine.h"
#include "../Keymap.h"
#include "../RomPaths.h"
#include "Dx7.h"
#include "Dwgs.h"
#include "Linn.h"
#include "PcmEngines.h"

namespace ss {

inline File findKeymapFor(const File& rom, const String& fallbackRel) {
    const File sibling = rom.getSiblingFile("keymap.json");
    if (sibling.existsAsFile()) return sibling;
    return RomPaths::findFile(fallbackRel);
}

inline std::unique_ptr<Engine> createCombinatorEngine(int nativeIndex) {
    switch (nativeIndex) {
        case 0: {
            auto eng = std::make_unique<LinnRomEngine>();
            File dir = RomPaths::findDir("extracted/Linn 9000  roms 1");
            if (!dir.isDirectory()) dir = RomPaths::findDir("roms/linn9000");
            if (dir.isDirectory()) eng->loadFromDirectory(dir);
            return eng;
        }
        case 1: {
            auto eng = std::make_unique<TritonPcmEngine>();
            File f = RomPaths::findFile("build/previews/exbpcm01_deinterleaved.bin");
            if (!f.existsAsFile()) f = RomPaths::findFile("exbpcm01chip_interleaved.bin");
            if (f.existsAsFile()) {
                const bool deinterleave = f.getFileName().containsIgnoreCase("interleaved") &&
                                          !f.getFileName().containsIgnoreCase("deinterleaved");
                if (eng->loadRaw16(f, deinterleave))
                    eng->loadKeymap(findKeymapFor(f, "build/slices/exbpcm01_fixed/keymap.json"));
            }
            return eng;
        }
        case 2: {
            auto eng = std::make_unique<Dx7Engine>();
            const File f = RomPaths::findFile("extracted/DX7_Voice_Rom2/DX7_Voice_Rom2.BIN");
            if (f.existsAsFile()) eng->loadBank(f);
            return eng;
        }
        case 3: {
            auto eng = std::make_unique<M1PcmEngine>();
            const File f = RomPaths::findFile("build/previews/korg_m1_pcm.bin");
            if (f.existsAsFile()) {
                eng->loadRaw16(f);
                eng->loadKeymap(RomPaths::findFile("build/previews/korg_m1_keymap.json"));
            }
            return eng;
        }
        case 4: {
            auto eng = std::make_unique<ProteusPcmEngine>();
            const File f = RomPaths::findFile("build/previews/proteus_protologic.bin");
            if (f.existsAsFile()) {
                eng->loadRaw16(f);
                eng->loadKeymap(RomPaths::findFile("build/previews/proteus_protologic_keymap.json"));
            }
            return eng;
        }
        case 5: {
            auto eng = std::make_unique<KurzweilPcmEngine>();
            const File f = RomPaths::findFile("50GX");
            if (f.existsAsFile()) {
                eng->loadRaw8(f);
                eng->loadKeymap(RomPaths::findFile("build/previews/kurzweil_50gx_keymap.json"));
            }
            return eng;
        }
        case 6: {
            auto eng = std::make_unique<Jd990PcmEngine>();
            const File f = RomPaths::findFile("build/previews/roland_jd800.bin");
            if (f.existsAsFile()) {
                eng->loadRaw16(f);
                eng->loadKeymap(RomPaths::findFile("build/previews/roland_jd800_keymap.json"));
            }
            return eng;
        }
        case 7: {
            auto eng = std::make_unique<DwgsEngine>();
            File f = RomPaths::findFile("build/previews/dw8000_waves.bin");
            if (!f.existsAsFile()) f = RomPaths::findFile("dw8000_waves.bin");
            if (f.existsAsFile()) eng->loadRom(f);
            return eng;
        }
        default: return nullptr;
    }
}

} // namespace ss
