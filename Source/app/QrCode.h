#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace omx
{
// Minimal ISO/IEC 18004 byte-mode QR code encoder (Versions 1-4, single-block ECC).
// Supports UTF-8 URLs up to 78 bytes without external dependencies.
struct QrMatrix
{
    int size = 0;
    std::vector<uint8_t> modules;   // row-major: 1 = dark, 0 = light

    bool isDark (int x, int y) const noexcept
    {
        return x >= 0 && y >= 0 && x < size && y < size && modules[(size_t) (y * size + x)] != 0;
    }
};

namespace detail
{
    inline uint8_t gfMul (uint8_t a, uint8_t b) noexcept
    {
        uint8_t r = 0;
        for (int i = 0; i < 8; ++i)
        {
            if (b & 1) r ^= a;
            const bool hi = (a & 0x80) != 0;
            a <<= 1;
            if (hi) a ^= 0x1d;   // GF(256) modulo x^8 + x^4 + x^3 + x^2 + 1 (0x11d)
            b >>= 1;
        }
        return r;
    }

    inline std::vector<uint8_t> rsEcc (const std::vector<uint8_t>& data, int eccLen)
    {
        // Generator polynomial (x - 2^0)(x - 2^1)...(x - 2^(eccLen-1))
        uint8_t root = 1;
        std::vector<uint8_t> div ((size_t) eccLen + 1, 0);
        div[0] = 1;
        for (int i = 0; i < eccLen; ++i)
        {
            for (int j = i + 1; j > 0; --j)
                div[(size_t) j] = (uint8_t) (div[(size_t) j] ^ gfMul (div[(size_t) (j - 1)], root));
            root = gfMul (root, 2);
        }
        // div[0..eccLen] now holds generator coefficients from highest degree (div[0]=1) to x^0 (div[eccLen]).
        std::vector<uint8_t> rem ((size_t) eccLen, 0);
        for (uint8_t b : data)
        {
            const uint8_t factor = (uint8_t) (b ^ rem[0]);
            std::memmove (rem.data(), rem.data() + 1, (size_t) (eccLen - 1));
            rem[(size_t) (eccLen - 1)] = 0;
            for (int j = 0; j < eccLen; ++j)
                rem[(size_t) j] ^= gfMul (div[(size_t) (j + 1)], factor);
        }
        return rem;
    }

    inline bool maskCond (int mask, int r, int c) noexcept
    {
        switch (mask)
        {
            case 0: return ((r + c) & 1) == 0;
            case 1: return (r & 1) == 0;
            case 2: return (c % 3) == 0;
            case 3: return ((r + c) % 3) == 0;
            case 4: return (((r / 2) + (c / 3)) & 1) == 0;
            case 5: return ((r * c) % 2 + (r * c) % 3) == 0;
            case 6: return ((((r * c) % 2) + ((r * c) % 3)) & 1) == 0;
            default: return ((((r + c) % 2) + ((r * c) % 3)) & 1) == 0;
        }
    }

    inline int formatInfoBits (int ecBits, int mask) noexcept
    {
        const int data = ((ecBits & 3) << 3) | (mask & 7);
        int rem = data << 10;
        for (int i = 14; i >= 10; --i)
            if (rem & (1 << i))
                rem ^= (0x537 << (i - 10));
        return ((data << 10) | rem) ^ 0x5412;
    }

    inline int evaluatePenalty (const std::vector<uint8_t>& m, int sz) noexcept
    {
        int penalty = 0;
        auto at = [&] (int r, int c) { return m[(size_t) (r * sz + c)] != 0; };

        // Rule 1: 5+ same-colour modules in a row or column.
        for (int r = 0; r < sz; ++r)
        {
            int run = 1;
            for (int c = 1; c < sz; ++c)
            {
                if (at (r, c) == at (r, c - 1)) { if (++run == 5) penalty += 3; else if (run > 5) ++penalty; }
                else run = 1;
            }
        }
        for (int c = 0; c < sz; ++c)
        {
            int run = 1;
            for (int r = 1; r < sz; ++r)
            {
                if (at (r, c) == at (r - 1, c)) { if (++run == 5) penalty += 3; else if (run > 5) ++penalty; }
                else run = 1;
            }
        }
        // Rule 2: 2x2 blocks of same colour.
        for (int r = 0; r < sz - 1; ++r)
            for (int c = 0; c < sz - 1; ++c)
            {
                const bool v = at (r, c);
                if (v == at (r, c + 1) && v == at (r + 1, c) && v == at (r + 1, c + 1))
                    penalty += 3;
            }
        return penalty;
    }
}

inline QrMatrix encodeQr (const std::string& text)
{
    struct Spec { int ver, dataBytes, eccBytes, ecBits, alignPos; };
    static constexpr Spec specs[] {
        { 1, 16, 10, 0 /* M */, 0  },   // max 14 bytes
        { 2, 28, 16, 0 /* M */, 18 },   // max 26 bytes
        { 3, 44, 26, 0 /* M */, 22 },   // max 42 bytes
        { 4, 80, 20, 1 /* L */, 26 }    // max 78 bytes (single-block L)
    };

    const Spec* chosen = nullptr;
    for (const auto& sp : specs)
        if ((int) text.size() <= sp.dataBytes - 2) { chosen = &sp; break; }
    if (chosen == nullptr)
        return {};

    // Build bit stream: mode (0100 = Byte, 4 bits) + len (8 bits) + payload + terminator + pad codewords.
    std::vector<uint8_t> codewords;
    codewords.reserve ((size_t) chosen->dataBytes);

    uint32_t acc = 0;
    int accBits = 0;
    auto pushBits = [&] (uint32_t val, int count)
    {
        acc = (acc << count) | (val & ((1u << count) - 1u));
        accBits += count;
        while (accBits >= 8)
        {
            accBits -= 8;
            codewords.push_back ((uint8_t) ((acc >> accBits) & 0xffu));
        }
    };

    pushBits (0b0100, 4);
    pushBits ((uint32_t) text.size(), 8);
    for (unsigned char ch : text)
        pushBits (ch, 8);

    const int maxBits = chosen->dataBytes * 8;
    const int remBits = maxBits - ((int) codewords.size() * 8 + accBits);
    pushBits (0, std::min (4, remBits));
    if (accBits > 0)
        pushBits (0, 8 - accBits);

    for (int padIdx = 0; (int) codewords.size() < chosen->dataBytes; ++padIdx)
        codewords.push_back ((padIdx & 1) == 0 ? 0xEC : 0x11);

    const auto ecc = detail::rsEcc (codewords, chosen->eccBytes);
    std::vector<uint8_t> stream = codewords;
    stream.insert (stream.end(), ecc.begin(), ecc.end());

    const int sz = 17 + chosen->ver * 4;
    std::vector<uint8_t> base ((size_t) (sz * sz), 0);
    std::vector<uint8_t> isFunc ((size_t) (sz * sz), 0);

    auto setFunc = [&] (int r, int c, bool dark)
    {
        if (r >= 0 && c >= 0 && r < sz && c < sz)
        {
            base[(size_t) (r * sz + c)] = dark ? 1 : 0;
            isFunc[(size_t) (r * sz + c)] = 1;
        }
    };

    auto drawFinder = [&] (int top, int left)
    {
        for (int dr = -1; dr <= 7; ++dr)
            for (int dc = -1; dc <= 7; ++dc)
            {
                const int r = top + dr, c = left + dc;
                if (r < 0 || c < 0 || r >= sz || c >= sz)
                    continue;
                const bool inBox = dr >= 0 && dr <= 6 && dc >= 0 && dc <= 6;
                const int dist = std::max (std::abs (dr - 3), std::abs (dc - 3));
                const bool dark = inBox && (dist == 3 || dist <= 1);
                setFunc (r, c, dark);
            }
    };
    drawFinder (0, 0);
    drawFinder (0, sz - 7);
    drawFinder (sz - 7, 0);

    if (chosen->alignPos > 0)
    {
        const int cr = chosen->alignPos, cc = chosen->alignPos;
        for (int dr = -2; dr <= 2; ++dr)
            for (int dc = -2; dc <= 2; ++dc)
                setFunc (cr + dr, cc + dc, std::max (std::abs (dr), std::abs (dc)) != 1);
    }

    for (int i = 8; i < sz - 8; ++i)
    {
        setFunc (6, i, (i & 1) == 0);
        setFunc (i, 6, (i & 1) == 0);
    }
    setFunc (sz - 8, 8, true);   // dark module

    // Reserve format-info cells (actual bits placed per mask below).
    for (int i = 0; i <= 8; ++i)
    {
        if (i != 6) { setFunc (8, i, false); setFunc (i, 8, false); }
    }
    for (int i = sz - 8; i < sz; ++i)
    {
        setFunc (8, i, false);
        if (i != sz - 8) setFunc (i, 8, false);
    }

    // Place data bits in upward/downward zigzag columns.
    size_t bitIdx = 0;
    const size_t totalBits = stream.size() * 8;
    for (int right = sz - 1; right >= 1; right -= 2)
    {
        if (right == 6) right = 5;
        const bool upward = (((sz - 1 - right) / 2) & 1) == 0;
        for (int step = 0; step < sz; ++step)
        {
            const int r = upward ? (sz - 1 - step) : step;
            for (int dx = 0; dx < 2; ++dx)
            {
                const int c = right - dx;
                if (isFunc[(size_t) (r * sz + c)])
                    continue;
                bool bit = false;
                if (bitIdx < totalBits)
                {
                    bit = ((stream[bitIdx >> 3] >> (7 - (bitIdx & 7))) & 1) != 0;
                    ++bitIdx;
                }
                base[(size_t) (r * sz + c)] = bit ? 1 : 0;
            }
        }
    }

    auto applyFormat = [&] (std::vector<uint8_t>& mat, int mask)
    {
        const int fmt = detail::formatInfoBits (chosen->ecBits, mask);
        for (int i = 0; i <= 5; ++i)
        {
            const bool bit = ((fmt >> (14 - i)) & 1) != 0;
            mat[(size_t) (8 * sz + i)] = bit ? 1 : 0;
            mat[(size_t) ((sz - 1 - i) * sz + 8)] = bit ? 1 : 0;
        }
        mat[(size_t) (8 * sz + 7)] = ((fmt >> 8) & 1);
        mat[(size_t) ((sz - 7) * sz + 8)] = ((fmt >> 8) & 1);
        mat[(size_t) (8 * sz + 8)] = ((fmt >> 7) & 1);
        mat[(size_t) (7 * sz + 8)] = ((fmt >> 6) & 1);
        for (int i = 0; i <= 5; ++i)
            mat[(size_t) ((5 - i) * sz + 8)] = ((fmt >> (5 - i)) & 1);
        for (int i = 0; i <= 7; ++i)
            mat[(size_t) (8 * sz + (sz - 8 + i))] = ((fmt >> (7 - i)) & 1);
    };

    int bestScore = 1 << 30;
    std::vector<uint8_t> bestMat;
    for (int mask = 0; mask < 8; ++mask)
    {
        auto candidate = base;
        for (int r = 0; r < sz; ++r)
            for (int c = 0; c < sz; ++c)
                if (! isFunc[(size_t) (r * sz + c)] && detail::maskCond (mask, r, c))
                    candidate[(size_t) (r * sz + c)] ^= 1;

        applyFormat (candidate, mask);
        const int score = detail::evaluatePenalty (candidate, sz);
        if (score < bestScore)
        {
            bestScore = score;
            bestMat = std::move (candidate);
        }
    }

    return { sz, std::move (bestMat) };
}
}
