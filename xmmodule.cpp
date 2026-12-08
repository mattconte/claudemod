#include "xmmodule.h"
#include "modmodule.h"
#include "s3mmodule.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>

namespace xm {

// MOD pan offset from centre: pt2play's default 20% stereo separation
// (20% of 128); 128 would be the Amiga's hard left/right
static const int MOD_STEREO_SEPARATION = 25;

XMModule::XMModule() {
}

XMModule::~XMModule() {
    unload();
}

void XMModule::unload() {
    delete[] patterns;
    patterns = nullptr;
    delete[] instruments;
    instruments = nullptr;
}

ModuleFormat XMModule::detectFormat(const char* filename) {
    FILE* fp = fopen(filename, "rb");
    if (!fp) {
        return ModuleFormat::XM;  // Default fallback
    }

    // Read first chunk to detect format
    uint8_t header[96];
    size_t bytesRead = fread(header, 1, 96, fp);
    fclose(fp);

    if (bytesRead < 44) {
        return ModuleFormat::XM;  // Not enough data
    }

    // Check for XM signature: "Extended Module: " at offset 0
    if (bytesRead >= 17 && memcmp(header, "Extended Module: ", 17) == 0) {
        return ModuleFormat::XM;
    }

    // Check for S3M signature: "SCRM" at offset 0x2C (44)
    if (bytesRead >= 48 && memcmp(header + 0x2C, "SCRM", 4) == 0) {
        return ModuleFormat::S3M;
    }

    // Check for MOD signature: magic number at offset 1080
    // Need to reopen and check
    fp = fopen(filename, "rb");
    if (fp) {
        if (fseek(fp, 1080, SEEK_SET) == 0) {
            char magic[4];
            if (fread(magic, 1, 4, fp) == 4) {
                if (memcmp(magic, "M.K.", 4) == 0 ||
                    memcmp(magic, "M!K!", 4) == 0 ||
                    memcmp(magic, "FLT4", 4) == 0 ||
                    memcmp(magic, "FLT8", 4) == 0 ||
                    memcmp(magic, "4CHN", 4) == 0 ||
                    memcmp(magic, "6CHN", 4) == 0 ||
                    memcmp(magic, "8CHN", 4) == 0) {
                    fclose(fp);
                    return ModuleFormat::MOD;
                }
            }
        }
        fclose(fp);
    }

    // Check file extension as fallback
    const char* ext = strrchr(filename, '.');
    if (ext) {
        ext++;  // Skip the dot
        if (strcasecmp(ext, "mod") == 0) return ModuleFormat::MOD;
        if (strcasecmp(ext, "s3m") == 0) return ModuleFormat::S3M;
        if (strcasecmp(ext, "xm") == 0) return ModuleFormat::XM;
    }

    // Default to XM
    return ModuleFormat::XM;
}

bool XMModule::load(const char* filename) {
    // Detect format
    format = detectFormat(filename);
    memset(defaultPanning, 128, sizeof(defaultPanning));
    fastVolumeSlides = false;

    printf("Detected format: ");
    switch (format) {
        case ModuleFormat::MOD:
            printf("ProTracker MOD\n");
            break;
        case ModuleFormat::S3M:
            printf("ScreamTracker S3M\n");
            break;
        case ModuleFormat::XM:
            printf("FastTracker XM\n");
            break;
    }

    // Load using appropriate loader
    bool success = false;

    switch (format) {
        case ModuleFormat::MOD: {
            MODModule modLoader;
            success = modLoader.load(filename,
                                    moduleName, sizeof(moduleName),
                                    trackerName, sizeof(trackerName),
                                    songLength, restartPos, numChannels,
                                    numPatterns, numInstruments,
                                    defaultTempo, defaultBPM, linearFreqTable,
                                    patternOrderTable, patterns, instruments);
            // Amiga channels are hard left/right in an LRRL pattern; use
            // pt2play's default 20% stereo separation rather than full width
            for (int i = 0; i < 32; i++) {
                bool left = (i & 3) == 0 || (i & 3) == 3;
                defaultPanning[i] = left ? 128 - MOD_STEREO_SEPARATION : 128 + MOD_STEREO_SEPARATION;
            }
            break;
        }

        case ModuleFormat::S3M: {
            S3MModule s3mLoader;
            success = s3mLoader.load(filename,
                                     moduleName, sizeof(moduleName),
                                     trackerName, sizeof(trackerName),
                                     songLength, restartPos, numChannels,
                                     numPatterns, numInstruments,
                                     defaultTempo, defaultBPM, linearFreqTable,
                                     patternOrderTable, patterns, instruments,
                                     defaultPanning, fastVolumeSlides);
            break;
        }

        case ModuleFormat::XM:
        default:
            success = loadXM(filename);
            break;
    }

    return success;
}

bool XMModule::loadXM(const char* filename) {
    FILE* fp = fopen(filename, "rb");
    if (!fp) {
        return false;
    }

    bool success = loadHeader(fp) && loadPatterns(fp) && loadInstruments(fp);

    fclose(fp);
    return success;
}

bool XMModule::loadHeader(FILE* fp) {
    XMHeader header;
    if (fread(&header, sizeof(XMHeader), 1, fp) != 1) {
        printf("Error: Failed to read XM header\n");
        return false;
    }

    // Verify XM signature
    if (strncmp(header.id, "Extended Module: ", 17) != 0) {
        printf("Error: Invalid XM signature\n");
        return false;
    }

    // Copy header data
    memcpy(moduleName, header.moduleName, 20);
    moduleName[20] = 0;
    memcpy(trackerName, header.trackerName, 20);
    trackerName[20] = 0;

    songLength = header.songLength;
    restartPos = header.restartPos;
    numChannels = header.numChannels;
    numPatterns = header.numPatterns;
    numInstruments = header.numInstruments;
    defaultTempo = header.defaultTempo;
    defaultBPM = header.defaultBPM;
    linearFreqTable = (header.flags & 1) != 0;

    memcpy(patternOrderTable, header.patternOrderTable, 256);

    // Skip to end of header (header size can vary)
    fseek(fp, 60 + header.headerSize, SEEK_SET);

    return true;
}

bool XMModule::loadPatterns(FILE* fp) {
    patterns = new Pattern[numPatterns];

    for (int i = 0; i < numPatterns; i++) {
        if (!loadPattern(fp, patterns[i])) {
            printf("Error: Failed to load pattern %d\n", i);
            return false;
        }
    }

    return true;
}

bool XMModule::loadPattern(FILE* fp, Pattern& pattern) {
    XMPatternHeader header;
    if (fread(&header, sizeof(XMPatternHeader), 1, fp) != 1) {
        printf("Error: Failed to read pattern header\n");
        return false;
    }

    pattern.numRows = header.numRows > 0 ? header.numRows : 64;

    // Allocate pattern data
    int numNotes = pattern.numRows * numChannels;
    pattern.data = new Note[numNotes];

    // Read packed pattern data
    if (header.packedSize > 0) {
        uint8_t* packedData = new uint8_t[header.packedSize];
        if (fread(packedData, 1, header.packedSize, fp) != header.packedSize) {
            delete[] packedData;
            return false;
        }

        // Unpack pattern data
        int pos = 0;
        for (int i = 0; i < numNotes; i++) {
            if (pos >= header.packedSize) break;

            uint8_t packByte = packedData[pos++];

            if (packByte & 0x80) {
                // Packed note
                if (packByte & 0x01) pattern.data[i].note = packedData[pos++];
                if (packByte & 0x02) pattern.data[i].instrument = packedData[pos++];
                if (packByte & 0x04) pattern.data[i].volumeCmd = packedData[pos++];
                if (packByte & 0x08) pattern.data[i].effectType = packedData[pos++];
                if (packByte & 0x10) pattern.data[i].effectParam = packedData[pos++];
            } else {
                // Unpacked note (all 5 bytes)
                pattern.data[i].note = packByte;
                if (pos + 4 > header.packedSize) break;
                pattern.data[i].instrument = packedData[pos++];
                pattern.data[i].volumeCmd = packedData[pos++];
                pattern.data[i].effectType = packedData[pos++];
                pattern.data[i].effectParam = packedData[pos++];
            }
        }

        delete[] packedData;
    }

    return true;
}

bool XMModule::loadInstruments(FILE* fp) {
    instruments = new Instrument[numInstruments + 1]; // +1 for 1-based indexing

    int loadedCount = 0;
    for (int i = 0; i < numInstruments; i++) {
        if (!loadInstrument(fp, instruments[i + 1])) {
            printf("Warning: Failed to load instrument %d (loaded %d/%d)\n", i + 1, loadedCount, numInstruments);
            // If we've loaded at least some instruments, continue anyway
            if (loadedCount > 0) {
                printf("Continuing with %d instruments instead of %d\n", loadedCount, numInstruments);
                numInstruments = loadedCount;
                return true;
            }
            return false;
        }
        loadedCount++;
    }

    return true;
}

bool XMModule::loadInstrument(FILE* fp, Instrument& instrument) {
    long startPos = ftell(fp);

    // Check if we're at or past EOF
    fseek(fp, 0, SEEK_END);
    long fileSize = ftell(fp);
    fseek(fp, startPos, SEEK_SET);

    if (startPos + (long)sizeof(XMInstrumentHeader) > fileSize) {
        printf("Error: Not enough data for instrument header at position 0x%lx (file ends at 0x%lx)\n",
               startPos, fileSize);
        return false;
    }

    XMInstrumentHeader header;
    if (fread(&header, sizeof(XMInstrumentHeader), 1, fp) != 1) {
        printf("Error: Failed to read instrument header at position 0x%lx\n", startPos);
        return false;
    }

    // Sanity check the header
    if (header.size < 29 || header.size > 50000 || header.numSamples > 128) {
        printf("Error: Invalid instrument header at 0x%lx (size=%u, samples=%u)\n",
               startPos, header.size, header.numSamples);
        return false;
    }

    memcpy(instrument.name, header.name, 22);
    instrument.name[22] = 0;
    instrument.numSamples = header.numSamples;

    if (instrument.numSamples > 0) {
        // Instrument size includes the header + extended data + sample headers
        // But sample data comes AFTER the entire instrument structure

        // Read extended instrument data (envelope, etc.)

        // Sample mapping (96 bytes)
        if (fread(instrument.sampleMap, 1, 96, fp) != 96) return false;

        // Volume envelope points (12 points, 4 bytes each = 48 bytes)
        for (int i = 0; i < 12; i++) {
            if (fread(&instrument.volumeEnvelope[i * 2], 2, 1, fp) != 1) return false;     // X
            if (fread(&instrument.volumeEnvelope[i * 2 + 1], 2, 1, fp) != 1) return false; // Y
        }

        // Panning envelope points (12 points, 4 bytes each = 48 bytes)
        for (int i = 0; i < 12; i++) {
            if (fread(&instrument.panningEnvelope[i * 2], 2, 1, fp) != 1) return false;     // X
            if (fread(&instrument.panningEnvelope[i * 2 + 1], 2, 1, fp) != 1) return false; // Y
        }

        // Envelope parameters
        if (fread(&instrument.numVolumePoints, 1, 1, fp) != 1) return false;
        if (fread(&instrument.numPanningPoints, 1, 1, fp) != 1) return false;
        if (fread(&instrument.volumeSustainPoint, 1, 1, fp) != 1) return false;
        if (fread(&instrument.volumeLoopStartPoint, 1, 1, fp) != 1) return false;
        if (fread(&instrument.volumeLoopEndPoint, 1, 1, fp) != 1) return false;
        if (fread(&instrument.panningSustainPoint, 1, 1, fp) != 1) return false;
        if (fread(&instrument.panningLoopStartPoint, 1, 1, fp) != 1) return false;
        if (fread(&instrument.panningLoopEndPoint, 1, 1, fp) != 1) return false;
        if (fread(&instrument.volumeType, 1, 1, fp) != 1) return false;
        if (fread(&instrument.panningType, 1, 1, fp) != 1) return false;
        if (fread(&instrument.vibratoType, 1, 1, fp) != 1) return false;
        if (fread(&instrument.vibratoSweep, 1, 1, fp) != 1) return false;
        if (fread(&instrument.vibratoDepth, 1, 1, fp) != 1) return false;
        if (fread(&instrument.vibratoRate, 1, 1, fp) != 1) return false;
        if (fread(&instrument.volumeFadeout, 2, 1, fp) != 1) return false;

        // Skip reserved bytes to pad to header.size
        // We've read 33 bytes (XMInstrumentHeader) + 96+48+48+15+2 = 242 bytes so far
        // Need to reach startPos + header.size
        long currentPos = ftell(fp);
        long targetPos = startPos + header.size;
        long bytesToSkip = targetPos - currentPos;
        if (bytesToSkip > 0 && bytesToSkip < 1000) {
            uint8_t* reserved = new uint8_t[bytesToSkip];
            if (fread(reserved, 1, bytesToSkip, fp) != (size_t)bytesToSkip) {
                delete[] reserved;
                return false;
            }
            delete[] reserved;
        }

        // Now we should be at the sample headers position
        // Allocate samples
        instrument.samples = new Sample[instrument.numSamples];

        // Read sample headers (they're part of the instrument structure)
        XMSampleHeader* sampleHeaders = new XMSampleHeader[instrument.numSamples];
        for (int i = 0; i < instrument.numSamples; i++) {
            if (fread(&sampleHeaders[i], sizeof(XMSampleHeader), 1, fp) != 1) {
                delete[] sampleHeaders;
                return false;
            }
        }

        // Sample data comes immediately after the sample headers
        // Read sample data
        for (int i = 0; i < instrument.numSamples; i++) {
            Sample& sample = instrument.samples[i];
            XMSampleHeader& sh = sampleHeaders[i];

            memcpy(sample.name, sh.name, 22);
            sample.name[22] = 0;
            sample.length = sh.length;
            sample.loopStart = sh.loopStart;
            sample.loopLength = sh.loopLength;
            sample.volume = sh.volume;
            sample.finetune = sh.finetune;
            sample.type = sh.type;
            sample.panning = sh.panning;
            sample.relativeNote = sh.relativeNote;

            if (sample.length > 0) {
                bool is16bit = sample.is16Bit();

                // Always store as 16-bit internally
                sample.data = new int16_t[sample.length];

                if (is16bit) {
                    // Read 16-bit delta-encoded data (little-endian)
                    int16_t old = 0;
                    for (uint32_t j = 0; j < sample.length; j++) {
                        uint8_t lo, hi;
                        if (fread(&lo, 1, 1, fp) != 1 || fread(&hi, 1, 1, fp) != 1) {
                            delete[] sampleHeaders;
                            return false;
                        }
                        int16_t delta = (int16_t)((hi << 8) | lo);
                        old += delta;
                        sample.data[j] = old;
                    }
                } else {
                    // Read 8-bit delta-encoded data and convert to 16-bit
                    int8_t old = 0;
                    for (uint32_t j = 0; j < sample.length; j++) {
                        int8_t delta;
                        if (fread(&delta, 1, 1, fp) != 1) {
                            delete[] sampleHeaders;
                            return false;
                        }
                        old += delta;
                        // Convert 8-bit signed (-128 to +127) to 16-bit signed (-32768 to +32767)
                        // Multiply by 256 to scale properly
                        sample.data[j] = (int16_t)old * 256;
                    }
                }
            }
        }

        delete[] sampleHeaders;
    } else {
        // No samples - seek past the instrument header to next instrument
        long nextInstrumentPos = startPos + header.size;
        fseek(fp, nextInstrumentPos, SEEK_SET);
    }

    return true;
}

const Pattern* XMModule::getPattern(int index) const {
    if (index < 0 || index >= numPatterns) return nullptr;
    return &patterns[index];
}

const Instrument* XMModule::getInstrument(int index) const {
    if (index < 1 || index > numInstruments) return nullptr;
    return &instruments[index];
}

} // namespace xm
