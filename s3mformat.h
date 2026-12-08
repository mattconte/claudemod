#pragma once

#include <cstdint>

namespace xm {

// ScreamTracker S3M Module Format Structures
// Based on ScreamTracker 3.21 specification

#pragma pack(push, 1)

// S3M File header (96 bytes + variable data)
struct S3MHeader {
    char songName[28];          // Song title (null-terminated)
    uint8_t magic1;             // 0x1A
    uint8_t fileType;           // 0x10 = ST3 module
    uint16_t reserved1;         // 0x0000
    uint16_t orderCount;        // Number of orders (should be even)
    uint16_t instrumentCount;   // Number of instruments (max 99)
    uint16_t patternCount;      // Number of patterns (max 100)
    uint16_t flags;             // Flags (bit 0: ST2 vibrato, bit 1: ST2 tempo, etc.)
    uint16_t trackerVersion;    // $1320 = ST3.20, $1321 = ST3.21, etc.
    uint16_t sampleFormat;      // 1 = signed samples, 2 = unsigned samples
    char magic2[4];             // "SCRM"
    uint8_t globalVolume;       // Master volume 0-64
    uint8_t initialSpeed;       // Initial speed (frames per row, default 6)
    uint8_t initialTempo;       // Initial tempo (BPM, default 125)
    uint8_t masterVolume;       // Bit 7: stereo flag, bits 0-6: volume
    uint8_t ultraClickRemoval;  // GUS click removal (number of channels)
    uint8_t defaultPan;         // 252 = use panning, else no panning
    uint8_t reserved2[8];       // Unused
    uint16_t ptrSpecial;        // Pointer to special data
    uint8_t channelSettings[32]; // Channel settings (0-15 PCM, 16-29 AdLib, 255=unused)
    // Following header:
    // uint8_t orderList[orderCount];           // Pattern play sequence
    // uint16_t instrumentPointers[instrumentCount]; // Parapointers to instruments
    // uint16_t patternPointers[patternCount];  // Parapointers to patterns
    // uint8_t panningData[32];                 // If defaultPan == 252
};

// S3M Instrument/Sample header (80 bytes)
struct S3MInstrument {
    uint8_t type;               // 0=empty, 1=PCM, 2-7=AdLib
    char dosFilename[12];       // DOS 8.3 filename
    uint8_t paraHigh;           // Sample data parapointer high byte
    uint16_t paraLow;           // Sample data parapointer low word
    uint32_t length;            // Sample length in bytes
    uint32_t loopStart;         // Loop start offset
    uint32_t loopEnd;           // Loop end (points 1 past last byte)
    uint8_t volume;             // Default volume 0-64
    uint8_t reserved;           // 0x00
    uint8_t pack;               // 0=unpacked, 1=DP30ADPCM
    uint8_t flags;              // Bit 0: loop, Bit 1: stereo, Bit 2: 16-bit
    uint32_t c2spd;             // C-2 frequency in Hz (default 8363)
    uint8_t internal[12];       // Internal data (zero in file)
    char sampleName[28];        // Sample name
    char magic[4];              // "SCRS" or "SCRI"

    // Helper functions
    bool isLoop() const { return (flags & 0x01) != 0; }
    bool isStereo() const { return (flags & 0x02) != 0; }
    bool is16Bit() const { return (flags & 0x04) != 0; }
    bool isPCM() const { return type == 1; }

    uint32_t getFileOffset() const {
        return ((uint32_t)paraHigh << 16 | paraLow) << 4;
    }
};

#pragma pack(pop)

// S3M Pattern cell structure (for unpacked patterns)
struct S3MCell {
    uint8_t note;               // 255=empty, 254=key off, else: high nibble=octave, low=note
    uint8_t instrument;         // 0-99 (0=no change)
    uint8_t volume;             // 0-64, 255=use default
    uint8_t effect;             // Effect command (A-Z → 1-26)
    uint8_t effectParam;        // Effect parameter

    bool isEmpty() const {
        return note == 255 && instrument == 0 && volume == 255 && effect == 0;
    }

    // Convert S3M note to XM note (1-96)
    uint8_t toXMNote() const {
        if (note == 255) return 0;          // Empty
        if (note == 254) return 97;         // Key off
        uint8_t octave = note >> 4;
        uint8_t semitone = note & 0x0F;
        if (semitone >= 12) return 0;       // Invalid note
        return (octave * 12) + semitone + 1; // XM: 1=C-0
    }
};

// S3M Magic strings
namespace S3MMagic {
    const char SCRM[5] = "SCRM";  // Header magic
    const char SCRS[5] = "SCRS";  // PCM sample magic
    const char SCRI[5] = "SCRI";  // AdLib instrument magic
}

// S3M Period table for frequency calculation
const uint16_t S3M_PERIODS[12] = {
    1712, 1616, 1524, 1440, 1356, 1280, 1208, 1140, 1076, 1016, 960, 907
};

} // namespace xm
