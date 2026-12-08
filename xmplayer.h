#pragma once

#include "xmmodule.h"
#include <cstdint>

namespace xm {

// Channel state during playback
struct Channel {
    const Sample* sample = nullptr;
    const Instrument* instrument = nullptr;
    uint64_t samplePos = 0;         // Current position in sample (fixed point 16.16; 64-bit
                                    // so samples over 65535 frames don't overflow)
    uint32_t sampleInc = 0;         // Sample increment per tick (fixed point 16.16)
    int16_t volume = 64;            // Current volume (0-64)
    int16_t panning = 128;          // Current panning (0-255)
    uint8_t note = 0;               // Current note
    int32_t period = 0;             // Current period (FT2 units: linear, or Amiga * 4)
    int32_t targetPeriod = 0;       // Target period for portamento
    int8_t finetune = 0;            // From the sample; E5x/S2x override it
    uint32_t c2spd = 8363;          // From the sample (S3M); S2x overrides it

    // Per-tick output, recomputed every tick by updateChannelOutput()
    int32_t arpeggioPeriod = 0;     // Arpeggio replaces the base period (0 = none)
    int32_t vibratoDelta = 0;       // Vibrato period offset for this tick
    int32_t autoVibratoDelta = 0;   // Instrument autovibrato period offset
    int16_t volumeDelta = 0;        // Tremolo volume offset for this tick
    bool tremorMute = false;        // Txy/Ixy off phase
    int16_t finalVolume = 0;        // Volume used by the mixer (0-64)
    int16_t finalPanning = 128;     // Panning used by the mixer (0-255)

    // Effects state
    uint8_t vibratoPos = 0;         // 0-63
    uint8_t tremoloPos = 0;         // 0-63
    uint8_t vibratoSpeed = 0;
    uint8_t vibratoDepth = 0;
    uint8_t tremoloSpeed = 0;
    uint8_t tremoloDepth = 0;
    uint8_t vibratoWave = 0;        // E4x: bits 0-1 waveform, bit 2 = don't reset on note
    uint8_t tremoloWave = 0;        // E7x
    bool fineVibrato = false;       // S3M Uxy: vibrato at 1/4 depth
    bool glissando = false;         // E3x/S1x: tone portamento in semitone steps
    bool tonePortaActive = false;   // this row's effect is a tone portamento
    int32_t portamentoSpeed = 0;
    uint8_t tremorCounter = 0;
    uint8_t retrigCounter = 0;
    uint8_t lastEffectType = 0;
    uint8_t lastEffectParam = 0;
    uint8_t lastEffect2Type = 0;    // second effect from an S3M K/L with a fine volume slide
    uint8_t lastEffect2Param = 0;
    uint8_t lastVolumeCmd = 0;      // this row's volume column, re-run on ticks

    // Effect parameter memory (XM: per effect; S3M: one shared memory for
    // D/E/F/I/J/K/L/Q/R/S as in ST3). MOD effects have no memory.
    uint8_t memPortaUp = 0;
    uint8_t memPortaDown = 0;
    uint8_t memVolumeSlide = 0;
    uint8_t memFinePortaUp = 0;
    uint8_t memFinePortaDown = 0;
    uint8_t memFineVolumeUp = 0;
    uint8_t memFineVolumeDown = 0;
    uint8_t memExtraFinePortaUp = 0;
    uint8_t memExtraFinePortaDown = 0;
    uint8_t memGlobalVolumeSlide = 0;
    uint8_t memPanningSlide = 0;
    uint8_t memRetrig = 0;
    uint8_t memTremor = 0;
    uint8_t memSampleOffset = 0;
    uint8_t memS3M = 0;

    // EDx note delay: row data waiting to be applied on tick x
    Note delayedNote;
    bool delayPending = false;
    bool rowHasNote = false;        // E9x retriggers on tick 0 only without a note

    // E6x pattern loop (per channel; persists across patterns like PT/FT2)
    int patternLoopRow = 0;
    int patternLoopCount = 0;

    // Envelope state
    uint16_t volumeEnvelopePos = 0;
    uint16_t panningEnvelopePos = 0;
    uint32_t fadeoutVolume = 32768;   // FT2 fadeout volume (32768 = full)
    bool keyOn = false;
    bool noteActive = false;

    // Instrument autovibrato (FT2)
    uint8_t autoVibratoPos = 0;
    uint16_t autoVibratoAmp = 0;    // depth << 8 once the sweep has finished
    uint16_t autoVibratoSweep = 0;

    // Loop direction for ping-pong samples
    int8_t loopDirection = 1;
};

class XMPlayer {
public:
    XMPlayer();
    ~XMPlayer();

    bool loadModule(const char* filename);
    void unloadModule();

    void reset();
    void setMixerFrequency(int freq) { mixerFrequency = freq; }

    // Linear interpolation between sample points (on by default, as in
    // st3play/ft2play); off plays samples nearest-neighbour like the Amiga
    void setInterpolation(bool on) { interpolation = on; }
    bool getInterpolation() const { return interpolation; }

    // Render audio samples
    void render(int16_t* buffer, int numSamples);

    // Playback control
    void play() { playing = true; }
    void stop() { playing = false; reset(); }

    // Jump to an order (index into the order list) and row, with the song
    // state of having played up to there (from the start, or in an S3M from
    // the last --- marker before it). False if the song never gets there.
    bool seek(int order, int row);
    void pause() { playing = false; }
    bool isPlaying() const { return playing; }

    // Module info
    const XMModule* getModule() const { return module; }
    int getCurrentPattern() const { return currentPattern; }
    int getCurrentRow() const { return currentRow; }
    int getCurrentOrder() const { return currentOrder; }
    int getCurrentTick() const { return currentTick; }
    int getTempo() const { return tempo; }
    int getBpm() const { return bpm; }

    // Channel info for visualization
    const Channel* getChannel(int index) const;
    int getNumChannels() const;
    const int16_t* getChannelWaveform(int channel) const;
    // Per-channel history of the last WAVEFORM_SIZE output samples: sample n
    // (counting from load) is at index n & (WAVEFORM_SIZE - 1)
    int getWaveformSize() const { return WAVEFORM_SIZE; }
    uint64_t getSamplesRendered() const { return samplesRendered; }

    // Channel muting
    void setChannelMuted(int channel, bool muted);
    bool isChannelMuted(int channel) const;

private:
    XMModule* module = nullptr;
    Channel* channels = nullptr;
    int numChannels = 0;
    ModuleFormat format = ModuleFormat::XM;

    int mixerFrequency = 44100;
    bool playing = false;

    // Playback state
    int currentOrder = 0;
    int currentPattern = 0;
    int currentRow = 0;
    int currentTick = 0;
    int tempo = 6;                  // Ticks per row
    int bpm = 125;                  // Beats per minute
    int samplesPerTick = 0;
    int sampleCount = 0;

    // Pattern loop/jump state
    bool patternLoopJump = false;   // an E6x asked to loop back at row end
    int patternLoopJumpRow = 0;
    int patternDelay = 0;           // EEx rows still to repeat
    bool patternDelayRepeat = false;// playing a repeat of a delayed row

    // Tick 0 of a row, but not of an EEx repeat (those run as ordinary ticks)
    bool firstTick() const { return currentTick == 0 && !patternDelayRepeat; }
    bool patternBreak = false;
    int patternBreakRow = 0;
    bool positionJump = false;
    int positionJumpOrder = 0;

    int globalVolume = 64;          // Gxx/Hxy (0-64)
    bool interpolation = true;

    // Channel muting
    bool* channelMuted = nullptr;

    // Waveform visualization (circular buffer per channel)
    static const int WAVEFORM_SIZE = 8192;  // power of 2; > audio buffer + scope window
    int16_t** channelWaveforms = nullptr;  // [channel][sample]
    uint64_t samplesRendered = 0;          // output samples rendered since load

    // Effect speeds are in FT2 period units: linear periods are 64 per
    // semitone and Amiga periods are ProTracker periods * 4, so a normal
    // portamento step is 4 units and an extra-fine one is 1.
    static const int PERIOD_SCALE = 4;
    static const int32_t MIN_PERIOD = 1;
    static const int32_t MAX_PERIOD = 32000;

    void resolveOrder();
    void stepTick();
    void processRow();
    void processTick();
    void processNote(int channel, const Note& note);
    void processEffect(int channel, uint8_t effectType, uint8_t effectParam);
    void processVolumeColumn(int channel, uint8_t volumeCmd);
    void applyNote(int channel, const Note& note);

    void applyXMEffectMemory(Channel& ch, uint8_t& effectType, uint8_t& effectParam);
    void translateS3MEffect(Channel& ch, uint8_t& effectType, uint8_t& effectParam,
                            uint8_t& effect2Type, uint8_t& effect2Param);

    void triggerNote(int channel, uint8_t note, uint8_t instrument);
    void retriggerNote(int channel);
    void keyOff(Channel& ch);
    void doVibrato(Channel& ch);
    void doTonePortamento(Channel& ch);
    void doVolumeSlide(Channel& ch, uint8_t param);
    void slidePeriod(Channel& ch, int32_t delta);
    int32_t nearestNotePeriod(const Channel& ch, int32_t period);
    void updateEnvelopes(int channel);
    void updateAutoVibrato(Channel& ch);
    void updateChannelOutput(Channel& ch);
    int16_t getEnvelopeValue(const Instrument* inst, bool isPanning, uint16_t pos);

    int32_t mixChannel(int channel, int numSamples);

    int32_t noteToPeriod(int note, const Sample* sample, int8_t finetune, uint32_t c2spd);
    uint32_t periodToFrequency(int32_t period);
    void setChannelPeriod(Channel& ch, int32_t period);
};

} // namespace xm
