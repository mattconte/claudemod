#pragma once

#include <SDL.h>
#include <cstdint>

// Text in the 5x7 bitmap font (base/Font5x7.h), drawn from a glyph atlas
// texture made on first use. Delete it before its renderer.
class BitmapFont {
public:
    BitmapFont();
    ~BitmapFont();

    BitmapFont(const BitmapFont&) = delete;
    BitmapFont& operator=(const BitmapFont&) = delete;

    // Render text at given position
    void drawText(SDL_Renderer* renderer, const char* text, int x, int y, uint8_t r, uint8_t g, uint8_t b);

    // Get text dimensions
    int getTextWidth(const char* text) const;
    int getTextHeight() const { return CHAR_HEIGHT; }

private:
    static const int CHAR_WIDTH = 5;
    static const int CHAR_HEIGHT = 7;
    static const int CHAR_SPACING = 1;
    static const int ATLAS_COLUMNS = 16;

    bool makeAtlas(SDL_Renderer* renderer);

    SDL_Texture* atlas;
    SDL_Renderer* atlasRenderer;   // the renderer atlas belongs to
};
