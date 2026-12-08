#include "xmplayer.h"
#include "font.h"
#include <SDL.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>

// Window dimensions
const int WINDOW_WIDTH = 1280;
const int WINDOW_HEIGHT = 900;
const int INFO_HEIGHT = 60;
const int PATTERN_HEIGHT = 400;
const int CHANNEL_VIS_HEIGHT = WINDOW_HEIGHT - INFO_HEIGHT - PATTERN_HEIGHT;

// Audio settings
const int AUDIO_FREQUENCY = 44100;
const int AUDIO_SAMPLES = 2048;

// Global player instance
xm::XMPlayer* g_player = nullptr;
SDL_mutex* g_audioMutex = nullptr;
BitmapFont* g_font = nullptr;

// UI state
int g_channelScrollOffset = 0;

// Audio timing for the scopes (written by the audio callback under g_audioMutex)
Uint64 g_callbackTime = 0;
uint64_t g_renderedAtCallback = 0;

// Scope window: output samples shown per channel (~11.6 ms at 44.1 kHz)
const int SCOPE_SAMPLES = 512;

// VU meters: peak of each channel's scope window, falling back with a
// time-based release so it decays the same at any frame rate
const double VU_HALF_LIFE_SECONDS = 0.1;
const int MAX_VU_CHANNELS = 64;
float g_vuLevel[MAX_VU_CHANNELS] = {};
Uint64 g_lastVuTime = 0;

// Convert note number to string (e.g., "C-4", "D#5")
void noteToString(uint8_t note, char* buf) {
    if (note == 0) {
        strcpy(buf, "---");
    } else if (note == 97) {
        strcpy(buf, "OFF");
    } else {
        const char* noteNames[] = {"C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-"};
        int noteNum = (note - 1) % 12;
        int octave = (note - 1) / 12;
        snprintf(buf, 4, "%s%d", noteNames[noteNum], octave);
    }
}

// Effect column in the format's own notation, always 3 characters:
// MOD hex digit (C10), XM FT2 letter 0-9/A-Z (T12, X21), S3M command letter
// (D0F, SB1); S3M patterns store the raw command 1-26 (see s3mmodule.cpp)
void effectToString(xm::ModuleFormat format, uint8_t type, uint8_t param, char* buf) {
    if (format == xm::ModuleFormat::S3M) {
        if (type == 0) {
            strcpy(buf, "...");
        } else {
            snprintf(buf, 4, "%c%02X", 'A' + type - 1, param);
        }
        return;
    }
    char letter = (type < 10) ? '0' + type : (type < 36) ? 'A' + type - 10 : '?';
    snprintf(buf, 4, "%c%02X", letter, param);
}

// Volume column, 2 characters. S3M: its 0-64 volume in decimal (stored as
// 0x10 + vol). XM: FT2 notation - set volume as hex 00-40, otherwise a symbol
// and a digit: -x/+x slide, Dx/Ux fine slide down/up, Sx vibrato speed,
// Vx vibrato, Px panning, Lx/Rx panning slide, Mx tone porta (FT2 draws
// arrows for D/U/L/R, which the 5x7 font doesn't have). MOD has no volume
// column.
void volumeToString(xm::ModuleFormat format, uint8_t volumeCmd, char* buf) {
    if (volumeCmd >= 0x10 && volumeCmd <= 0x50) {
        if (format == xm::ModuleFormat::S3M) {
            snprintf(buf, 3, "%02d", volumeCmd - 0x10);
        } else {
            snprintf(buf, 3, "%02X", volumeCmd - 0x10);
        }
        return;
    }
    static const char symbols[16] = {
        '.', '?', '?', '?', '?', '?', '-', '+', 'D', 'U', 'S', 'V', 'P', 'L', 'R', 'M'
    };
    if (volumeCmd < 0x60 || format != xm::ModuleFormat::XM) {
        strcpy(buf, "..");
        return;
    }
    snprintf(buf, 3, "%c%X", symbols[volumeCmd >> 4], volumeCmd & 0x0F);
}

// Draw pattern view in classic tracker style
void drawPatternView(SDL_Renderer* renderer, int y) {
    if (!g_player || !g_font) return;

    const xm::XMModule* module = g_player->getModule();
    if (!module) return;

    const int currentPattern = g_player->getCurrentPattern();
    const int currentRow = g_player->getCurrentRow();
    const xm::Pattern* pattern = module->getPattern(currentPattern);
    if (!pattern) return;

    const int numChannels = g_player->getNumChannels();

    // Pattern view background
    SDL_SetRenderDrawColor(renderer, 15, 20, 30, 255);
    SDL_Rect patternRect = {0, y, WINDOW_WIDTH, PATTERN_HEIGHT};
    SDL_RenderFillRect(renderer, &patternRect);

    // Calculate visible rows (centered on current row)
    const int VISIBLE_ROWS = 17; // Odd number for symmetric view
    const int HALF_ROWS = VISIBLE_ROWS / 2;
    const int startRow = currentRow - HALF_ROWS;
    const int endRow = currentRow + HALF_ROWS + 1;

    // Row height and channel width
    const int ROW_HEIGHT = 20;
    const int HEADER_HEIGHT = 30;
    const int ROW_NUM_WIDTH = 40;

    // Calculate channel width and visible channels
    const int CHANNEL_WIDTH = 100; // Fixed width per channel
    const int availableWidth = WINDOW_WIDTH - ROW_NUM_WIDTH - 10;
    const int maxVisibleChannels = availableWidth / CHANNEL_WIDTH;

    // Clamp scroll offset
    const int maxScroll = (numChannels > maxVisibleChannels) ? (numChannels - maxVisibleChannels) : 0;
    if (g_channelScrollOffset > maxScroll) g_channelScrollOffset = maxScroll;
    if (g_channelScrollOffset < 0) g_channelScrollOffset = 0;

    const int startChannel = g_channelScrollOffset;
    const int endChannel = std::min(numChannels, startChannel + maxVisibleChannels);

    // Draw header row
    g_font->drawText(renderer, "ROW", 5, y + 5, 150, 180, 220);
    for (int ch = startChannel; ch < endChannel; ch++) {
        char header[16];
        const bool muted = g_player->isChannelMuted(ch);
        snprintf(header, sizeof(header), "%sCH%02d", muted ? "M" : "", ch + 1);
        const int x = ROW_NUM_WIDTH + (ch - startChannel) * CHANNEL_WIDTH + 5;
        const uint8_t r = muted ? 100 : 120;
        const uint8_t g = muted ? 100 : 160;
        const uint8_t b = muted ? 100 : 200;
        g_font->drawText(renderer, header, x, y + 5, r, g, b);
    }

    // Draw scroll indicators if needed
    if (startChannel > 0) {
        g_font->drawText(renderer, "<", ROW_NUM_WIDTH - 10, y + 5, 255, 200, 100);
    }
    if (endChannel < numChannels) {
        g_font->drawText(renderer, ">", WINDOW_WIDTH - 15, y + 5, 255, 200, 100);
    }

    // Draw separator line
    SDL_SetRenderDrawColor(renderer, 60, 80, 100, 255);
    SDL_RenderDrawLine(renderer, 0, y + HEADER_HEIGHT - 2, WINDOW_WIDTH, y + HEADER_HEIGHT - 2);

    // Draw pattern rows
    int drawY = y + HEADER_HEIGHT;
    for (int row = startRow; row < endRow && row < pattern->numRows; row++) {
        if (row < 0) {
            drawY += ROW_HEIGHT;
            continue;
        }

        const bool isCurrentRow = (row == currentRow);

        // Highlight current row
        if (isCurrentRow) {
            SDL_SetRenderDrawColor(renderer, 40, 60, 80, 255);
            SDL_Rect highlightRect = {0, drawY, WINDOW_WIDTH, ROW_HEIGHT};
            SDL_RenderFillRect(renderer, &highlightRect);
        }

        // Draw row number
        char rowNum[8];
        snprintf(rowNum, sizeof(rowNum), "%02d", row);
        const uint8_t rowColor = isCurrentRow ? 255 : 150;
        g_font->drawText(renderer, rowNum, 8, drawY + 6, rowColor, rowColor, rowColor);

        // Draw note data for visible channels only
        for (int ch = startChannel; ch < endChannel; ch++) {
            const xm::Note& note = pattern->data[row * numChannels + ch];
            const int x = ROW_NUM_WIDTH + (ch - startChannel) * CHANNEL_WIDTH + 5;

            char noteStr[32];
            char noteName[4];
            char volumeStr[3];
            char effectStr[4];
            noteToString(note.note, noteName);
            if (note.note == 97 && module->getFormat() == xm::ModuleFormat::S3M) {
                strcpy(noteName, "^^^");   // ST3 note cut
            }
            volumeToString(module->getFormat(), note.volumeCmd, volumeStr);
            effectToString(module->getFormat(), note.effectType, note.effectParam, effectStr);

            // Format: "C-4 01 40 C01" (Note Inst Vol Effect)
            snprintf(noteStr, sizeof(noteStr), "%s %02X %s %s",
                     noteName,
                     note.instrument,
                     volumeStr,
                     effectStr);

            // Color based on content and mute state
            uint8_t r, g, b;
            const bool muted = g_player->isChannelMuted(ch);

            if (muted) {
                r = 80; g = 80; b = 80; // Darker for muted
            } else if (note.note > 0) {
                r = 200; g = 255; b = 200; // Green for notes
            } else if (note.instrument > 0 || note.effectType > 0) {
                r = 220; g = 220; b = 255; // Blue for commands
            } else {
                r = 100; g = 100; b = 100; // Gray for empty
            }

            if (isCurrentRow) {
                r = (r * 3 + 255) / 4;
                g = (g * 3 + 255) / 4;
                b = (b * 3 + 255) / 4;
            }

            g_font->drawText(renderer, noteStr, x, drawY + 6, r, g, b);
        }

        drawY += ROW_HEIGHT;
        if (drawY > y + PATTERN_HEIGHT - ROW_HEIGHT) break;
    }
}

// Audio callback
void audioCallback(void* userdata, Uint8* stream, int len) {
    if (!g_player || !g_audioMutex) {
        memset(stream, 0, len);
        return;
    }

    SDL_LockMutex(g_audioMutex);
    g_player->render((int16_t*)stream, len / 4); // Stereo 16-bit
    // Remember when this block was handed over, so the scopes can follow the
    // sample actually being heard between callbacks
    g_callbackTime = SDL_GetPerformanceCounter();
    g_renderedAtCallback = g_player->getSamplesRendered();
    SDL_UnlockMutex(g_audioMutex);
}

// Output sample being heard now: the block rendered at the last callback
// starts playing then, so advance through it with wall-clock time. Capped at
// what's been rendered (so paused scopes freeze).
int64_t currentPlaybackSample() {
    double elapsed = (double)(SDL_GetPerformanceCounter() - g_callbackTime) /
                     (double)SDL_GetPerformanceFrequency();
    int64_t pos = (int64_t)g_renderedAtCallback - AUDIO_SAMPLES +
                  (int64_t)(elapsed * AUDIO_FREQUENCY);
    return std::min(pos, (int64_t)g_renderedAtCallback);
}

// Draw waveform and VU visualization for all channels
void drawVisualization(SDL_Renderer* renderer) {
    if (!g_player || !g_font) return;

    SDL_LockMutex(g_audioMutex);

    const int numChannels = g_player->getNumChannels();
    const xm::XMModule* module = g_player->getModule();

    // Clear screen
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);

    // Draw info bar at top
    SDL_SetRenderDrawColor(renderer, 20, 30, 40, 255);
    const SDL_Rect infoRect = {0, 0, WINDOW_WIDTH, INFO_HEIGHT};
    SDL_RenderFillRect(renderer, &infoRect);

    // Draw module info using bitmap font
    if (module) {
        char text[256];
        snprintf(text, sizeof(text), "Module: '%s'   Order: %3d/%3d  Pattern: %3d  Row: %3d  Channels: %2d  Tempo: %d  BPM: %3d",
                 module->getModuleName(),
                 g_player->getCurrentOrder(),
                 module->getSongLength() - 1,
                 g_player->getCurrentPattern(),
                 g_player->getCurrentRow(),
                 numChannels,
                 g_player->getTempo(),
                 g_player->getBpm());
        g_font->drawText(renderer, text, 10, 10, 150, 200, 255);

        g_font->drawText(renderer, g_player->getInterpolation() ?
            "SPACE = Play/Pause | LEFT/RIGHT = Scroll | 1-9/0 = Mute | M = Mute All | U = Unmute All | I = Interpolation (on) | ESC=Quit" :
            "SPACE = Play/Pause | LEFT/RIGHT = Scroll | 1-9/0 = Mute | M = Mute All | U = Unmute All | I = Interpolation (off) | ESC=Quit",
            10, 35, 100, 140, 180);
    }

    SDL_UnlockMutex(g_audioMutex);

    // Draw pattern view
    drawPatternView(renderer, INFO_HEIGHT);

    SDL_LockMutex(g_audioMutex);

    // Scopes show the samples ending at what's being heard right now
    const int64_t scopeEnd = currentPlaybackSample();

    // VU release since the last frame
    const Uint64 now = SDL_GetPerformanceCounter();
    const double frameSeconds = g_lastVuTime ?
        (double)(now - g_lastVuTime) / (double)SDL_GetPerformanceFrequency() : 0.0;
    g_lastVuTime = now;
    const float vuRelease = (float)pow(0.5, frameSeconds / VU_HALF_LIFE_SECONDS);

    // Calculate grid layout for channels
    const int cols = (int)ceil(sqrt((double)numChannels));
    const int rows = (numChannels + cols - 1) / cols;

    const int cellWidth = WINDOW_WIDTH / cols;
    const int cellHeight = CHANNEL_VIS_HEIGHT / rows;

    // Base Y position for channel visualization (after info + pattern)
    const int baseY = INFO_HEIGHT + PATTERN_HEIGHT;

    // Draw each channel in a grid cell
    for (int ch = 0; ch < numChannels; ch++) {
        const xm::Channel* channel = g_player->getChannel(ch);
        if (!channel) continue;

        const int col = ch % cols;
        const int row = ch / cols;
        const int x = col * cellWidth;
        const int y = baseY + row * cellHeight;

        // Cell background
        SDL_SetRenderDrawColor(renderer, 10, 10, 20, 255);
        const SDL_Rect cellRect = {x + 2, y + 2, cellWidth - 4, cellHeight - 4};
        SDL_RenderFillRect(renderer, &cellRect);

        // Channel label
        char chLabel[16];
        snprintf(chLabel, sizeof(chLabel), "CH%d", ch + 1);
        g_font->drawText(renderer, chLabel, x + 5, y + 5, 100, 150, 200);

        // Waveform area
        const int waveformHeight = cellHeight - 40;
        const int waveformWidth = cellWidth - 10;
        const int waveformX = x + 5;
        const int waveformY = y + 20;

        // Draw waveform
        const int16_t* waveform = g_player->getChannelWaveform(ch);
        const int waveformSize = g_player->getWaveformSize();

        if (waveform) {
            // Center line
            SDL_SetRenderDrawColor(renderer, 40, 40, 50, 255);
            SDL_RenderDrawLine(renderer, waveformX, waveformY + waveformHeight/2,
                             waveformX + waveformWidth, waveformY + waveformHeight/2);

            // Waveform
            const bool muted = g_player->isChannelMuted(ch);
            if (muted) {
                // darker for muted
                SDL_SetRenderDrawColor(renderer, 0, 100, 127, 255);
            }
            else {
                SDL_SetRenderDrawColor(renderer, 0, 200, 255, 255);
            }
            // The SCOPE_SAMPLES ending at the sample being heard, oldest
            // first, one point per pixel column
            const int64_t end = scopeEnd;
            auto sampleAt = [&](int64_t n) -> int {
                return (n < 0) ? 0 : waveform[n & (waveformSize - 1)];
            };
            int prevY = 0;
            for (int px = 0; px < waveformWidth; px++) {
                const int64_t n = end - SCOPE_SAMPLES + ((int64_t)px * SCOPE_SAMPLES) / waveformWidth;
                const int py = waveformY + waveformHeight/2 - (sampleAt(n) * waveformHeight) / (2 * 32768);
                if (px > 0) {
                    SDL_RenderDrawLine(renderer, waveformX + px - 1, prevY, waveformX + px, py);
                }
                prevY = py;
            }
        }

        // VU meter at bottom of cell
        // Peak over the same window the scope shows (0 when muted)
        int peak = 0;
        if (waveform && !g_player->isChannelMuted(ch)) {
            for (int64_t n = std::max<int64_t>(0, scopeEnd - SCOPE_SAMPLES); n < scopeEnd; n++) {
                peak = std::max(peak, std::abs((int)waveform[n & (waveformSize - 1)]));
            }
        }
        float vu = 0.0f;
        if (ch < MAX_VU_CHANNELS) {
            g_vuLevel[ch] = std::max(peak / 32768.0f, g_vuLevel[ch] * vuRelease);
            vu = std::min(1.0f, g_vuLevel[ch]);
        }
        const int vuWidth = (int)(vu * (cellWidth - 20));

        // VU bar background
        SDL_SetRenderDrawColor(renderer, 30, 30, 40, 255);
        const SDL_Rect vuBgRect = {x + 10, y + cellHeight - 15, cellWidth - 20, 8};
        SDL_RenderFillRect(renderer, &vuBgRect);

        // VU bar with gradient
        if (vuWidth > 0) {
            for (int i = 0; i < vuWidth; i++) {
                const float t = 1.0f - (float)i / (cellWidth - 20);
                Uint8 r, g, b;

                if (t > 0.7f) {
                    r = 0; g = 255; b = 0;
                } else if (t > 0.3f) {
                    const float blend = (t - 0.3f) / 0.4f;
                    r = (Uint8)(255 * (1.0f - blend));
                    g = 255; b = 0;
                } else {
                    const float blend = t / 0.3f;
                    r = 255;
                    g = (Uint8)(255 * blend);
                    b = 0;
                }

                SDL_SetRenderDrawColor(renderer, r, g, b, 255);
                const SDL_Rect vuPixel = {x + 10 + i, y + cellHeight - 15, 1, 8};
                SDL_RenderFillRect(renderer, &vuPixel);
            }
        }

        // Active indicator
        if (channel->noteActive) {
            SDL_SetRenderDrawColor(renderer, 255, 255, 0, 255);
            const SDL_Rect activeRect = {x + cellWidth - 15, y + 5, 8, 8};
            SDL_RenderFillRect(renderer, &activeRect);
        }
    }

    SDL_UnlockMutex(g_audioMutex);
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        printf("Usage: %s <module.mod|.s3m|.xm>\n", argv[0]);
        return 1;
    }

    // Initialize SDL
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) < 0) {
        printf("SDL could not initialize! SDL_Error: %s\n", SDL_GetError());
        return 1;
    }

    // Create window
    SDL_Window* window = SDL_CreateWindow(
        "ClaudeMod",
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        WINDOW_WIDTH,
        WINDOW_HEIGHT,
        SDL_WINDOW_SHOWN
    );

    if (!window) {
        printf("Window could not be created! SDL_Error: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    // Create renderer
    SDL_Renderer* renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
    if (!renderer) {
        printf("Renderer could not be created! SDL_Error: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    // Create mutex for audio synchronization
    g_audioMutex = SDL_CreateMutex();
    if (!g_audioMutex) {
        printf("Could not create mutex! SDL_Error: %s\n", SDL_GetError());
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    // Create font
    g_font = new BitmapFont();

    // Initialize XM player
    g_player = new xm::XMPlayer();
    g_player->setMixerFrequency(AUDIO_FREQUENCY);

    // Load module
    printf("Loading module: %s\n", argv[1]);
    if (!g_player->loadModule(argv[1])) {
        printf("Failed to load module!\n");
        delete g_player;
        delete g_font;
        SDL_DestroyMutex(g_audioMutex);
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    const xm::XMModule* module = g_player->getModule();
    printf("Module: %s\n", module->getModuleName());
    printf("Channels: %d\n", module->getNumChannels());
    printf("Patterns: %d\n", module->getNumPatterns());
    printf("Song length: %d\n", module->getSongLength());
    printf("\n");

    // Setup audio
    SDL_AudioSpec audioSpec;
    audioSpec.freq = AUDIO_FREQUENCY;
    audioSpec.format = AUDIO_S16SYS;
    audioSpec.channels = 2;
    audioSpec.samples = AUDIO_SAMPLES;
    audioSpec.callback = audioCallback;
    audioSpec.userdata = nullptr;

    SDL_AudioDeviceID audioDevice = SDL_OpenAudioDevice(
        nullptr, 0, &audioSpec, nullptr, 0
    );

    if (audioDevice == 0) {
        printf("Failed to open audio device! SDL_Error: %s\n", SDL_GetError());
        delete g_player;
        delete g_font;
        SDL_DestroyMutex(g_audioMutex);
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    // Start playback
    g_player->play();
    SDL_PauseAudioDevice(audioDevice, 0);

    // Main loop
    bool quit = false;
    SDL_Event e;
    const int FPS = 60;
    const int FRAME_DELAY = 1000 / FPS;

    while (!quit) {
        Uint32 frameStart = SDL_GetTicks();

        // Handle events
        while (SDL_PollEvent(&e) != 0) {
            if (e.type == SDL_QUIT) {
                quit = true;
            } else if (e.type == SDL_KEYDOWN) {
                switch (e.key.keysym.sym) {
                    case SDLK_ESCAPE:
                        quit = true;
                        break;
                    case SDLK_SPACE:
                        if (g_player->isPlaying()) {
                            g_player->pause();
                            SDL_PauseAudioDevice(audioDevice, 1);
                        } else {
                            g_player->play();
                            SDL_PauseAudioDevice(audioDevice, 0);
                        }
                        break;
                    case SDLK_LEFT:
                        g_channelScrollOffset--;
                        if (g_channelScrollOffset < 0) g_channelScrollOffset = 0;
                        break;
                    case SDLK_RIGHT:
                        g_channelScrollOffset++;
                        break;
                    case SDLK_m:
                        SDL_LockMutex(g_audioMutex);
                        for (int ch = 0; ch < g_player->getNumChannels(); ++ch) {
                            g_player->setChannelMuted(ch, true);
                        }
                        SDL_UnlockMutex(g_audioMutex);
                        break;
                    case SDLK_u:
                        SDL_LockMutex(g_audioMutex);
                        for (int ch = 0; ch < g_player->getNumChannels(); ++ch) {
                            g_player->setChannelMuted(ch, false);
                        }
                        SDL_UnlockMutex(g_audioMutex);
                        break;
                    case SDLK_i:
                        SDL_LockMutex(g_audioMutex);
                        g_player->setInterpolation(!g_player->getInterpolation());
                        SDL_UnlockMutex(g_audioMutex);
                        break;
                    case SDLK_0 ... SDLK_9: {
                        const int ch = (e.key.keysym.sym == SDLK_0) ? 9 : (e.key.keysym.sym - SDLK_1);
                        if (ch < g_player->getNumChannels()) {
                            SDL_LockMutex(g_audioMutex);
                            const bool wasMuted = g_player->isChannelMuted(ch);
                            g_player->setChannelMuted(ch, !wasMuted);
                            SDL_UnlockMutex(g_audioMutex);
                        }
                        break;
                    }
                }
            }
        }

        // Draw visualization
        drawVisualization(renderer);
        SDL_RenderPresent(renderer);

        // Frame rate limiting
        Uint32 frameTime = SDL_GetTicks() - frameStart;
        if (frameTime < FRAME_DELAY) {
            SDL_Delay(FRAME_DELAY - frameTime);
        }
    }

    // Cleanup
    SDL_CloseAudioDevice(audioDevice);
    delete g_player;
    delete g_font;
    g_player = nullptr;
    SDL_DestroyMutex(g_audioMutex);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();

    return 0;
}
