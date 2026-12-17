// Scale.h - scale membership, snapping and diatonic stepping on MIDI note numbers.
#pragma once
#include <cmath>
#include <cstdint>

namespace pitcho {

enum class ScaleType { Chromatic, Major, NaturalMinor, HarmonicMinor, Dorian, Phrygian, Lydian,
                       Mixolydian, MajorPentatonic, MinorPentatonic, Blues };

class Scale {
public:
    Scale() { set(0, ScaleType::Major); }

    void set(int rootPitchClass, ScaleType type)
    {
        root_ = ((rootPitchClass % 12) + 12) % 12; type_ = type; mask_ = 0;
        const int* iv = intervals(type);
        for (int i = 0; iv[i] >= 0; ++i) mask_ |= 1u << ((root_ + iv[i]) % 12);
    }
    int root() const { return root_; }
    ScaleType type() const { return type_; }

    bool contains(int note) const { return (mask_ >> (((note % 12) + 12) % 12)) & 1u; }

    // Nearest in-scale note to a (fractional) MIDI pitch; ties go down.
    int snap(float m) const
    {
        const int lo0 = (int) std::floor(m);
        int lo = lo0, hi = lo0 + 1;
        for (int i = 0; i < 12 && !contains(lo); ++i) --lo;
        for (int i = 0; i < 12 && !contains(hi); ++i) ++hi;
        if (m == (float) lo0 && contains(lo0)) return lo0;
        return (m - (float) lo) <= ((float) hi - m) ? lo : hi;
    }

    // Move `degrees` scale steps from the in-scale note nearest to `note` (negative = down).
    int step(int note, int degrees) const
    {
        int n = snap((float) note);
        const int dir = degrees < 0 ? -1 : 1;
        for (int left = degrees < 0 ? -degrees : degrees; left > 0;) { n += dir; if (contains(n)) --left; }
        return n;
    }

private:
    static const int* intervals(ScaleType t)
    {
        static const int chrom[] = { 0,1,2,3,4,5,6,7,8,9,10,11,-1 };
        static const int maj[]   = { 0,2,4,5,7,9,11,-1 };
        static const int min[]   = { 0,2,3,5,7,8,10,-1 };
        static const int hmin[]  = { 0,2,3,5,7,8,11,-1 };
        static const int dor[]   = { 0,2,3,5,7,9,10,-1 };
        static const int phr[]   = { 0,1,3,5,7,8,10,-1 };
        static const int lyd[]   = { 0,2,4,6,7,9,11,-1 };
        static const int mix[]   = { 0,2,4,5,7,9,10,-1 };
        static const int mpen[]  = { 0,2,4,7,9,-1 };
        static const int npen[]  = { 0,3,5,7,10,-1 };
        static const int blues[] = { 0,3,5,6,7,10,-1 };
        switch (t) {
            case ScaleType::Chromatic: return chrom;   case ScaleType::Major: return maj;
            case ScaleType::NaturalMinor: return min;  case ScaleType::HarmonicMinor: return hmin;
            case ScaleType::Dorian: return dor;        case ScaleType::Phrygian: return phr;
            case ScaleType::Lydian: return lyd;        case ScaleType::Mixolydian: return mix;
            case ScaleType::MajorPentatonic: return mpen; case ScaleType::MinorPentatonic: return npen;
            case ScaleType::Blues: return blues;
        }
        return maj;
    }
    int root_ = 0; ScaleType type_ = ScaleType::Major; std::uint32_t mask_ = 0;
};

} // namespace pitcho
