#include "modmodule.h"
#include <cstdio>
#include <cstring>
#include <algorithm>

namespace xm {

MODModule::MODModule() {
}

MODModule::~MODModule() {
}

uint16_t MODModule::swapEndian16(uint16_t val) {
    return ((val & 0xFF) << 8) | ((val >> 8) & 0xFF);
}

bool MODModule::load(const char* filename,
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
                     Instrument*& outInstruments) {

    FILE* fp = fopen(filename, "rb");
    if (!fp) {
        printf("Error: Failed to open MOD file: %s\n", filename);
        return false;
    }

    MODHeader header;
    int numChannels = 0;
    bool is15Sample = false;

    if (!loadHeader(fp, header, numChannels, is15Sample)) {
        fclose(fp);
        return false;
    }

    // Extract module info
    strncpy(outModuleName, header.songName, std::min(moduleNameSize - 1, 20));
    outModuleName[std::min(moduleNameSize - 1, 20)] = 0;

    strncpy(outTrackerName, "ProTracker", trackerNameSize - 1);
    outTrackerName[trackerNameSize - 1] = 0;

    outSongLength = header.songLength;
    outRestartPos = 0; // MOD doesn't really use restart position
    outNumChannels = numChannels;
    outDefaultTempo = 6;  // MOD default speed (ticks per row)
    outDefaultBPM = 125;  // MOD default BPM
    outLinearFreqTable = false; // MOD uses Amiga period table

    // Find highest pattern number
    int maxPattern = 0;
    for (int i = 0; i < header.songLength; i++) {
        if (header.patternOrder[i] > maxPattern) {
            maxPattern = header.patternOrder[i];
        }
    }
    outNumPatterns = maxPattern + 1;

    // Copy pattern order table
    memcpy(outPatternOrderTable, header.patternOrder, 128);

    // Number of samples/instruments
    int numSamples = is15Sample ? 15 : 31;
    outNumInstruments = numSamples;

    // Load patterns
    if (!loadPatterns(fp, numChannels, outNumPatterns, outPatterns)) {
        fclose(fp);
        return false;
    }

    // Load samples
    if (!loadSamples(fp, header, numSamples, outInstruments)) {
        delete[] outPatterns;
        outPatterns = nullptr;
        fclose(fp);
        return false;
    }

    fclose(fp);
    return true;
}

bool MODModule::loadHeader(FILE* fp, MODHeader& header, int& numChannels, bool& is15Sample) {
    // Try reading as 31-sample MOD first
    fseek(fp, 0, SEEK_SET);

    if (fread(&header, sizeof(MODHeader), 1, fp) != 1) {
        printf("Error: Failed to read MOD header\n");
        return false;
    }

    // Check for magic number at offset 1080
    numChannels = getChannelCount(header.magic);

    // Check if this is a valid magic number
    bool hasValidMagic = (
        memcmp(header.magic, MODMagic::MK, 4) == 0 ||
        memcmp(header.magic, MODMagic::MK2, 4) == 0 ||
        memcmp(header.magic, MODMagic::FLT4, 4) == 0 ||
        memcmp(header.magic, MODMagic::FLT8, 4) == 0 ||
        memcmp(header.magic, MODMagic::CHN4, 4) == 0 ||
        memcmp(header.magic, MODMagic::CHN6, 4) == 0 ||
        memcmp(header.magic, MODMagic::CHN8, 4) == 0
    );

    if (!hasValidMagic) {
        // Try as 15-sample MOD (no magic number)
        // 15-sample MODs have header at offset 0-599
        fseek(fp, 0, SEEK_SET);

        // Read song name
        if (fread(header.songName, 1, 20, fp) != 20) {
            printf("Error: Failed to read 15-sample MOD song name\n");
            return false;
        }

        // Read 15 sample headers
        for (int i = 0; i < 15; i++) {
            if (fread(&header.samples[i], sizeof(MODSample), 1, fp) != 1) {
                printf("Error: Failed to read 15-sample MOD sample header %d\n", i);
                return false;
            }
        }

        // Zero out remaining samples
        memset(&header.samples[15], 0, sizeof(MODSample) * 16);

        // Read song length and pattern data
        if (fread(&header.songLength, 1, 1, fp) != 1 ||
            fread(&header.restartPos, 1, 1, fp) != 1 ||
            fread(header.patternOrder, 1, 128, fp) != 128) {
            printf("Error: Failed to read 15-sample MOD pattern data\n");
            return false;
        }

        numChannels = 4;  // 15-sample MODs are always 4-channel
        is15Sample = true;
        memcpy(header.magic, "M.K.", 4);
    } else {
        is15Sample = false;
    }

    // Validate song length
    if (header.songLength == 0 || header.songLength > 128) {
        printf("Error: Invalid MOD song length: %d\n", header.songLength);
        return false;
    }

    printf("Loaded MOD: '%.*s' (%d-sample, %d channels, %d orders)\n",
           20, header.songName, is15Sample ? 15 : 31, numChannels, header.songLength);

    return true;
}

bool MODModule::loadPatterns(FILE* fp, int numChannels, int numPatterns, Pattern*& patterns) {
    patterns = new Pattern[numPatterns];

    for (int p = 0; p < numPatterns; p++) {
        patterns[p].numRows = 64;  // MOD patterns are always 64 rows
        patterns[p].data = new Note[64 * numChannels];
        memset(patterns[p].data, 0, sizeof(Note) * 64 * numChannels);

        // Read pattern data
        for (int row = 0; row < 64; row++) {
            for (int ch = 0; ch < numChannels; ch++) {
                MODNote modNote;
                if (fread(&modNote, sizeof(MODNote), 1, fp) != 1) {
                    printf("Error: Failed to read pattern %d row %d channel %d\n", p, row, ch);
                    return false;
                }

                Note& xmNote = patterns[p].data[row * numChannels + ch];
                convertMODNote(modNote, xmNote);
            }
        }
    }

    return true;
}

bool MODModule::loadSamples(FILE* fp, const MODHeader& header, int numSamples, Instrument*& instruments) {
    // MOD has samples, not instruments, so we create one instrument per sample
    // Instruments are 1-indexed in XM, so we allocate numSamples+1
    instruments = new Instrument[numSamples + 1];

    for (int i = 0; i < numSamples; i++) {
        const MODSample& modSample = header.samples[i];
        Instrument& inst = instruments[i + 1];  // 1-indexed

        // Copy sample name to instrument
        memcpy(inst.name, modSample.name, 22);
        inst.name[22] = 0;

        // Convert length from words to bytes
        uint32_t length = swapEndian16(modSample.length) * 2;
        uint32_t loopStart = swapEndian16(modSample.loopStart) * 2;
        uint32_t loopLength = swapEndian16(modSample.loopLength) * 2;

        // 15-sample Soundtracker modules store the loop start in bytes
        if (numSamples == 15) {
            loopStart /= 2;
        }

        // Clamp loops that run past the end of the sample
        if (loopStart >= length) {
            loopLength = 0;
        } else if (loopStart + loopLength > length) {
            loopLength = length - loopStart;
        }

        if (length == 0) {
            inst.numSamples = 0;
            inst.samples = nullptr;
            continue;
        }

        // Create one sample per instrument
        inst.numSamples = 1;
        inst.samples = new Sample[1];
        Sample& sample = inst.samples[0];

        // Copy sample name
        memcpy(sample.name, modSample.name, 22);
        sample.name[22] = 0;

        sample.length = length;
        sample.loopStart = loopStart;
        sample.loopLength = loopLength;
        sample.volume = std::min((int)modSample.volume, 64);

        // Convert finetune (lower 4 bits, signed nibble)
        int8_t finetune = modSample.finetune & 0x0F;
        if (finetune > 7) finetune -= 16;  // Sign extend from 4-bit
        sample.finetune = finetune * 16;  // Scale to XM finetune range

        // MOD samples don't loop if loopLength <= 2
        if (loopLength > 2) {
            sample.type = 0x01;  // Forward loop
        } else {
            sample.type = 0x00;  // No loop
        }

        sample.panning = 128;  // Center panning
        sample.relativeNote = 0;
        sample.c2spd = 8363;  // Default C-2 speed (NTSC)

        // All notes map to sample 0
        for (int n = 0; n < 96; n++) {
            inst.sampleMap[n] = 0;
        }

        // Read sample data (8-bit signed PCM)
        sample.data = new int16_t[length];
        for (uint32_t j = 0; j < length; j++) {
            int8_t byte;
            if (fread(&byte, 1, 1, fp) != 1) {
                printf("Error: Failed to read sample %d data at offset %u\n", i + 1, j);
                return false;
            }
            // Convert 8-bit signed to 16-bit signed
            sample.data[j] = (int16_t)byte * 256;
        }

        // Initialize envelope to disabled
        inst.numVolumePoints = 0;
        inst.numPanningPoints = 0;
        inst.volumeType = 0;
        inst.panningType = 0;
        inst.volumeFadeout = 0;
    }

    return true;
}

void MODModule::convertMODNote(const MODNote& modNote, Note& xmNote) {
    uint8_t sample = modNote.getSample();
    uint16_t period = modNote.getPeriod();
    uint8_t effect = modNote.getEffect();
    uint8_t param = modNote.getParam();

    // Convert sample number (1-31 in MOD, 1-128 in XM)
    xmNote.instrument = sample;

    // Convert period to note
    if (period > 0) {
        xmNote.note = periodToNote(period);
    } else {
        xmNote.note = 0;
    }

    // Effects map 1:1 onto XM effects. MOD has no volume column; Cxx stays an
    // effect (copying its raw param into the volume column would misread it
    // as an XM volume-column command, e.g. C20 as "set volume 16").
    xmNote.effectType = effect;
    xmNote.effectParam = param;
    xmNote.volumeCmd = 0;
}

} // namespace xm
