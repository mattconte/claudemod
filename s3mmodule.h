#pragma once

#include "xmformat.h"
#include "s3mformat.h"
#include <cstdint>
#include <cstdio>

namespace xm {

class S3MModule {
public:
    S3MModule();
    ~S3MModule();

    // Load S3M file and convert to unified format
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
              Instrument*& outInstruments,
              uint8_t* outChannelPanning,
              bool& outFastVolumeSlides);

private:
    bool loadHeader(FILE* fp, S3MHeader& header, uint8_t*& orderList, uint16_t*& instPtrs, uint16_t*& patPtrs, uint8_t* channelPanning);
    bool loadPatterns(FILE* fp, int numChannels, int numPatterns, const uint16_t* patPtrs, Pattern*& patterns);
    bool loadInstruments(FILE* fp, int numInstruments, const uint16_t* instPtrs, bool unsignedSamples, Instrument*& instruments);
    bool unpackPattern(const uint8_t* packed, int packedSize, int numChannels, Pattern& pattern);

    bool channelEnabled[32] = {};   // enabled PCM channels (see load())
};

} // namespace xm
