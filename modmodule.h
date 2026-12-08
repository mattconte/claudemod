#pragma once

#include "xmformat.h"
#include "modformat.h"
#include <cstdint>
#include <cstdio>

namespace xm {

class MODModule {
public:
    MODModule();
    ~MODModule();

    // Load MOD file and convert to unified format
    bool load(const char* filename,
              char* outModuleName, int moduleNameSize,
              char* outTrackerName, int trackerNameSize,
              uint16_t& outSongLength,
              uint16_t& outRestartPos,
              uint16_t& outNumChannels,
              uint16_t& outNumPatterns,
              uint16_t& outNumInstruments,
              uint16_t& outDefaultTempo,
              uint16_t& outDefaultBPM,
              bool& outLinearFreqTable,
              uint8_t* outPatternOrderTable,
              Pattern*& outPatterns,
              Instrument*& outInstruments);

private:
    bool loadHeader(FILE* fp, MODHeader& header, int& numChannels, bool& is15Sample);
    bool loadPatterns(FILE* fp, int numChannels, int numPatterns, Pattern*& patterns);
    bool loadSamples(FILE* fp, const MODHeader& header, int numSamples, Instrument*& instruments);

    // Helper functions
    uint16_t swapEndian16(uint16_t val);
    void convertMODNote(const MODNote& modNote, Note& xmNote);
};

} // namespace xm
