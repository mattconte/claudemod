#include "xmplayer.h"
#include "modformat.h"
#include "s3mformat.h"
#include <cstring>
#include <cmath>
#include <cstdlib>
#include <algorithm>
#include <cassert>

namespace xm {

namespace {

// Vibrato/tremolo waveform for position 0-63, range -255..255, as in PT/FT2
// (0 sine, 1 ramp down, 2 square, 3 random)
int waveValue(uint8_t wave, uint8_t pos) {
    pos &= 63;
    switch (wave & 3) {
        case 0:
            return (int)lrint(255.0 * sin(pos * M_PI / 32.0));
        case 1:
            return pos < 32 ? pos * 8 : -(255 - (pos - 32) * 8);
        case 2:
            return pos < 32 ? 255 : -255;
        default:
            return (rand() % 511) - 255;
    }
}

// wave * depth >> shift on the magnitude, then signed, as PT does (so the
// swing is symmetric)
int scaleWave(int wave, int depth, int shift) {
    int scaled = (std::abs(wave) * depth) >> shift;
    return wave < 0 ? -scaled : scaled;
}

// FT2 instrument autovibrato waveform for position 0-255, range -64..64
// (0 sine, 1 square, 2 ramp up, 3 ramp down)
int autoVibratoWave(uint8_t type, uint8_t pos) {
    switch (type & 3) {
        case 0:
            return (int)lrint(-64.0 * sin(pos * M_PI / 128.0));
        case 1:
            return pos > 127 ? 64 : -64;
        case 2:
            return (((pos >> 1) + 64) & 127) - 64;
        default:
            return (((0 - (pos >> 1)) + 64) & 127) - 64;
    }
}

// Advance an envelope position by one tick (sustain holds while the key is
// down; the loop wraps from its end point back to its start point)
void advanceEnvelope(uint16_t& pos, const uint16_t* env, uint8_t numPoints, uint8_t type,
                     uint8_t sustainPoint, uint8_t loopStart, uint8_t loopEnd, bool keyOn) {
    if (!(type & 0x01) || numPoints == 0) return;
    if ((type & 0x02) && keyOn && sustainPoint < numPoints && pos >= env[sustainPoint * 2]) {
        return;
    }
    if (pos < 65535) pos++;
    if ((type & 0x04) && loopStart < numPoints && loopEnd < numPoints) {
        if (pos >= env[loopEnd * 2]) {
            pos = env[loopStart * 2];
        }
    }
}

// ST3 S2x finetune -> C-2 speed
const uint16_t S3M_FINETUNE_C2SPD[16] = {
    7895, 7941, 7985, 8046, 8107, 8169, 8232, 8280,
    8363, 8413, 8463, 8529, 8581, 8651, 8723, 8757
};

// S3M Dxy volume slide as an XM effect: Dx0 up, D0y down, DxF fine up,
// DFy fine down (DF0/D0F are normal slides by 15)
void s3mVolumeSlide(uint8_t param, uint8_t& type, uint8_t& xmParam) {
    uint8_t x = param >> 4, y = param & 0x0F;
    if (y == 0x0F && x != 0) {
        type = 0x0E; xmParam = 0xA0 | x;
    } else if (x == 0x0F && y != 0) {
        type = 0x0E; xmParam = 0xB0 | y;
    } else if (y == 0) {
        type = 0x0A; xmParam = x << 4;
    } else {
        type = 0x0A; xmParam = y;
    }
}

} // namespace

// Out-of-class definitions: std::min/std::max take these by reference
// (odr-use), which needs a definition in C++14.
// Without them it only linked when the optimiser folded the references away.
const int XMPlayer::WAVEFORM_SIZE;
const int XMPlayer::PERIOD_SCALE;
const int32_t XMPlayer::MIN_PERIOD;
const int32_t XMPlayer::MAX_PERIOD;

XMPlayer::XMPlayer() {
}

XMPlayer::~XMPlayer() {
    unloadModule();
}

bool XMPlayer::loadModule(const char* filename) {
    unloadModule();

    module = new XMModule();
    if (!module->load(filename)) {
        delete module;
        module = nullptr;
        return false;
    }

    format = module->getFormat();
    numChannels = module->getNumChannels();
    channels = new Channel[numChannels];
    channelMuted = new bool[numChannels];
    memset(channelMuted, 0, sizeof(bool) * numChannels);

    // Allocate waveform buffers
    channelWaveforms = new int16_t*[numChannels];
    for (int i = 0; i < numChannels; i++) {
        channelWaveforms[i] = new int16_t[WAVEFORM_SIZE];
        memset(channelWaveforms[i], 0, sizeof(int16_t) * WAVEFORM_SIZE);
    }
    samplesRendered = 0;

    reset();
    return true;
}

void XMPlayer::unloadModule() {
    delete module;
    module = nullptr;
    delete[] channels;
    channels = nullptr;
    delete[] channelMuted;
    channelMuted = nullptr;

    // Free waveform buffers
    if (channelWaveforms) {
        for (int i = 0; i < numChannels; i++) {
            delete[] channelWaveforms[i];
        }
        delete[] channelWaveforms;
        channelWaveforms = nullptr;
    }

    numChannels = 0;
}

void XMPlayer::reset() {
    if (!module) return;

    currentOrder = 0;
    resolveOrder();
    currentRow = 0;
    currentTick = 0;
    tempo = module->getDefaultTempo();
    bpm = module->getDefaultBPM();
    samplesPerTick = (mixerFrequency * 5) / (bpm * 2);
    sampleCount = 0;

    patternLoopJump = false;
    patternLoopJumpRow = 0;
    patternDelay = 0;
    patternDelayRepeat = false;
    globalVolume = 64;
    patternBreak = false;
    patternBreakRow = 0;
    positionJump = false;
    positionJumpOrder = 0;

    for (int i = 0; i < numChannels; i++) {
        channels[i] = Channel();
        channels[i].panning = module->getDefaultPanning(i);
        channels[i].finalPanning = channels[i].panning;
    }
}

// Settle currentOrder on a playable order and load its pattern: past the end
// wraps to the restart position; in S3M, 254 (+++) markers are skipped and
// 255 (---) ends the song (back to order 0), as in ST3
void XMPlayer::resolveOrder() {
    const int songLength = module->getSongLength();
    const uint8_t* orders = module->getPatternOrderTable();
    for (int guard = 0; guard <= 256; guard++) {
        if (currentOrder >= songLength) {
            currentOrder = module->getRestartPos();
            if (currentOrder >= songLength) currentOrder = 0;
        }
        if (format == ModuleFormat::S3M && orders[currentOrder] == 254) {
            currentOrder++;
            continue;
        }
        if (format == ModuleFormat::S3M && orders[currentOrder] == 255) {
            if (currentOrder == 0) break;   // nothing playable at all
            currentOrder = 0;
            continue;
        }
        break;
    }
    currentPattern = orders[currentOrder];
}

// Run one tick of the sequencer: the row's notes and effects on its first
// tick, then advance the tick/row/order position
void XMPlayer::stepTick() {
    if (firstTick()) {
        processRow();
    } else {
        processTick();
    }

    currentTick++;
    if (currentTick >= tempo && patternDelay > 0) {
        // EEx: hold the row for another tempo ticks without new notes
        currentTick = 0;
        patternDelay--;
        patternDelayRepeat = true;
    } else if (currentTick >= tempo && patternLoopJump) {
        patternDelayRepeat = false;
        // E6x loop back within the pattern; takes precedence over a
        // break/jump on the same row
        currentTick = 0;
        currentRow = patternLoopJumpRow;
        const Pattern* pattern = module->getPattern(currentPattern);
        if (!pattern || currentRow >= pattern->numRows) {
            currentRow = 0;  // stale loop row from a longer pattern
        }
        patternLoopJump = false;
        patternBreak = false;
        positionJump = false;
    } else if (currentTick >= tempo) {
        patternDelayRepeat = false;
        currentTick = 0;
        currentRow++;

        const Pattern* pattern = module->getPattern(currentPattern);
        if (!pattern || currentRow >= pattern->numRows || patternBreak || positionJump) {
            // Handle pattern navigation
            if (positionJump) {
                // Position jump: go to specified order
                currentOrder = positionJumpOrder;
                positionJump = false;
            } else {
                // Pattern break or normal pattern end: next order
                currentOrder++;
            }

            resolveOrder();
            currentRow = patternBreak ? patternBreakRow : 0;
            const Pattern* next = module->getPattern(currentPattern);
            if (!next || currentRow >= next->numRows) {
                currentRow = 0;  // Dxx past the end of the next pattern
            }
            patternBreak = false;
            // Per-channel loop state deliberately carries across
            // patterns (PT/FT2). Resetting the count here made a
            // Bxx/Dxx back into the same pattern restart an E6x loop
            // forever (black_queen.mod never left order 0).
        }
    }
}

// Move to a position by running the sequencer from the start without mixing,
// so tempo, volumes and effect memory are what they'd be when playing through.
// Notes already sounding at the position start from their beginning.
bool XMPlayer::seek(int order, int row) {
    if (!module || order < 0 || order >= module->getSongLength()) return false;
    // An S3M position on a +++ marker plays from the next order
    const uint8_t* orders = module->getPatternOrderTable();
    while (format == ModuleFormat::S3M && order < module->getSongLength() && orders[order] == 254) {
        order++;
        row = 0;
    }
    reset();
    // An S3M song split by 255 (---) markers is several songs: start from
    // the one the position is in, as a player started at an order would
    if (format == ModuleFormat::S3M) {
        for (int i = order - 1; i >= 0; i--) {
            if (orders[i] == 255) {
                currentOrder = i + 1;
                resolveOrder();
                break;
            }
        }
    }
    // Bounded: 256 orders of 256 rows at up to 32 ticks
    for (long ticks = 0; ticks < 256L * 256 * 32; ticks++) {
        if (currentOrder == order && currentRow == row && currentTick == 0 && !patternDelayRepeat)
            return true;
        stepTick();
    }
    reset();
    return false;
}

void XMPlayer::render(int16_t* buffer, int numSamples) {
    if (!module || !playing) {
        memset(buffer, 0, numSamples * 2 * sizeof(int16_t)); // Stereo
        return;
    }

    int samplesDone = 0;

    while (samplesDone < numSamples) {
        if (sampleCount <= 0) {
            stepTick();
            sampleCount = samplesPerTick;
        }

        int samplesToRender = std::min(sampleCount, numSamples - samplesDone);

        // Mix all channels
        for (int i = 0; i < samplesToRender; i++) {
            int32_t leftMix = 0;
            int32_t rightMix = 0;

            for (int ch = 0; ch < numChannels; ch++) {
                int32_t sample = mixChannel(ch, 1);

                // Store waveform data (all channels advance together)
                channelWaveforms[ch][samplesRendered & (WAVEFORM_SIZE - 1)] =
                    (int16_t)std::max(-32768, std::min(32767, sample));

                // Apply muting
                if (channelMuted[ch]) {
                    sample = 0;
                }

                // Apply panning
                int32_t left = (sample * (255 - channels[ch].finalPanning)) >> 8;
                int32_t right = (sample * channels[ch].finalPanning) >> 8;

                leftMix += left;
                rightMix += right;
            }

            // Scale down by number of channels to prevent clipping
            // Divide by numChannels and then multiply by 2 for good volume
            leftMix = (leftMix * 2 * globalVolume) / (numChannels * 64);
            rightMix = (rightMix * 2 * globalVolume) / (numChannels * 64);

            // Clamp and output
            leftMix = std::max(-32768, std::min(32767, leftMix));
            rightMix = std::max(-32768, std::min(32767, rightMix));

            buffer[(samplesDone + i) * 2] = (int16_t)leftMix;
            buffer[(samplesDone + i) * 2 + 1] = (int16_t)rightMix;
            samplesRendered++;
        }

        samplesDone += samplesToRender;
        sampleCount -= samplesToRender;
    }
}

void XMPlayer::processRow() {
    const Pattern* pattern = module->getPattern(currentPattern);
    if (!pattern) return;

    for (int i = 0; i < numChannels; i++) {
        Channel& ch = channels[i];
        // Envelopes advance every tick, including tick 0, before the row's
        // notes so a note triggered here starts at envelope position 0
        updateEnvelopes(i);
        ch.arpeggioPeriod = 0;
        ch.vibratoDelta = 0;
        ch.volumeDelta = 0;
        processNote(i, pattern->data[currentRow * numChannels + i]);
        updateAutoVibrato(ch);
        updateChannelOutput(ch);
    }
}

void XMPlayer::processTick() {
    // Process per-tick effects for all channels
    for (int i = 0; i < numChannels; i++) {
        Channel& ch = channels[i];
        updateEnvelopes(i);
        ch.arpeggioPeriod = 0;
        ch.vibratoDelta = 0;
        ch.volumeDelta = 0;
        if (ch.lastVolumeCmd >= 0x60) {
            processVolumeColumn(i, ch.lastVolumeCmd);
        }
        if (ch.lastEffectType > 0 || ch.lastEffectParam > 0) {
            processEffect(i, ch.lastEffectType, ch.lastEffectParam);
        }
        if (ch.lastEffect2Type > 0 || ch.lastEffect2Param > 0) {
            processEffect(i, ch.lastEffect2Type, ch.lastEffect2Param);
        }
        updateAutoVibrato(ch);
        updateChannelOutput(ch);
    }
}

void XMPlayer::processNote(int channel, const Note& note) {
    Channel& ch = channels[channel];

    // Resolve the row's effect to an XM effect with its parameter memory
    // applied (S3M effects are stored raw and translated here, because ST3's
    // shared memory decides e.g. whether D00 is a fine or a normal slide)
    Note n = note;
    uint8_t effect2Type = 0, effect2Param = 0;
    if (format == ModuleFormat::S3M) {
        translateS3MEffect(ch, n.effectType, n.effectParam, effect2Type, effect2Param);
    } else if (format == ModuleFormat::XM) {
        applyXMEffectMemory(ch, n.effectType, n.effectParam);
    }

    // EDx note delay: hold the note/instrument/volume column until tick x
    // (processEffect triggers it). A delay past the row's last tick drops it.
    ch.delayPending = false;
    ch.lastVolumeCmd = 0;
    ch.rowHasNote = (n.note >= 1 && n.note <= 96);
    ch.tonePortaActive = (n.effectType == 0x03 || n.effectType == 0x05 ||
                          effect2Type == 0x03 || n.volumeCmd >= 0xF0);
    if (n.effectType != 0x1D) {
        ch.tremorMute = false;
    }
    if (n.effectType == 0x0E && (n.effectParam >> 4) == 0xD &&
        (n.effectParam & 0x0F) > 0 &&
        (n.note > 0 || n.instrument > 0 || n.volumeCmd > 0)) {
        ch.delayedNote = n;
        ch.delayPending = true;
    } else {
        applyNote(channel, n);
    }

    // Process effect. The tick effect is always this row's effect: a row
    // without one must not keep running the previous row's (e.g. a stale
    // C00 or volume slide would silence the new note).
    ch.lastEffectType = n.effectType;
    ch.lastEffectParam = n.effectParam;
    ch.lastEffect2Type = effect2Type;
    ch.lastEffect2Param = effect2Param;
    if (n.effectType > 0 || n.effectParam > 0) {
        processEffect(channel, n.effectType, n.effectParam);
    }
    if (effect2Type > 0 || effect2Param > 0) {
        processEffect(channel, effect2Type, effect2Param);
    }
}

// FT2 effect memory: a zero parameter reuses the last one for that effect
void XMPlayer::applyXMEffectMemory(Channel& ch, uint8_t& type, uint8_t& param) {
    auto memory = [&param](uint8_t& mem) {
        if (param == 0) param = mem; else mem = param;
    };
    auto subMemory = [&param](uint8_t& mem) {   // low nibble of Exy/Xxy
        if ((param & 0x0F) == 0) param |= mem; else mem = param & 0x0F;
    };

    switch (type) {
        case 0x01: memory(ch.memPortaUp); break;
        case 0x02: memory(ch.memPortaDown); break;
        case 0x05:
        case 0x06:
        case 0x0A: memory(ch.memVolumeSlide); break;
        case 0x09: memory(ch.memSampleOffset); break;
        case 0x0E:
            switch (param >> 4) {
                case 0x1: subMemory(ch.memFinePortaUp); break;
                case 0x2: subMemory(ch.memFinePortaDown); break;
                case 0xA: subMemory(ch.memFineVolumeUp); break;
                case 0xB: subMemory(ch.memFineVolumeDown); break;
            }
            break;
        case 0x11: memory(ch.memGlobalVolumeSlide); break;
        case 0x19: memory(ch.memPanningSlide); break;
        case 0x1B:   // Rxy: each nibble remembered separately
            if ((param & 0xF0) == 0) param |= ch.memRetrig & 0xF0;
            if ((param & 0x0F) == 0) param |= ch.memRetrig & 0x0F;
            ch.memRetrig = param;
            break;
        case 0x1D: memory(ch.memTremor); break;
        case 0x21:
            if ((param >> 4) == 1) subMemory(ch.memExtraFinePortaUp);
            else if ((param >> 4) == 2) subMemory(ch.memExtraFinePortaDown);
            break;
    }
}

// S3M effect (command 1-26 = A-Z, raw parameter) -> XM effect(s)
void XMPlayer::translateS3MEffect(Channel& ch, uint8_t& type, uint8_t& param,
                                  uint8_t& type2, uint8_t& param2) {
    uint8_t cmd = type;
    type = 0;
    type2 = 0;
    param2 = 0;
    if (cmd == 0) {
        param = 0;
        return;
    }

    // ST3 shares one parameter memory between most effects
    switch (cmd) {
        case 4: case 5: case 6: case 9: case 10: case 11: case 12: case 17: case 18: case 19:
            if (param == 0) param = ch.memS3M; else ch.memS3M = param;
            break;
        case 15:   // O: own memory
            if (param == 0) param = ch.memSampleOffset; else ch.memSampleOffset = param;
            break;
    }
    ch.fineVibrato = (cmd == 21);

    uint8_t p = param;
    uint8_t x = p >> 4, y = p & 0x0F;
    param = 0;
    switch (cmd) {
        case 1:  // Axx set speed (any value; XM Fxx only reaches 31)
            if (p) { type = 0x40; param = p; }
            break;
        case 2:  // Bxx order jump
            type = 0x0B; param = p;
            break;
        case 3:  // Cxx pattern break (row in BCD, as in PT)
            type = 0x0D; param = p;
            break;
        case 4:  // Dxy volume slide
            s3mVolumeSlide(p, type, param);
            if (type == 0x0A && (p == 0x0F || p == 0xF0 || module->hasFastVolumeSlides())) {
                type = 0x41;   // slides on tick 0 too (see 0x41)
            }
            break;
        case 5:  // Exx portamento down: Exx, EFx fine, EEx extra fine
        case 6:  // Fxx portamento up
            if (p >= 0xF0) {
                type = 0x0E; param = (cmd == 5 ? 0x20 : 0x10) | y;
            } else if (p >= 0xE0) {
                type = 0x21; param = (cmd == 5 ? 0x20 : 0x10) | y;
            } else {
                type = (cmd == 5) ? 0x02 : 0x01; param = p;
            }
            break;
        case 7:  // Gxx tone portamento
            type = 0x03; param = p;
            break;
        case 8:  // Hxy vibrato
        case 21: // Uxy fine vibrato
            type = 0x04; param = p;
            break;
        case 9:  // Ixy tremor: on x ticks, off y ticks (0 counts as 1); XM Txy
                 // is on x+1, off y+1
            type = 0x1D;
            param = ((std::max<int>(x, 1) - 1) << 4) | (std::max<int>(y, 1) - 1);
            break;
        case 10: // Jxy arpeggio
            type = 0x00; param = p;
            break;
        case 11: // Kxy vibrato + volume slide
        case 12: // Lxy tone portamento + volume slide
        {
            uint8_t slideType, slideParam;
            s3mVolumeSlide(p, slideType, slideParam);
            bool fast = (p == 0x0F || p == 0xF0 || module->hasFastVolumeSlides());
            if (slideType == 0x0A && !fast) {
                type = (cmd == 11) ? 0x06 : 0x05; param = slideParam;
            } else {
                if (slideType == 0x0A) slideType = 0x41;
                // Fine or every-tick slide: continue vibrato/porta, slide as 2nd effect
                type = (cmd == 11) ? 0x04 : 0x03; param = 0;
                type2 = slideType; param2 = slideParam;
            }
            break;
        }
        case 15: // Oxx sample offset
            type = 0x09; param = p;
            break;
        case 17: // Qxy retrigger + volume change (same layout as XM Rxy)
            type = 0x1B; param = p;
            break;
        case 18: // Rxy tremolo
            type = 0x07; param = p;
            break;
        case 19: // Sxy
            switch (x) {
                case 0x2: type = 0x0E; param = 0x50 | y; break;   // finetune
                case 0x3: type = 0x0E; param = 0x40 | y; break;   // vibrato waveform
                case 0x4: type = 0x0E; param = 0x70 | y; break;   // tremolo waveform
                case 0x8: type = 0x08; param = y * 17; break;     // panning
                case 0xB: type = 0x0E; param = 0x60 | y; break;   // pattern loop
                case 0xC: type = 0x0E; param = 0xC0 | y; break;   // note cut
                case 0xD: type = 0x0E; param = 0xD0 | y; break;   // note delay
                case 0xE: type = 0x0E; param = 0xE0 | y; break;   // pattern delay
                case 0x1: type = 0x0E; param = 0x30 | y; break;   // glissando
                default: break;   // SAx stereo, SFx funk repeat
            }
            break;
        case 20: // Txx tempo (values below 0x20 are ignored by ST3)
            if (p >= 0x20) { type = 0x0F; param = p; }
            break;
        case 22: // Vxx global volume
            type = 0x10; param = std::min<int>(p, 64);
            break;
        case 24: // Xxx panning (0x00-0x80)
            if (p <= 0x80) { type = 0x08; param = std::min(255, p * 2); }
            break;
        default:
            break;
    }
}

// Note, instrument and volume column of a row (everything except the effect)
void XMPlayer::applyNote(int channel, const Note& note) {
    Channel& ch = channels[channel];

    // Process instrument
    if (note.instrument > 0) {
        ch.instrument = module->getInstrument(note.instrument);
    }

    // Check for tone portamento (effect 3xx/5xy or volume column Fx) - need to
    // set target but not trigger
    bool hasTonePortamento = (note.effectType == 0x03 || note.effectType == 0x05 ||
                              note.volumeCmd >= 0xF0);

    // Process note
    if (note.note == 97) {
        keyOff(ch);
    } else if (note.note >= 1 && note.note <= 96) {
        if (hasTonePortamento) {
            // Set target period but don't trigger; the target uses the sample
            // the note maps to
            const Sample* s = ch.sample;
            if (ch.instrument && ch.instrument->numSamples > 0) {
                uint8_t sampleIndex = ch.instrument->sampleMap[note.note - 1];
                if (sampleIndex < ch.instrument->numSamples) {
                    s = &ch.instrument->samples[sampleIndex];
                }
            }
            ch.targetPeriod = noteToPeriod(note.note, s, s ? s->finetune : 0, s ? s->c2spd : 8363);
        } else {
            triggerNote(channel, note.note, note.instrument);
        }
    }

    // An instrument number resets the volume to the sample's default (even
    // when it is 0, and even without a note); a note alone keeps the volume.
    // In XM it also resets the panning, envelopes and fadeout (FT2).
    if (note.instrument > 0 && note.note != 97 && ch.instrument && ch.instrument->numSamples > 0) {
        uint8_t n = (note.note >= 1 && note.note <= 96) ? note.note : ch.note;
        uint8_t sampleIndex = (n >= 1 && n <= 96) ? ch.instrument->sampleMap[n - 1] : 0;
        if (sampleIndex < ch.instrument->numSamples) {
            const Sample& s = ch.instrument->samples[sampleIndex];
            ch.volume = s.volume;
            if (format == ModuleFormat::XM) {
                ch.panning = s.panning;
                ch.volumeEnvelopePos = 0;
                ch.panningEnvelopePos = 0;
                ch.fadeoutVolume = 32768;
                ch.keyOn = true;
            }
        }
    }

    // Process volume column (slides/porta continue on later ticks via processTick)
    ch.lastVolumeCmd = note.volumeCmd;
    if (note.volumeCmd >= 0x10 && note.volumeCmd <= 0x50) {
        ch.volume = note.volumeCmd - 0x10;
    } else if (note.volumeCmd >= 0x60) {
        processVolumeColumn(channel, note.volumeCmd);
    }
}

void XMPlayer::setChannelPeriod(Channel& ch, int32_t period) {
    period = std::max(MIN_PERIOD, std::min(MAX_PERIOD, period));
    uint32_t freq = periodToFrequency(period);
    ch.sampleInc = ((uint64_t)freq << 16) / mixerFrequency;
}

void XMPlayer::triggerNote(int channel, uint8_t note, uint8_t instrumentNum) {
    Channel& ch = channels[channel];

    if (instrumentNum > 0) {
        ch.instrument = module->getInstrument(instrumentNum);
    }

    if (!ch.instrument || ch.instrument->numSamples == 0) {
        return;
    }

    // Get sample from instrument
    uint8_t sampleIndex = ch.instrument->sampleMap[note - 1];
    if (sampleIndex >= ch.instrument->numSamples) {
        return;
    }

    ch.note = note;
    ch.sample = &ch.instrument->samples[sampleIndex];
    ch.finetune = ch.sample->finetune;
    ch.c2spd = ch.sample->c2spd ? ch.sample->c2spd : 8363;
    ch.period = noteToPeriod(note, ch.sample, ch.finetune, ch.c2spd);
    ch.retrigCounter = 0;

    // Vibrato/tremolo restart with each note unless E4x/E7x bit 2 is set
    if (!(ch.vibratoWave & 0x04)) ch.vibratoPos = 0;
    if (!(ch.tremoloWave & 0x04)) ch.tremoloPos = 0;

    // Instrument autovibrato (FT2): sweep the depth in, or start at full depth
    const Instrument* ins = ch.instrument;
    ch.autoVibratoPos = 0;
    if (ins->vibratoSweep) {
        ch.autoVibratoAmp = 0;
        ch.autoVibratoSweep = (ins->vibratoDepth << 8) / ins->vibratoSweep;
    } else {
        ch.autoVibratoAmp = ins->vibratoDepth << 8;
        ch.autoVibratoSweep = 0;
    }

    retriggerNote(channel);
}

// Restart the current sample from the beginning, keeping pitch and volume
void XMPlayer::retriggerNote(int channel) {
    Channel& ch = channels[channel];
    if (!ch.sample) return;
    ch.samplePos = 0;
    ch.loopDirection = 1;
    ch.noteActive = true;
    ch.keyOn = true;
    ch.volumeEnvelopePos = 0;
    ch.panningEnvelopePos = 0;
    ch.fadeoutVolume = 32768;
}

// Key off: releases the envelope sustain and starts the fadeout. Without a
// volume envelope FT2 silences the note at once (S3M ^^^ note cut maps here too).
void XMPlayer::keyOff(Channel& ch) {
    ch.keyOn = false;
    if (!ch.instrument || !(ch.instrument->volumeType & 0x01)) {
        ch.volume = 0;
    }
}

void XMPlayer::slidePeriod(Channel& ch, int32_t delta) {
    if (ch.period <= 0) return;
    int32_t lo = MIN_PERIOD, hi = MAX_PERIOD;
    if (format == ModuleFormat::MOD) {
        // ProTracker clamps slides to its 3-octave range (B-3..C-1)
        lo = 113 * PERIOD_SCALE;
        hi = 856 * PERIOD_SCALE;
    }
    ch.period = std::max(lo, std::min(hi, ch.period + delta));
}

// Period of the note nearest to a period, on the channel's sample (glissando).
// Periods fall as notes rise, so binary-search notes 1-96.
int32_t XMPlayer::nearestNotePeriod(const Channel& ch, int32_t period) {
    int lo = 1, hi = 96;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (noteToPeriod(mid, ch.sample, ch.finetune, ch.c2spd) > period) lo = mid + 1;
        else hi = mid;
    }
    int32_t above = noteToPeriod(lo, ch.sample, ch.finetune, ch.c2spd);
    if (lo > 1) {
        int32_t below = noteToPeriod(lo - 1, ch.sample, ch.finetune, ch.c2spd);
        if (below - period < period - above) return below;
    }
    return above;
}

void XMPlayer::doTonePortamento(Channel& ch) {
    if (ch.targetPeriod <= 0 || ch.portamentoSpeed <= 0 || ch.period <= 0) return;
    if (ch.period < ch.targetPeriod) {
        ch.period = std::min(ch.period + ch.portamentoSpeed, ch.targetPeriod);
    } else if (ch.period > ch.targetPeriod) {
        ch.period = std::max(ch.period - ch.portamentoSpeed, ch.targetPeriod);
    }
}

// PT: delta = wave * depth >> 7 ProTracker periods; in FT2 units (x4) >> 5.
// S3M Uxy fine vibrato is a quarter of that.
void XMPlayer::doVibrato(Channel& ch) {
    int shift = ch.fineVibrato ? 7 : 5;
    ch.vibratoDelta = scaleWave(waveValue(ch.vibratoWave, ch.vibratoPos), ch.vibratoDepth, shift);
    ch.vibratoPos = (ch.vibratoPos + ch.vibratoSpeed) & 63;
}

void XMPlayer::doVolumeSlide(Channel& ch, uint8_t param) {
    if (firstTick()) return;
    int up = param >> 4, down = param & 0x0F;
    if (up > 0) {
        ch.volume = std::min(64, ch.volume + up);
    } else if (down > 0) {
        ch.volume = std::max(0, ch.volume - down);
    }
}

void XMPlayer::processEffect(int channel, uint8_t effectType, uint8_t effectParam) {
    Channel& ch = channels[channel];
    uint8_t x = effectParam >> 4;
    uint8_t y = effectParam & 0x0F;

    switch (effectType) {
        case 0x00: // Arpeggio: base, +x, +y semitones on successive ticks
            if (effectParam != 0 && ch.note > 0 && ch.sample) {
                int tick = currentTick % 3;
                int arpNote = (tick == 1) ? x : (tick == 2) ? y : 0;
                if (arpNote != 0) {
                    ch.arpeggioPeriod = noteToPeriod(ch.note + arpNote, ch.sample, ch.finetune, ch.c2spd);
                }
            }
            break;

        case 0x01: // Portamento up
            if (!firstTick()) slidePeriod(ch, -effectParam * PERIOD_SCALE);
            break;

        case 0x02: // Portamento down
            if (!firstTick()) slidePeriod(ch, effectParam * PERIOD_SCALE);
            break;

        case 0x03: // Tone portamento (a zero speed keeps the last one)
            if (firstTick()) {
                if (effectParam > 0) ch.portamentoSpeed = effectParam * PERIOD_SCALE;
            } else {
                doTonePortamento(ch);
            }
            break;

        case 0x04: // Vibrato (zero nibbles keep the last speed/depth)
            if (firstTick()) {
                if (x) ch.vibratoSpeed = x;
                if (y) ch.vibratoDepth = y;
            } else {
                doVibrato(ch);
            }
            break;

        case 0x05: // Tone portamento + volume slide
            if (!firstTick()) doTonePortamento(ch);
            doVolumeSlide(ch, effectParam);
            break;

        case 0x06: // Vibrato + volume slide
            if (!firstTick()) doVibrato(ch);
            doVolumeSlide(ch, effectParam);
            break;

        case 0x07: // Tremolo: PT volume delta = wave * depth >> 6
            if (firstTick()) {
                if (x) ch.tremoloSpeed = x;
                if (y) ch.tremoloDepth = y;
            } else {
                ch.volumeDelta = scaleWave(waveValue(ch.tremoloWave, ch.tremoloPos), ch.tremoloDepth, 6);
                ch.tremoloPos = (ch.tremoloPos + ch.tremoloSpeed) & 63;
            }
            break;

        case 0x08: // Set panning
            if (firstTick()) ch.panning = effectParam;
            break;

        case 0x09: // Sample offset (256-byte units; only with a note)
            if (firstTick() && effectParam > 0 && ch.rowHasNote) {
                ch.samplePos = (uint64_t)effectParam << (16 + 8);
            }
            break;

        case 0x0A: // Volume slide
            doVolumeSlide(ch, effectParam);
            break;

        case 0x0B: // Position jump
            if (firstTick()) {
                positionJump = true;
                positionJumpOrder = effectParam;
            }
            break;

        case 0x0C: // Set volume
            if (firstTick()) ch.volume = std::min(64, (int)effectParam);
            break;

        case 0x0D: // Pattern break (row in BCD)
            if (firstTick()) {
                patternBreak = true;
                patternBreakRow = x * 10 + y;
            }
            break;

        case 0x0E: // Extended effects
            switch (x) {
                case 0x1: // Fine portamento up
                    if (firstTick()) slidePeriod(ch, -y * PERIOD_SCALE);
                    break;

                case 0x2: // Fine portamento down
                    if (firstTick()) slidePeriod(ch, y * PERIOD_SCALE);
                    break;

                case 0x3: // Glissando control: tone portamento in semitones
                    if (firstTick()) ch.glissando = (y != 0);
                    break;

                case 0x4: // Vibrato waveform
                    if (firstTick()) ch.vibratoWave = y;
                    break;

                case 0x5: // Set finetune (re-pitches this row's note)
                    if (firstTick()) {
                        if (format == ModuleFormat::S3M) {
                            ch.c2spd = S3M_FINETUNE_C2SPD[y];
                        } else if (format == ModuleFormat::MOD) {
                            ch.finetune = (int8_t)(((y < 8) ? y : y - 16) * 16);
                        } else {
                            ch.finetune = (int8_t)((y - 8) * 16);
                        }
                        if (ch.note > 0 && ch.sample) {
                            ch.period = noteToPeriod(ch.note, ch.sample, ch.finetune, ch.c2spd);
                        }
                    }
                    break;

                case 0x6: // Pattern loop
                    // Per channel (as in PT/FT2); the jump happens at the end of the row
                    if (firstTick()) {
                        if (y == 0) {
                            ch.patternLoopRow = currentRow;
                        } else {
                            if (ch.patternLoopCount == 0) {
                                ch.patternLoopCount = y;
                            } else {
                                ch.patternLoopCount--;
                            }
                            if (ch.patternLoopCount > 0) {
                                patternLoopJump = true;
                                patternLoopJumpRow = ch.patternLoopRow;
                            }
                        }
                    }
                    break;

                case 0x7: // Tremolo waveform
                    if (firstTick()) ch.tremoloWave = y;
                    break;

                case 0x9: // Retrigger every y ticks (tick 0 only if the row has no note)
                    if (y > 0 && currentTick % y == 0 && (!firstTick() || !ch.rowHasNote)) {
                        retriggerNote(channel);
                    }
                    break;

                case 0xA: // Fine volume slide up
                    if (firstTick()) ch.volume = std::min(64, ch.volume + y);
                    break;

                case 0xB: // Fine volume slide down
                    if (firstTick()) ch.volume = std::max(0, ch.volume - y);
                    break;

                case 0xC: // Note cut
                    if (currentTick == y) ch.volume = 0;
                    break;

                case 0xD: // Note delay (note held by processNote)
                    if (ch.delayPending && currentTick == y) {
                        ch.delayPending = false;
                        applyNote(channel, ch.delayedNote);
                    }
                    break;

                case 0xE: // Pattern delay: repeat the row y more times
                    // (the first EEx on a row wins, as in PT)
                    if (firstTick() && patternDelay == 0) patternDelay = y;
                    break;
            }
            break;

        case 0x0F: // Set speed (< 32) or BPM
            if (firstTick() && effectParam > 0) {
                if (effectParam < 32) {
                    tempo = effectParam;
                } else {
                    bpm = effectParam;
                    samplesPerTick = (mixerFrequency * 5) / (bpm * 2);
                }
            }
            break;

        case 0x10: // Gxx: set global volume (XM)
            if (firstTick()) globalVolume = std::min(64, (int)effectParam);
            break;

        case 0x11: // Hxy: global volume slide (XM)
            if (!firstTick()) {
                if (x) {
                    globalVolume = std::min(64, globalVolume + x);
                } else {
                    globalVolume = std::max(0, globalVolume - y);
                }
            }
            break;

        case 0x14: // Kxx: key off at tick xx (XM)
            if (currentTick == effectParam) keyOff(ch);
            break;

        case 0x15: // Lxx: set envelope position (XM)
            if (firstTick()) {
                ch.volumeEnvelopePos = effectParam;
                ch.panningEnvelopePos = effectParam;
            }
            break;

        case 0x19: // Pxy: panning slide, x right / y left (XM)
            if (!firstTick()) {
                if (x) {
                    ch.panning = std::min(255, ch.panning + x);
                } else {
                    ch.panning = std::max(0, ch.panning - y);
                }
            }
            break;

        case 0x1B: // Rxy: retrigger every y ticks, changing volume by x (XM; S3M Q)
            if (y > 0 && (!firstTick() || !ch.rowHasNote)) {
                if (++ch.retrigCounter >= y) {
                    ch.retrigCounter = 0;
                    int v = ch.volume;
                    switch (x) {
                        case 0x1: v -= 1; break;
                        case 0x2: v -= 2; break;
                        case 0x3: v -= 4; break;
                        case 0x4: v -= 8; break;
                        case 0x5: v -= 16; break;
                        case 0x6: v = v * 2 / 3; break;
                        case 0x7: v /= 2; break;
                        case 0x9: v += 1; break;
                        case 0xA: v += 2; break;
                        case 0xB: v += 4; break;
                        case 0xC: v += 8; break;
                        case 0xD: v += 16; break;
                        case 0xE: v = v * 3 / 2; break;
                        case 0xF: v *= 2; break;
                    }
                    ch.volume = std::max(0, std::min(64, v));
                    retriggerNote(channel);
                }
            }
            break;

        case 0x1D: // Txy: tremor, on x+1 ticks then off y+1 ticks (XM; S3M I)
            if (!firstTick()) {
                int on = x + 1, off = y + 1;
                ch.tremorMute = (ch.tremorCounter % (on + off)) >= on;
                ch.tremorCounter++;
            }
            break;

        case 0x21: // X1y/X2y: extra fine portamento up/down (XM; S3M EEx/FEx)
            if (firstTick()) {
                if (x == 1) slidePeriod(ch, -y);
                else if (x == 2) slidePeriod(ch, y);
            }
            break;

        case 0x41: // Internal: S3M volume slide on every tick, tick 0 included
                   // (D0F/DF0 always; all slides with ST3.00 fast slides)
            if (x > 0) {
                ch.volume = std::min(64, ch.volume + x);
            } else {
                ch.volume = std::max(0, ch.volume - y);
            }
            break;

        case 0x40: // Internal: S3M Axx set speed (any value)
            if (firstTick() && effectParam > 0) tempo = effectParam;
            break;
    }
}

void XMPlayer::processVolumeColumn(int channel, uint8_t volumeCmd) {
    Channel& ch = channels[channel];
    uint8_t param = volumeCmd & 0x0F;

    switch (volumeCmd >> 4) {
        case 0x6: // Volume slide down
            if (!firstTick()) ch.volume = std::max(0, ch.volume - param);
            break;
        case 0x7: // Volume slide up
            if (!firstTick()) ch.volume = std::min(64, ch.volume + param);
            break;
        case 0x8: // Fine volume slide down (first tick only)
            if (firstTick()) ch.volume = std::max(0, ch.volume - param);
            break;
        case 0x9: // Fine volume slide up (first tick only)
            if (firstTick()) ch.volume = std::min(64, ch.volume + param);
            break;
        case 0xA: // Set vibrato speed
            if (firstTick() && param) ch.vibratoSpeed = param;
            break;
        case 0xB: // Vibrato with depth
            if (firstTick()) {
                if (param) ch.vibratoDepth = param;
            } else {
                doVibrato(ch);
            }
            break;
        case 0xC: // Set panning (0-15 -> 0-255)
            if (firstTick()) ch.panning = param * 17;
            break;
        case 0xD: // Panning slide left
            if (!firstTick()) ch.panning = std::max(0, ch.panning - param);
            break;
        case 0xE: // Panning slide right
            if (!firstTick()) ch.panning = std::min(255, ch.panning + param);
            break;
        case 0xF: // Tone portamento: Fx acts as 3xx with xx = x*16 (F0 keeps the speed)
            processEffect(channel, 0x03, param << 4);
            break;
    }
}

void XMPlayer::updateEnvelopes(int channel) {
    Channel& ch = channels[channel];
    const Instrument* ins = ch.instrument;
    if (!ins) return;

    if (ch.noteActive) {
        advanceEnvelope(ch.volumeEnvelopePos, ins->volumeEnvelope, ins->numVolumePoints,
                        ins->volumeType, ins->volumeSustainPoint,
                        ins->volumeLoopStartPoint, ins->volumeLoopEndPoint, ch.keyOn);
        advanceEnvelope(ch.panningEnvelopePos, ins->panningEnvelope, ins->numPanningPoints,
                        ins->panningType, ins->panningSustainPoint,
                        ins->panningLoopStartPoint, ins->panningLoopEndPoint, ch.keyOn);
    }

    // Handle fadeout when key is off (FT2 only fades with a volume envelope)
    if (!ch.keyOn && (ins->volumeType & 0x01) && ins->volumeFadeout > 0) {
        // Check for underflow before subtracting (fadeoutVolume is unsigned)
        if (ch.fadeoutVolume > ins->volumeFadeout) {
            ch.fadeoutVolume -= ins->volumeFadeout;
        } else {
            ch.fadeoutVolume = 0;
            ch.noteActive = false;
        }
    }
}

// FT2 instrument autovibrato: a period offset of up to +-depth, swept in
void XMPlayer::updateAutoVibrato(Channel& ch) {
    ch.autoVibratoDelta = 0;
    const Instrument* ins = ch.instrument;
    if (format != ModuleFormat::XM || !ins || ins->vibratoDepth == 0 || !ch.noteActive) {
        return;
    }
    const int depth = std::min<int>(ins->vibratoDepth, 15);   // XM range; files carry junk
    if (ch.autoVibratoSweep && ch.keyOn) {
        ch.autoVibratoAmp += ch.autoVibratoSweep;
        if ((ch.autoVibratoAmp >> 8) > depth) {
            ch.autoVibratoAmp = depth << 8;
            ch.autoVibratoSweep = 0;
        }
    }
    ch.autoVibratoAmp = std::min<int>(ch.autoVibratoAmp, depth << 8);
    ch.autoVibratoPos += ins->vibratoRate;
    ch.autoVibratoDelta = (autoVibratoWave(ins->vibratoType, ch.autoVibratoPos) *
                           (int32_t)ch.autoVibratoAmp) >> (6 + 8);
}

// Combine the channel's base pitch/volume/panning with this tick's effect
// offsets and envelopes into what the mixer plays
void XMPlayer::updateChannelOutput(Channel& ch) {
    if (ch.sample && ch.period > 0) {
        int32_t period = ch.arpeggioPeriod ? ch.arpeggioPeriod : ch.period;
        if (ch.glissando && ch.tonePortaActive && !ch.arpeggioPeriod) {
            period = nearestNotePeriod(ch, period);
        }
        setChannelPeriod(ch, period + ch.vibratoDelta + ch.autoVibratoDelta);
    }

    ch.finalVolume = ch.tremorMute ? 0 : std::max(0, std::min(64, ch.volume + ch.volumeDelta));

    // Panning envelope (0-64, 32 = centre) swings around the channel panning
    // as far as the nearer edge allows (FT2)
    int pan = ch.panning;
    const Instrument* ins = ch.instrument;
    if (ins && (ins->panningType & 0x01) && ins->numPanningPoints > 0) {
        int env = getEnvelopeValue(ins, true, ch.panningEnvelopePos);
        pan += ((env - 32) * (128 - std::abs(pan - 128))) / 32;
        pan = std::max(0, std::min(255, pan));
    }
    ch.finalPanning = pan;
}

int16_t XMPlayer::getEnvelopeValue(const Instrument* inst, bool isPanning, uint16_t pos) {
    if (!inst) return isPanning ? 32 : 64;

    const uint16_t* envelope = isPanning ? inst->panningEnvelope : inst->volumeEnvelope;
    int numPoints = std::min<int>(isPanning ? inst->numPanningPoints : inst->numVolumePoints, 24);
    uint8_t type = isPanning ? inst->panningType : inst->volumeType;

    // Check if envelope is enabled
    if (!(type & 0x01) || numPoints == 0) {
        return isPanning ? 32 : 64; // Default center panning or full volume
    }

    // Find the envelope segment for the current position
    for (int i = 0; i < numPoints - 1; i++) {
        int32_t x1 = envelope[i * 2];
        int32_t y1 = envelope[i * 2 + 1];
        int32_t x2 = envelope[(i + 1) * 2];
        int32_t y2 = envelope[(i + 1) * 2 + 1];

        if (pos >= x1 && pos <= x2) {
            // Interpolate between the two points
            if (x2 == x1) {
                return y1;
            }
            return y1 + ((y2 - y1) * (pos - x1)) / (x2 - x1);
        }
    }

    // If past the last point, return the last point's Y value
    return envelope[(numPoints - 1) * 2 + 1];
}

int32_t XMPlayer::mixChannel(int channel, int numSamples) {
    Channel& ch = channels[channel];

    // A silent channel still plays on (ST3, FT2 and PT all keep the sample
    // running at volume 0): a voice gated by volume slides must come back at
    // the place in the sample it would have reached
    if (!ch.sample || !ch.noteActive) {
        return 0;
    }

    // Loop clamped to the sample data; an empty loop plays as a one-shot
    const uint32_t loopStart = ch.sample->loopStart;
    const uint32_t loopEnd = std::min(loopStart + ch.sample->loopLength, ch.sample->length);
    const bool looping = ch.sample->hasLoop() && loopStart < loopEnd;

    if (ch.samplePos >= ((uint64_t)ch.sample->length << 16)) {
        if (looping) {
            ch.samplePos = (uint64_t)ch.sample->loopStart << 16;
        } else {
            ch.noteActive = false;
            return 0;
        }
    }

    uint32_t pos = (uint32_t)(ch.samplePos >> 16);
    assert(pos < ch.sample->length);
    int32_t sample = ch.sample->data[pos];
    if (interpolation) {
        // Linear interpolation toward the next sample the loop would play:
        // forward loops wrap to the loop start, ping-pong loops turn back
        // (hold), one-shots hold their last sample
        uint32_t next = pos + 1;
        if (looping && next >= loopEnd) {
            next = ch.sample->isPingPong() ? pos : loopStart;
        } else if (next >= ch.sample->length) {
            next = pos;
        }
        assert(next < ch.sample->length);
        int32_t frac = (int32_t)(ch.samplePos & 0xFFFF);
        sample += (int32_t)(((int64_t)(ch.sample->data[next] - sample) * frac) >> 16);
    }

    // Apply volume envelope if enabled
    if (ch.instrument && (ch.instrument->volumeType & 0x01)) {
        int16_t envVol = getEnvelopeValue(ch.instrument, false, ch.volumeEnvelopePos);
        sample = (sample * envVol) >> 6; // Envelope is 0-64
    }

    // Apply fadeout (to avoid overflow when combined with volume)
    if (ch.instrument) {
        sample = (sample * (int64_t)ch.fadeoutVolume) >> 15;
    }

    // Apply channel volume
    sample = (sample * ch.finalVolume) >> 6;

    // Handle looping first, then advance position
    if (looping) {
        uint64_t loopStartFixed = (uint64_t)loopStart << 16;
        uint64_t loopEndFixed = (uint64_t)loopEnd << 16;

        if (ch.sample->isPingPong()) {
            // Ping-pong loop: advance with direction, handling boundaries
            if (ch.loopDirection > 0) {
                ch.samplePos += ch.sampleInc;
                // Check if we've gone past the end
                if (ch.samplePos >= loopEndFixed) {
                    // Reverse direction and reflect back from the end
                    ch.loopDirection = -1;
                    uint64_t overshoot = ch.samplePos - loopEndFixed;
                    ch.samplePos = loopEndFixed - overshoot;
                    // Clamp to loop start in case of large overshoot
                    if (ch.samplePos < loopStartFixed) {
                        ch.samplePos = loopStartFixed;
                    }
                }
            } else {
                // Going backwards - check for underflow before subtracting
                if (ch.samplePos > ch.sampleInc) {
                    ch.samplePos -= ch.sampleInc;
                    // Check if we've gone before the start
                    if (ch.samplePos < loopStartFixed) {
                        // Reverse direction and reflect back from the start
                        ch.loopDirection = 1;
                        uint64_t undershoot = loopStartFixed - ch.samplePos;
                        ch.samplePos = loopStartFixed + undershoot;
                        // Clamp to loop end in case of large undershoot
                        if (ch.samplePos >= loopEndFixed) {
                            ch.samplePos = loopEndFixed - (1 << 16);
                        }
                    }
                } else {
                    // Would underflow - reverse direction at loop start
                    ch.loopDirection = 1;
                    ch.samplePos = loopStartFixed;
                }
            }
        } else {
            // Normal forward loop
            ch.samplePos += ch.sampleInc;
            if (ch.samplePos >= loopEndFixed) {
                // Wrap back to loop start
                uint64_t loopSize = loopEndFixed - loopStartFixed;
                if (loopSize > 0) {
                    ch.samplePos = loopStartFixed + ((ch.samplePos - loopStartFixed) % loopSize);
                } else {
                    ch.samplePos = loopStartFixed;
                }
            }
        }
    } else {
        // No loop - just advance forward
        ch.samplePos += ch.sampleInc;
    }

    return sample;
}

// Period for a note (1-96, XM numbering: C-4 = 49) on a sample. FT2 units:
// linear periods are 7680 - 64 * note index; Amiga periods are ProTracker
// periods * 4, so C-4 is 1712 and plays at the sample's C-2 speed (c2spd:
// 8363 Hz for MOD/XM, per sample for S3M). Finetune is in 1/128 semitones.
int32_t XMPlayer::noteToPeriod(int note, const Sample* sample, int8_t finetune, uint32_t c2spd) {
    if (!module) return 0;

    int noteIndex = note - 1 + (sample ? sample->relativeNote : 0);
    noteIndex = std::max(0, std::min(119, noteIndex));

    double period;
    if (c2spd == 0) c2spd = 8363;
    if (module->isLinearFreqTable()) {
        period = 7680 - noteIndex * 64 - finetune / 2;
    } else if (format == ModuleFormat::S3M) {
        // ST3 (integer, like st3play): ((table * 16) >> octave) * 8363 / c2spd.
        // Shifting the x16 value keeps precision; table >> octave first was
        // up to ~1.3% sharp from octave 5 up.
        uint32_t base = (uint32_t)(S3M_PERIODS[noteIndex % 12] * 16) >> (noteIndex / 12);
        period = (double)((base * 8363u) / c2spd);
    } else if (format == ModuleFormat::MOD && noteIndex >= 36 && noteIndex < 72) {
        // ProTracker's (hand-rounded) table, finetune applied on top
        period = MOD_PERIODS[noteIndex - 36] * PERIOD_SCALE *
                 pow(2.0, -finetune / (128.0 * 12.0));
    } else {
        period = 27392.0 * pow(2.0, -(noteIndex + finetune / 128.0) / 12.0) * 8363.0 / c2spd;
    }
    return std::max(MIN_PERIOD, std::min(MAX_PERIOD, (int32_t)lround(period)));
}

uint32_t XMPlayer::periodToFrequency(int32_t period) {
    if (period <= 0) return 0;

    if (module && module->isLinearFreqTable()) {
        // FT2 linear: period 4608 is C-4 at 8363 Hz, 768 units per octave
        return (uint32_t)(8363.0 * pow(2.0, (4608.0 - period) / 768.0));
    } else {
        // Amiga: period 1712 (ProTracker 428 * 4) plays at 8363 Hz
        return (uint32_t)((8363ull * 1712) / period);
    }
}

const Channel* XMPlayer::getChannel(int index) const {
    if (index < 0 || index >= numChannels) return nullptr;
    return &channels[index];
}

int XMPlayer::getNumChannels() const {
    return numChannels;
}

const int16_t* XMPlayer::getChannelWaveform(int channel) const {
    if (channel < 0 || channel >= numChannels) return nullptr;
    return channelWaveforms[channel];
}

void XMPlayer::setChannelMuted(int channel, bool muted) {
    if (channel >= 0 && channel < numChannels) {
        channelMuted[channel] = muted;
    }
}

bool XMPlayer::isChannelMuted(int channel) const {
    if (channel < 0 || channel >= numChannels) return false;
    return channelMuted[channel];
}

} // namespace xm
