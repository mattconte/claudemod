#pragma once

#include "xmformat.h"
#include <cstdint>
#include <string>

namespace xm {

class XMModule {
public:
    XMModule();
    ~XMModule();

    bool load(const char* filename);
    void unload();

    // Module info
    const char* getModuleName() const { return moduleName; }
    const char* getTrackerName() const { return trackerName; }
    uint16_t getSongLength() const { return songLength; }
    uint16_t getRestartPos() const { return restartPos; }
    uint16_t getNumChannels() const { return numChannels; }
    uint16_t getNumPatterns() const { return numPatterns; }
    uint16_t getNumInstruments() const { return numInstruments; }
    uint16_t getDefaultTempo() const { return defaultTempo; }
    uint16_t getDefaultBPM() const { return defaultBPM; }
    bool isLinearFreqTable() const { return linearFreqTable; }
    ModuleFormat getFormat() const { return format; }
    // S3M: volume slides also run on tick 0 (ST3.00 fast volume slides)
    bool hasFastVolumeSlides() const { return fastVolumeSlides; }
    // Initial panning of a channel (0-255): MOD Amiga LRRL, S3M header pans,
    // XM centre (FT2 pans from each sample instead)
    uint8_t getDefaultPanning(int channel) const {
        return (channel >= 0 && channel < 32) ? defaultPanning[channel] : 128;
    }

    // Access data
    const uint8_t* getPatternOrderTable() const { return patternOrderTable; }
    const Pattern* getPattern(int index) const;
    const Instrument* getInstrument(int index) const;

private:
    char moduleName[21] = {};
    char trackerName[21] = {};
    uint16_t songLength = 0;
    uint16_t restartPos = 0;
    uint16_t numChannels = 0;
    uint16_t numPatterns = 0;
    uint16_t numInstruments = 0;
    uint16_t defaultTempo = 6;
    uint16_t defaultBPM = 125;
    bool linearFreqTable = false;
    uint8_t patternOrderTable[256] = {};
    uint8_t defaultPanning[32];
    bool fastVolumeSlides = false;
    ModuleFormat format = ModuleFormat::XM;

    Pattern* patterns = nullptr;
    Instrument* instruments = nullptr;

    // Format detection
    ModuleFormat detectFormat(const char* filename);

    // XM-specific loaders
    bool loadXM(const char* filename);
    bool loadHeader(FILE* fp);
    bool loadPatterns(FILE* fp);
    bool loadInstruments(FILE* fp);
    bool loadPattern(FILE* fp, Pattern& pattern);
    bool loadInstrument(FILE* fp, Instrument& instrument);
};

} // namespace xm
