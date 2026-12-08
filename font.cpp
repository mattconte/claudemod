#include "font.h"
#include "font5x7.h"
#include <cstring>
#include <vector>

BitmapFont::BitmapFont() : atlas(nullptr), atlasRenderer(nullptr) {
}

BitmapFont::~BitmapFont() {
    if (atlas) {
        SDL_DestroyTexture(atlas);
    }
}

// The glyphs, white on transparent, ATLAS_COLUMNS to a row in character order
bool BitmapFont::makeAtlas(SDL_Renderer* renderer) {
    if (atlas) {
        SDL_DestroyTexture(atlas);
        atlas = nullptr;
    }
    atlasRenderer = renderer;

    const int rows = (FONT5X7_COUNT + ATLAS_COLUMNS - 1) / ATLAS_COLUMNS;
    const int width = ATLAS_COLUMNS * CHAR_WIDTH;
    const int height = rows * CHAR_HEIGHT;
    std::vector<uint32_t> pixels(width * height, 0x00000000);

    for (int i = 0; i < FONT5X7_COUNT; i++) {
        const unsigned char* glyph = font5x7_glyph(static_cast<char>(FONT5X7_FIRST + i));
        const int x0 = (i % ATLAS_COLUMNS) * CHAR_WIDTH;
        const int y0 = (i / ATLAS_COLUMNS) * CHAR_HEIGHT;
        for (int row = 0; row < CHAR_HEIGHT; row++) {
            for (int col = 0; col < CHAR_WIDTH; col++) {
                if (glyph[row] & (1 << (CHAR_WIDTH - 1 - col))) {
                    pixels[(y0 + row) * width + x0 + col] = 0xFFFFFFFF;
                }
            }
        }
    }

    atlas = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC,
                              width, height);
    if (!atlas) {
        return false;
    }
    SDL_UpdateTexture(atlas, nullptr, pixels.data(), width * sizeof(uint32_t));
    SDL_SetTextureBlendMode(atlas, SDL_BLENDMODE_BLEND);
    return true;
}

void BitmapFont::drawText(SDL_Renderer* renderer, const char* text, int x, int y, uint8_t r, uint8_t g, uint8_t b) {
    if ((!atlas || renderer != atlasRenderer) && !makeAtlas(renderer)) {
        return;
    }
    SDL_SetTextureColorMod(atlas, r, g, b);

    int cursorX = x;
    for (int i = 0; text[i] != '\0'; i++) {
        const int index = static_cast<unsigned char>(text[i]) - FONT5X7_FIRST;
        if (index >= 0 && index < FONT5X7_COUNT) {
            SDL_Rect src = {(index % ATLAS_COLUMNS) * CHAR_WIDTH, (index / ATLAS_COLUMNS) * CHAR_HEIGHT,
                            CHAR_WIDTH, CHAR_HEIGHT};
            SDL_Rect dst = {cursorX, y, CHAR_WIDTH, CHAR_HEIGHT};
            SDL_RenderCopy(renderer, atlas, &src, &dst);
        }
        cursorX += CHAR_WIDTH + CHAR_SPACING;
    }
}

int BitmapFont::getTextWidth(const char* text) const {
    int len = strlen(text);
    if (len == 0) return 0;
    return len * (CHAR_WIDTH + CHAR_SPACING) - CHAR_SPACING;
}
