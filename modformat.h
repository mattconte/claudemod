#pragma once

#include <cstdint>
#include <cstring>

namespace xm {

// ProTracker MOD Module Format Structures
// Based on ProTracker 2.3 specification

#pragma pack(push, 1)

// MOD Sample header (30 bytes each, 31 samples in header)
struct MODSample {
    char name[22];              // Sample name (null-padded)
    uint16_t length;            // Length in words (big-endian) - multiply by 2 for bytes
    int8_t finetune;            // Lower 4 bits: signed nibble -8 to +7
    uint8_t volume;             // Default volume 0-64
    uint16_t loopStart;         // Loop start in words (big-endian)
    uint16_t loopLength;        // Loop length in words (big-endian)
};

// MOD file header structure
struct MODHeader {
    char songName[20];          // Song name (null-padded)
    MODSample samples[31];      // 31 sample headers (930 bytes)
    uint8_t songLength;         // Song length (number of patterns to play)
    uint8_t restartPos;         // Restart position (usually 127)
    uint8_t patternOrder[128];  // Pattern order table
    char magic[4];              // Magic number: "M.K.", "M!K!", "FLT4", "FLT8", etc.
};

// MOD note structure (4 bytes per channel, unpacked)
// Packed format:
//   Byte 0: aaaaBBBB  (a=sample upper 4 bits, B=period upper 4 bits)
//   Byte 1: BBBBBBBB  (B=period lower 8 bits)
//   Byte 2: aaaaCCCC  (a=sample lower 4 bits, C=effect type)
//   Byte 3: PPPPPPPP  (P=effect parameter)
struct MODNote {
    uint8_t samplePeriodHi;     // Sample high nibble + Period high nibble
    uint8_t periodLo;           // Period low byte
    uint8_t sampleEffectType;   // Sample low nibble + Effect type
    uint8_t effectParam;        // Effect parameter

    // Helper functions to extract fields
    uint8_t getSample() const {
        return (samplePeriodHi & 0xF0) | ((sampleEffectType & 0xF0) >> 4);
    }

    uint16_t getPeriod() const {
        return ((samplePeriodHi & 0x0F) << 8) | periodLo;
    }

    uint8_t getEffect() const {
        return sampleEffectType & 0x0F;
    }

    uint8_t getParam() const {
        return effectParam;
    }
};

#pragma pack(pop)

// MOD Magic number identifiers
namespace MODMagic {
    const char MK[5] = "M.K.";   // Standard 4-channel, 31 samples
    const char MK2[5] = "M!K!";  // >64 patterns
    const char FLT4[5] = "FLT4"; // Startrekker 4-channel
    const char FLT8[5] = "FLT8"; // Startrekker 8-channel
    const char CHN4[5] = "4CHN"; // FastTracker 4-channel
    const char CHN6[5] = "6CHN"; // FastTracker 6-channel
    const char CHN8[5] = "8CHN"; // FastTracker 8-channel
}

// MOD Period table for note conversion
// Finetune 0, covering C-1 to B-3
const uint16_t MOD_PERIODS[3 * 12] = {
    // Octave 1
    856, 808, 762, 720, 678, 640, 604, 570, 538, 508, 480, 453,
    // Octave 2
    428, 404, 381, 360, 339, 320, 302, 285, 269, 254, 240, 226,
    // Octave 3
    214, 202, 190, 180, 170, 160, 151, 143, 135, 127, 120, 113
};

// Helper function to convert MOD period to note number (1-96 for XM)
inline uint8_t periodToNote(uint16_t period) {
    if (period == 0) return 0;

    // Find closest period in table
    int bestIdx = 0;
    int bestDiff = 999999;

    for (int i = 0; i < 36; i++) {
        int diff = period > MOD_PERIODS[i] ?
                   period - MOD_PERIODS[i] : MOD_PERIODS[i] - period;
        if (diff < bestDiff) {
            bestDiff = diff;
            bestIdx = i;
        }
    }

    // Convert to an XM note: ProTracker C-1 (856) is XM C-3 (37), so PT C-2
    // (428) is C-4, which the player plays at 8363 Hz (as FT2 imports MODs)
    return bestIdx + 37;
}

// Helper function to detect number of channels from magic number
inline int getChannelCount(const char magic[4]) {
    if (memcmp(magic, MODMagic::MK, 4) == 0 ||
        memcmp(magic, MODMagic::MK2, 4) == 0 ||
        memcmp(magic, MODMagic::FLT4, 4) == 0 ||
        memcmp(magic, MODMagic::CHN4, 4) == 0) {
        return 4;
    }
    if (memcmp(magic, MODMagic::CHN6, 4) == 0) return 6;
    if (memcmp(magic, MODMagic::CHN8, 4) == 0 ||
        memcmp(magic, MODMagic::FLT8, 4) == 0) return 8;
    return 4; // Default
}

} // namespace xm
