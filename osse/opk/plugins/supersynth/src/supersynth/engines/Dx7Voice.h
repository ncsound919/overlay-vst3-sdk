#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

struct Dx7Operator {
    uint8_t egRate[4] {};
    uint8_t egLevel[4] {};
    uint8_t breakPoint = 0;
    uint8_t leftDepth = 0;
    uint8_t rightDepth = 0;
    uint8_t leftCurve = 0;
    uint8_t rightCurve = 0;
    uint8_t rateScale = 0;
    uint8_t detune = 0;
    uint8_t ampModSens = 0;
    uint8_t velSens = 0;
    uint8_t outputLevel = 0;
    uint8_t oscMode = 0;
    uint8_t coarse = 0;
    uint8_t fine = 0;
};

struct Dx7Voice {
    std::array<Dx7Operator, 6> ops {}; // DX7 order as stored
    uint8_t pitchEgRate[4] {};
    uint8_t pitchEgLevel[4] {};
    uint8_t algorithm = 0;
    uint8_t feedback = 0;
    uint8_t oscSync = 0;
    uint8_t lfoSpeed = 0;
    uint8_t lfoDelay = 0;
    uint8_t lfoPmDepth = 0;
    uint8_t lfoAmDepth = 0;
    uint8_t lfoSync = 0;
    uint8_t lfoWaveform = 0;
    uint8_t pitchModSens = 0;
    uint8_t transpose = 0;
    std::string name;

    static bool parse128(const uint8_t* data, Dx7Voice& out) {
        // Yamaha DX7 VCED/VMEM 128-byte packed voice layout (common ROM form).
        // Operator order in data is OP6..OP1. The algorithm table (Dx7Algo.h)
        // and the panel both number operators OP1..OP6, so reverse on load:
        // parsing straight into ops[0..5] made every algorithm route its
        // carriers and modulators backwards.
        const uint8_t* p = data;
        for (int i = 0; i < 6; ++i) {
            auto& op = out.ops[(size_t)(5 - i)];
            for (int j = 0; j < 4; ++j) op.egRate[j] = *p++ & 0x7F;
            for (int j = 0; j < 4; ++j) op.egLevel[j] = *p++ & 0x7F;
            op.breakPoint = *p++ & 0x7F;
            op.leftDepth = *p++ & 0x7F;
            op.rightDepth = *p++ & 0x7F;
            uint8_t lr = *p++;
            op.leftCurve = lr & 0x03;
            op.rightCurve = (lr >> 2) & 0x03;
            uint8_t rsDet = *p++;
            op.rateScale = rsDet & 0x07;
            op.detune = (rsDet >> 3) & 0x0F;
            uint8_t amsVel = *p++;
            op.ampModSens = amsVel & 0x03;
            op.velSens = (amsVel >> 2) & 0x07;
            op.outputLevel = *p++ & 0x7F;
            uint8_t mode = *p++;
            op.oscMode = mode & 0x01;
            op.coarse = (mode >> 1) & 0x1F;
            op.fine = *p++ & 0x7F;
        }
        for (int j = 0; j < 4; ++j) out.pitchEgRate[j] = *p++ & 0x7F;
        for (int j = 0; j < 4; ++j) out.pitchEgLevel[j] = *p++ & 0x7F;
        out.algorithm = (*p++ & 0x1F);
        uint8_t fbSync = *p++;
        out.feedback = fbSync & 0x07;
        out.oscSync = (fbSync >> 3) & 0x01;
        out.lfoSpeed = *p++ & 0x7F;
        out.lfoDelay = *p++ & 0x7F;
        out.lfoPmDepth = *p++ & 0x7F;
        out.lfoAmDepth = *p++ & 0x7F;
        uint8_t lfo = *p++;
        out.lfoSync = lfo & 0x01;
        out.lfoWaveform = (lfo >> 1) & 0x07;
        out.pitchModSens = (lfo >> 4) & 0x07;
        out.transpose = *p++ & 0x7F;
        out.name.clear();
        for (int i = 0; i < 10; ++i) {
            char c = (char)(data[118 + i] & 0x7F);
            if (c >= 32 && c < 127) out.name.push_back(c);
        }
        while (!out.name.empty() && out.name.back() == ' ') out.name.pop_back();
        return true;
    }

    static std::vector<Dx7Voice> parseBank(const uint8_t* data, size_t bytes) {
        std::vector<Dx7Voice> out;
        for (size_t i = 0; i + 128 <= bytes; i += 128) {
            Dx7Voice v;
            if (parse128(data + i, v)) out.push_back(std::move(v));
        }
        return out;
    }
};
