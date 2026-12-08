#pragma once

#include <cstdint>

namespace xm {

// Module format types
enum class ModuleFormat {
    XM,     // FastTracker 2 Extended Module
    MOD,    // ProTracker Module
    S3M     // ScreamTracker 3 Module
};

// XM Module Format Structures
// Based on FastTracker 2 XM format specification

#pragma pack(push, 1)

struct XMHeader {
    char id[17];                // "Extended Module: "
    char moduleName[20];        // Module name
    uint8_t padding;            // 0x1A
    char trackerName[20];       // Tracker name
    uint16_t version;           // Version number
    uint32_t headerSize;        // Header size
    uint16_t songLength;        // Song length (in pattern order table)
    uint16_t restartPos;        // Restart position
    uint16_t numChannels;       // Number of channels (2,4,6,8,10,...,32)
    uint16_t numPatterns;       // Number of patterns (max 256)
    uint16_t numInstruments;    // Number of instruments (max 128)
    uint16_t flags;             // Flags: bit 0: 0=Amiga freq table, 1=Linear freq table
    uint16_t defaultTempo;      // Default tempo
    uint16_t defaultBPM;        // Default BPM
    uint8_t patternOrderTable[256]; // Pattern order table
};

struct XMPatternHeader {
    uint32_t headerLength;      // Pattern header length
    uint8_t packingType;        // Packing type (always 0)
    uint16_t numRows;           // Number of rows in pattern (1..256)
    uint16_t packedSize;        // Packed pattern data size
};

struct XMInstrumentHeader {
    uint32_t size;              // Instrument size
    char name[22];              // Instrument name
    uint8_t type;               // Instrument type (always 0)
    uint16_t numSamples;        // Number of samples in instrument
    uint32_t sampleHeaderSize;  // Sample header size
};

struct XMSampleHeader {
    uint32_t length;            // Sample length
    uint32_t loopStart;         // Sample loop start
    uint32_t loopLength;        // Sample loop length
    uint8_t volume;             // Volume
    int8_t finetune;            // Finetune (-128..+127)
    uint8_t type;               // Type: bit 0-1: 0=No loop, 1=Forward loop, 2=Ping-pong loop; bit 4: 0=8-bit, 1=16-bit
    uint8_t panning;            // Panning (0-255)
    int8_t relativeNote;        // Relative note number (-128..+127)
    uint8_t reserved;           // Reserved
    char name[22];              // Sample name
};

#pragma pack(pop)

// Note structure (unpacked)
struct Note {
    uint8_t note = 0;           // 1-96 (0=no note, 97=key off)
    uint8_t instrument = 0;     // 0-128 (0=no instrument)
    uint8_t volumeCmd = 0;      // 0x00-0xFF (0x00=no volume command)
    uint8_t effectType = 0;     // 0x00-0xFF
    uint8_t effectParam = 0;    // 0x00-0xFF
};

// Sample data
struct Sample {
    char name[23] = {};
    uint32_t length = 0;
    uint32_t loopStart = 0;
    uint32_t loopLength = 0;
    uint8_t volume = 64;
    int8_t finetune = 0;
    uint8_t type = 0;           // Bit 0-1: loop type, bit 4: sample type (8/16-bit)
    uint8_t panning = 128;
    int8_t relativeNote = 0;
    uint32_t c2spd = 8363;      // S3M C-2 frequency (Hz) - also used for MOD compatibility
    int16_t* data = nullptr;    // Sample data (converted to 16-bit signed)

    ~Sample() {
        delete[] data;
    }

    bool hasLoop() const { return (type & 0x03) != 0; }
    bool isPingPong() const { return (type & 0x03) == 2; }
    bool is16Bit() const { return (type & 0x10) != 0; }
};

// Instrument data
struct Instrument {
    char name[23] = {};
    uint16_t numSamples = 0;
    uint8_t sampleMap[96] = {}; // Note -> sample mapping
    uint16_t volumeEnvelope[48]; // Volume envelope points (24 points, X/Y pairs)
    uint16_t panningEnvelope[48]; // Panning envelope points
    uint8_t numVolumePoints = 0;
    uint8_t numPanningPoints = 0;
    uint8_t volumeSustainPoint = 0;
    uint8_t volumeLoopStartPoint = 0;
    uint8_t volumeLoopEndPoint = 0;
    uint8_t panningSustainPoint = 0;
    uint8_t panningLoopStartPoint = 0;
    uint8_t panningLoopEndPoint = 0;
    uint8_t volumeType = 0;     // Bit 0: On; 1: Sustain; 2: Loop
    uint8_t panningType = 0;    // Bit 0: On; 1: Sustain; 2: Loop
    uint8_t vibratoType = 0;
    uint8_t vibratoSweep = 0;
    uint8_t vibratoDepth = 0;
    uint8_t vibratoRate = 0;
    uint16_t volumeFadeout = 0;
    Sample* samples = nullptr;

    ~Instrument() {
        delete[] samples;
    }
};

// Pattern data
struct Pattern {
    uint16_t numRows = 64;
    Note* data = nullptr;       // [rows * channels]

    ~Pattern() {
        delete[] data;
    }
};

} // namespace xm
