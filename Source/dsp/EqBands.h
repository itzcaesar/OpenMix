#pragma once

// Layout and parameter definitions of the Pro-Q 4 parametric EQ on strips and buses
// (plain C++, shared by the DSP, engine parameters, presets, session XML, and UI).

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <sstream>
#include <string>

namespace omx
{
    constexpr int kEqBands = 16;
    constexpr int kEqLegacyBands = 8;

    enum class EqBandType { lowShelf, bell, highShelf };

    constexpr EqBandType eqBandType (int band) noexcept
    {
        return band == 0 ? EqBandType::lowShelf
             : band == kEqBands - 1 ? EqBandType::highShelf
             : EqBandType::bell;
    }

    enum class EqShape : int
    {
        Bell = 0,
        LowShelf = 1,
        LowCut = 2,
        HighShelf = 3,
        HighCut = 4,
        Notch = 5,
        BandPass = 6,
        TiltShelf = 7,
        FlatTilt = 8
    };

    enum class EqSlope : int
    {
        dB6 = 0,
        dB12 = 1,
        dB18 = 2,
        dB24 = 3,
        dB36 = 4,
        dB48 = 5,
        dB72 = 6,
        dB96 = 7
    };

    enum class EqPlacement : int
    {
        Stereo = 0,
        Left = 1,
        Right = 2,
        Mid = 3,
        Side = 4
    };

    enum class EqCharacter : int
    {
        Clean = 0,
        Subtle = 1,
        Warm = 2
    };

    constexpr std::array<float, kEqBands> kEqDefaultHz {
        120.0f, 200.0f, 400.0f, 1000.0f, 2000.0f, 3500.0f, 6000.0f, 8000.0f,
        60.0f,  150.0f, 300.0f, 700.0f,  1500.0f, 4800.0f, 11000.0f, 10000.0f
    };

    constexpr float kEqDefaultQ = 1.0f;
    constexpr int kEqLegacyLow = 0, kEqLegacyMid = 3, kEqLegacyHigh = 7;

    constexpr float kEqMaxDb = 30.0f;                 // +/-30 dB full Pro-Q gain range
    constexpr float kEqDynMaxDb = 24.0f;              // +/-24 dB dynamic EQ range
    constexpr float kEqOutMaxDb = 18.0f;              // +/-18 dB output trim range
    constexpr float kEqMinQ = 0.025f, kEqMaxQ = 40.0f;

    constexpr EqShape eqDefaultShape (int band) noexcept
    {
        if (band == 0) return EqShape::LowShelf;
        if (band == kEqBands - 1) return EqShape::HighShelf;
        return EqShape::Bell;
    }

    // Legacy 8-band XML files (before eq<n>Shape existed) treated slot 7 as High Shelf.
    constexpr EqShape eqLegacyShape (int band) noexcept
    {
        if (band == 0) return EqShape::LowShelf;
        if (band == kEqLegacyHigh || band == kEqBands - 1) return EqShape::HighShelf;
        return EqShape::Bell;
    }

    constexpr bool eqShapeUsesGain (EqShape shape) noexcept
    {
        return shape != EqShape::LowCut
            && shape != EqShape::HighCut
            && shape != EqShape::Notch
            && shape != EqShape::BandPass;
    }

    constexpr bool eqShapeUsesSlope (EqShape shape) noexcept
    {
        return shape == EqShape::LowCut
            || shape == EqShape::HighCut
            || shape == EqShape::LowShelf
            || shape == EqShape::HighShelf
            || shape == EqShape::Bell;
    }

    constexpr float eqMinHz (int /*band*/) noexcept { return 10.0f; }
    constexpr float eqMaxHz (int /*band*/) noexcept { return 22000.0f; }

    inline const char* eqShapeName (EqShape s) noexcept
    {
        switch (s)
        {
            case EqShape::Bell:      return "Bell";
            case EqShape::LowShelf:  return "Low Shelf";
            case EqShape::LowCut:    return "Low Cut";
            case EqShape::HighShelf: return "High Shelf";
            case EqShape::HighCut:   return "High Cut";
            case EqShape::Notch:     return "Notch";
            case EqShape::BandPass:  return "Band Pass";
            case EqShape::TiltShelf: return "Tilt Shelf";
            case EqShape::FlatTilt:  return "Flat Tilt";
        }
        return "Bell";
    }

    inline const char* eqShapeShortName (EqShape s) noexcept
    {
        switch (s)
        {
            case EqShape::Bell:      return "Bell";
            case EqShape::LowShelf:  return "L Shelf";
            case EqShape::LowCut:    return "L Cut";
            case EqShape::HighShelf: return "H Shelf";
            case EqShape::HighCut:   return "H Cut";
            case EqShape::Notch:     return "Notch";
            case EqShape::BandPass:  return "B Pass";
            case EqShape::TiltShelf: return "Tilt";
            case EqShape::FlatTilt:  return "F Tilt";
        }
        return "Bell";
    }

    inline const char* eqSlopeName (EqSlope s) noexcept
    {
        switch (s)
        {
            case EqSlope::dB6:  return "6 dB/oct";
            case EqSlope::dB12: return "12 dB/oct";
            case EqSlope::dB18: return "18 dB/oct";
            case EqSlope::dB24: return "24 dB/oct";
            case EqSlope::dB36: return "36 dB/oct";
            case EqSlope::dB48: return "48 dB/oct";
            case EqSlope::dB72: return "72 dB/oct";
            case EqSlope::dB96: return "Brickwall";
        }
        return "12 dB/oct";
    }

    inline const char* eqSlopeShortName (EqSlope s) noexcept
    {
        switch (s)
        {
            case EqSlope::dB6:  return "6 dB";
            case EqSlope::dB12: return "12 dB";
            case EqSlope::dB18: return "18 dB";
            case EqSlope::dB24: return "24 dB";
            case EqSlope::dB36: return "36 dB";
            case EqSlope::dB48: return "48 dB";
            case EqSlope::dB72: return "72 dB";
            case EqSlope::dB96: return "Brick";
        }
        return "12 dB";
    }

    inline const char* eqPlacementShortName (EqPlacement p) noexcept
    {
        switch (p)
        {
            case EqPlacement::Stereo: return "Stereo";
            case EqPlacement::Left:   return "Left";
            case EqPlacement::Right:  return "Right";
            case EqPlacement::Mid:    return "Mid";
            case EqPlacement::Side:   return "Side";
        }
        return "Stereo";
    }

    inline const char* eqPlacementTiny (EqPlacement p) noexcept
    {
        switch (p)
        {
            case EqPlacement::Stereo: return "ST";
            case EqPlacement::Left:   return "L";
            case EqPlacement::Right:  return "R";
            case EqPlacement::Mid:    return "M";
            case EqPlacement::Side:   return "S";
        }
        return "ST";
    }

    inline const char* eqCharacterName (EqCharacter c) noexcept
    {
        switch (c)
        {
            case EqCharacter::Clean:  return "Clean";
            case EqCharacter::Subtle: return "Subtle";
            case EqCharacter::Warm:   return "Warm";
        }
        return "Clean";
    }

    inline const char* eqBandShortName (int band) noexcept
    {
        static const char* names[kEqBands] {
            "1", "2", "3", "4", "5", "6", "7", "8",
            "9", "10", "11", "12", "13", "14", "15", "16"
        };
        return band >= 0 && band < kEqBands ? names[band] : "";
    }

    // Parsed AutoEQ / REW ParametricEQ.txt profile (pure C++, used by ProEqVisual + CoreTests).
    struct AutoEqBand
    {
        EqShape shape = EqShape::Bell;
        float hz = 1000.0f;
        float db = 0.0f;
        float q = kEqDefaultQ;
    };

    struct AutoEqProfile
    {
        bool hasPreamp = false;
        float preampDb = 0.0f;
        std::array<AutoEqBand, kEqBands> bands {};
        int numBands = 0;
    };

    inline AutoEqProfile parseAutoEqText (const std::string& text)
    {
        AutoEqProfile out;
        std::istringstream stream (text);
        std::string line;
        auto upper = [] (std::string s)
        {
            for (char& c : s) c = (char) std::toupper ((unsigned char) c);
            return s;
        };
        auto parseNumberAfter = [&] (const std::string& uLine, const std::string& key, float& value) -> bool
        {
            const auto pos = uLine.find (key);
            if (pos == std::string::npos) return false;
            const char* p = uLine.c_str() + pos + key.size();
            while (*p == ' ' || *p == '\t' || *p == ':') ++p;
            char* end = nullptr;
            const float v = std::strtof (p, &end);
            if (end == p || ! std::isfinite (v)) return false;
            value = v;
            return true;
        };

        while (std::getline (stream, line))
        {
            const auto u = upper (line);
            if (u.find ("PREAMP") != std::string::npos)
            {
                float preamp = 0.0f;
                if (parseNumberAfter (u, "PREAMP", preamp))
                {
                    out.hasPreamp = true;
                    out.preampDb = std::clamp (preamp, -kEqOutMaxDb, kEqOutMaxDb);
                }
                continue;
            }
            if (out.numBands >= kEqBands)
                continue;
            if (u.find ("FILTER") == std::string::npos || u.find (" ON ") == std::string::npos)
                continue;

            const auto onPos = u.find (" ON ") + 4;
            const auto fcPos = u.find ("FC", onPos);
            if (fcPos == std::string::npos) continue;
            const auto typeTok = u.substr (onPos, fcPos - onPos);

            AutoEqBand band;
            if (typeTok.find ("LSC") != std::string::npos || typeTok.find ("LSH") != std::string::npos || typeTok.find ("LS ") != std::string::npos)
                band.shape = EqShape::LowShelf;
            else if (typeTok.find ("HSC") != std::string::npos || typeTok.find ("HSH") != std::string::npos || typeTok.find ("HS ") != std::string::npos)
                band.shape = EqShape::HighShelf;
            else if (typeTok.find ("LP") != std::string::npos)
                band.shape = EqShape::HighCut;
            else if (typeTok.find ("HP") != std::string::npos)
                band.shape = EqShape::LowCut;
            else if (typeTok.find ("NO") != std::string::npos)
                band.shape = EqShape::Notch;
            else if (typeTok.find ("BP") != std::string::npos)
                band.shape = EqShape::BandPass;
            else if (typeTok.find ("PK") != std::string::npos || typeTok.find ("PEQ") != std::string::npos)
                band.shape = EqShape::Bell;
            else
                continue;

            float hz = 0.0f;
            if (! parseNumberAfter (u, "FC", hz)) continue;
            band.hz = std::clamp (hz, 10.0f, 30000.0f);

            float db = 0.0f;
            if (eqShapeUsesGain (band.shape))
                parseNumberAfter (u, "GAIN", db);
            band.db = std::clamp (db, -kEqMaxDb, kEqMaxDb);

            float q = (band.shape == EqShape::LowShelf || band.shape == EqShape::HighShelf) ? 0.707f : kEqDefaultQ;
            parseNumberAfter (u, "Q ", q);
            band.q = std::clamp (q, kEqMinQ, kEqMaxQ);

            out.bands[(size_t) out.numBands++] = band;
        }
        return out;
    }
}
