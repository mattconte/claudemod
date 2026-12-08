#include "s3mmodule.h"
#include <cstdio>
#include <cstring>
#include <algorithm>

namespace xm {

S3MModule::S3MModule() {
}

S3MModule::~S3MModule() {
}

bool S3MModule::load(const char* filename,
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
                     bool& outFastVolumeSlides) {

    FILE* fp = fopen(filename, "rb");
    if (!fp) {
        printf("Error: Failed to open S3M file: %s\n", filename);
        return false;
    }

    S3MHeader header;
    uint8_t* orderList = nullptr;
    uint16_t* instPtrs = nullptr;
    uint16_t* patPtrs = nullptr;
    uint8_t channelPanning[32];

    if (!loadHeader(fp, header, orderList, instPtrs, patPtrs, channelPanning)) {
        fclose(fp);
        return false;
    }

    // Extract module info
    strncpy(outModuleName, header.songName, std::min(moduleNameSize - 1, 28));
    outModuleName[std::min(moduleNameSize - 1, 28)] = 0;

    char trackerStr[64];
    snprintf(trackerStr, sizeof(trackerStr), "Scream Tracker %d.%02d",
             header.trackerVersion >> 8, header.trackerVersion & 0xFF);
    strncpy(outTrackerName, trackerStr, trackerNameSize - 1);
    outTrackerName[trackerNameSize - 1] = 0;

    outSongLength = header.orderCount;
    outRestartPos = 0;
    outDefaultTempo = header.initialSpeed;
    outDefaultBPM = header.initialTempo;
    outLinearFreqTable = false;  // S3M uses Amiga-style periods

    // Channels play only if enabled (bit 7 clear) PCM channels (types 0-15);
    // ST3 skips the pattern data of disabled channels, and AdLib channels
    // (16-31) have no synth here. Channel numbers stay as in the file so the
    // header panning lines up.
    int numChannels = 0;
    for (int i = 0; i < 32; i++) {
        channelEnabled[i] = !(header.channelSettings[i] & 0x80) &&
                            (header.channelSettings[i] & 0x7F) <= 15;
        if (channelEnabled[i]) {
            numChannels = i + 1;
        }
    }
    outNumChannels = numChannels;

    // ST3.00 volume slides also run on tick 0: header flag 0x40, and always
    // for files saved by ST3.00 (as st3play)
    outFastVolumeSlides = (header.flags & 0x40) || header.trackerVersion == 0x1300;

    // Default channel panning (as st3play): with the stereo flag (master
    // volume bit 7), channel types 0-7 are left and 8-15 right; otherwise
    // centre. A pan table entry with bit 0x20 set overrides it.
    for (int i = 0; i < 32; i++) {
        int pan = (header.masterVolume & 0x80) ? ((header.channelSettings[i] & 0x08) ? 192 : 64) : 128;
        if (header.defaultPan == 252 && (channelPanning[i] & 0x20)) {
            pan = (channelPanning[i] & 0x0F) << 4;
        }
        outChannelPanning[i] = (uint8_t)pan;
    }

    // Copy the order list as-is: Bxx jumps index it raw, so the player skips
    // 254 (+++) markers and treats 255 (---) as the end of the song
    int orderCount = std::min<int>(header.orderCount, 256);
    memcpy(outPatternOrderTable, orderList, orderCount);
    outSongLength = orderCount;

    outNumPatterns = header.patternCount;
    outNumInstruments = header.instrumentCount;

    // Load patterns
    if (!loadPatterns(fp, numChannels, header.patternCount, patPtrs, outPatterns)) {
        delete[] orderList;
        delete[] instPtrs;
        delete[] patPtrs;
        fclose(fp);
        return false;
    }

    // Load instruments
    bool unsignedSamples = (header.sampleFormat == 2);
    if (!loadInstruments(fp, header.instrumentCount, instPtrs, unsignedSamples, outInstruments)) {
        delete[] orderList;
        delete[] instPtrs;
        delete[] patPtrs;
        delete[] outPatterns;
        outPatterns = nullptr;
        fclose(fp);
        return false;
    }

    delete[] orderList;
    delete[] instPtrs;
    delete[] patPtrs;
    fclose(fp);
    return true;
}

bool S3MModule::loadHeader(FILE* fp, S3MHeader& header, uint8_t*& orderList, uint16_t*& instPtrs, uint16_t*& patPtrs, uint8_t* channelPanning) {
    fseek(fp, 0, SEEK_SET);

    if (fread(&header, sizeof(S3MHeader), 1, fp) != 1) {
        printf("Error: Failed to read S3M header\n");
        return false;
    }

    // Verify S3M signature
    if (memcmp(header.magic2, S3MMagic::SCRM, 4) != 0) {
        printf("Error: Invalid S3M signature\n");
        return false;
    }

    if (header.magic1 != 0x1A || header.fileType != 0x10) {
        printf("Error: Invalid S3M file type\n");
        return false;
    }

    printf("Loaded S3M: '%s' (%d orders, %d patterns, %d instruments)\n",
           header.songName, header.orderCount, header.patternCount, header.instrumentCount);

    // Read order list
    orderList = new uint8_t[header.orderCount];
    if (fread(orderList, 1, header.orderCount, fp) != header.orderCount) {
        printf("Error: Failed to read order list\n");
        delete[] orderList;
        return false;
    }

    // Read instrument parapointers
    instPtrs = new uint16_t[header.instrumentCount];
    if (fread(instPtrs, 2, header.instrumentCount, fp) != header.instrumentCount) {
        printf("Error: Failed to read instrument pointers\n");
        delete[] orderList;
        delete[] instPtrs;
        return false;
    }

    // Read pattern parapointers
    patPtrs = new uint16_t[header.patternCount];
    if (fread(patPtrs, 2, header.patternCount, fp) != header.patternCount) {
        printf("Error: Failed to read pattern pointers\n");
        delete[] orderList;
        delete[] instPtrs;
        delete[] patPtrs;
        return false;
    }

    // Read panning data if present
    if (header.defaultPan == 252) {
        if (fread(channelPanning, 1, 32, fp) != 32) {
            printf("Warning: Failed to read panning data\n");
            memset(channelPanning, 0, 32);   // no 0x20 bit: no override
        }
    } else {
        memset(channelPanning, 0, 32);
    }

    return true;
}

bool S3MModule::loadPatterns(FILE* fp, int numChannels, int numPatterns, const uint16_t* patPtrs, Pattern*& patterns) {
    patterns = new Pattern[numPatterns];

    for (int p = 0; p < numPatterns; p++) {
        uint32_t offset = patPtrs[p] * 16;

        if (offset == 0) {
            // Empty pattern
            patterns[p].numRows = 64;
            patterns[p].data = new Note[64 * numChannels];
            memset(patterns[p].data, 0, sizeof(Note) * 64 * numChannels);
            continue;
        }

        fseek(fp, offset, SEEK_SET);

        // Read packed size
        uint16_t packedSize;
        if (fread(&packedSize, 2, 1, fp) != 1) {
            printf("Error: Failed to read pattern %d size\n", p);
            return false;
        }

        // Read packed data
        uint8_t* packedData = new uint8_t[packedSize];
        if (fread(packedData, 1, packedSize, fp) != packedSize) {
            printf("Error: Failed to read pattern %d data\n", p);
            delete[] packedData;
            return false;
        }

        // Unpack pattern
        patterns[p].numRows = 64;
        patterns[p].data = new Note[64 * numChannels];
        memset(patterns[p].data, 0, sizeof(Note) * 64 * numChannels);

        if (!unpackPattern(packedData, packedSize, numChannels, patterns[p])) {
            printf("Error: Failed to unpack pattern %d\n", p);
            delete[] packedData;
            return false;
        }

        delete[] packedData;
    }

    return true;
}

bool S3MModule::unpackPattern(const uint8_t* packed, int packedSize, int numChannels, Pattern& pattern) {
    int pos = 0;
    int row = 0;

    while (pos < packedSize && row < 64) {
        uint8_t control = packed[pos++];

        if (control == 0) {
            // End of row
            row++;
            continue;
        }

        // Extract channel and flags
        int channel = control & 0x1F;
        bool hasNote = (control & 0x20) != 0;
        bool hasVolume = (control & 0x40) != 0;
        bool hasEffect = (control & 0x80) != 0;

        if (channel >= numChannels || !channelEnabled[channel]) {
            // Skip data for this channel
            if (hasNote) pos += 2;
            if (hasVolume) pos += 1;
            if (hasEffect) pos += 2;
            continue;
        }

        Note& note = pattern.data[row * numChannels + channel];

        if (hasNote) {
            if (pos + 2 > packedSize) return false;
            uint8_t s3mNote = packed[pos++];
            uint8_t s3mInst = packed[pos++];

            // Convert S3M note to XM note
            if (s3mNote == 255) {
                note.note = 0;  // Empty
            } else if (s3mNote == 254) {
                note.note = 97;  // Key off
            } else {
                uint8_t octave = s3mNote >> 4;
                uint8_t semitone = s3mNote & 0x0F;
                if (semitone < 12) {
                    note.note = (octave * 12) + semitone + 1;  // XM: 1=C-0
                }
            }

            note.instrument = s3mInst;
        }

        if (hasVolume) {
            if (pos + 1 > packedSize) return false;
            uint8_t vol = packed[pos++];
            if (vol <= 64) {
                note.volumeCmd = 0x10 + vol;  // XM volume column: $10-$50 = set volume
            }
        }

        if (hasEffect) {
            if (pos + 2 > packedSize) return false;
            uint8_t effect = packed[pos++];
            uint8_t param = packed[pos++];

            // Stored raw (command 1-26 = A-Z): the player translates S3M
            // effects at playback time, since ST3's shared effect memory
            // decides what a zero parameter means
            note.effectType = effect <= 26 ? effect : 0;
            note.effectParam = param;
        }
    }

    return true;
}

bool S3MModule::loadInstruments(FILE* fp, int numInstruments, const uint16_t* instPtrs, bool unsignedSamples, Instrument*& instruments) {
    // Instruments are 1-indexed
    instruments = new Instrument[numInstruments + 1];

    for (int i = 0; i < numInstruments; i++) {
        uint32_t offset = instPtrs[i] * 16;

        if (offset == 0) {
            // Empty instrument
            instruments[i + 1].numSamples = 0;
            instruments[i + 1].samples = nullptr;
            continue;
        }

        fseek(fp, offset, SEEK_SET);

        S3MInstrument s3mInst;
        if (fread(&s3mInst, sizeof(S3MInstrument), 1, fp) != 1) {
            printf("Error: Failed to read instrument %d\n", i + 1);
            return false;
        }

        // Only handle PCM samples
        if (!s3mInst.isPCM()) {
            printf("Warning: Skipping non-PCM instrument %d (type %d)\n", i + 1, s3mInst.type);
            instruments[i + 1].numSamples = 0;
            instruments[i + 1].samples = nullptr;
            continue;
        }

        Instrument& inst = instruments[i + 1];

        // Copy instrument name
        memcpy(inst.name, s3mInst.sampleName, 22);
        inst.name[22] = 0;

        if (s3mInst.length == 0) {
            inst.numSamples = 0;
            inst.samples = nullptr;
            continue;
        }

        // Create one sample per instrument
        inst.numSamples = 1;
        inst.samples = new Sample[1];
        Sample& sample = inst.samples[0];

        // Copy sample name
        memcpy(sample.name, s3mInst.sampleName, 22);
        sample.name[22] = 0;

        sample.length = s3mInst.length;
        sample.loopStart = s3mInst.loopStart;
        sample.loopLength = (s3mInst.loopEnd > s3mInst.loopStart) ?
                            (s3mInst.loopEnd - s3mInst.loopStart) : 0;
        sample.volume = std::min((int)s3mInst.volume, 64);
        sample.finetune = 0;
        sample.c2spd = s3mInst.c2spd;

        // Set loop type
        if (s3mInst.isLoop()) {
            sample.type = 0x01;  // Forward loop
        } else {
            sample.type = 0x00;  // No loop
        }

        sample.panning = 128;
        sample.relativeNote = 0;

        // All notes map to sample 0
        for (int n = 0; n < 96; n++) {
            inst.sampleMap[n] = 0;
        }

        // Read sample data
        uint32_t sampleOffset = s3mInst.getFileOffset();
        fseek(fp, sampleOffset, SEEK_SET);

        if (s3mInst.is16Bit()) {
            // 16-bit sample
            sample.data = new int16_t[sample.length];
            for (uint32_t j = 0; j < sample.length; j++) {
                int16_t value;
                if (fread(&value, 2, 1, fp) != 1) {
                    printf("Error: Failed to read 16-bit sample %d data at %u\n", i + 1, j);
                    return false;
                }
                if (unsignedSamples) {
                    value = (value ^ 0x8000);  // Convert unsigned to signed
                }
                sample.data[j] = value;
            }
        } else {
            // 8-bit sample
            sample.data = new int16_t[sample.length];
            for (uint32_t j = 0; j < sample.length; j++) {
                uint8_t byte;
                if (fread(&byte, 1, 1, fp) != 1) {
                    printf("Error: Failed to read 8-bit sample %d data at %u\n", i + 1, j);
                    return false;
                }
                int8_t signedByte;
                if (unsignedSamples) {
                    signedByte = (int8_t)(byte - 128);
                } else {
                    signedByte = (int8_t)byte;
                }
                // Convert to 16-bit
                sample.data[j] = (int16_t)signedByte * 256;
            }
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

} // namespace xm
