// Switch drawing: SDL2 renderer at 1280x720, text with the bundled Noto Sans (the
// console's shared font comes from firmware, which an emulator may not have), and the
// same Pokemon box icons as the 3DS app (romfs:/pkm/<species>.png, egg.png).
#pragma once

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>

#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>

namespace sw
{
    inline constexpr int SCREEN_W = 1280;
    inline constexpr int SCREEN_H = 720;

    struct Color
    {
        uint8_t r = 0, g = 0, b = 0, a = 255;
    };

    constexpr Color rgb(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) { return {r, g, b, a}; }

    // The 3DS app's colors (source/ui/db_gfx.hpp), so both apps look like one product.
    namespace col
    {
        inline constexpr Color BG        = rgb(0x33, 0x33, 0x33);
        inline constexpr Color PANEL     = rgb(0x2A, 0x2C, 0x3A);
        inline constexpr Color TRAY      = rgb(0x26, 0x28, 0x36);
        inline constexpr Color CELL      = rgb(0x38, 0x3B, 0x4E);
        inline constexpr Color CELL_FULL = rgb(0x4A, 0x5A, 0x7A);
        inline constexpr Color CELL_BAD  = rgb(0x8A, 0x2E, 0x2E);
        inline constexpr Color CELL_HOVER = rgb(0x5E, 0x72, 0x9A);
        inline constexpr Color BANK_HDR  = rgb(0x7A, 0x3F, 0xA8);
        inline constexpr Color CURSOR    = rgb(0xFF, 0xD2, 0x3F);
        inline constexpr Color HOLD      = rgb(0x7A, 0xE0, 0x8E);
        inline constexpr Color TEXT      = rgb(0xF2, 0xF2, 0xF5);
        inline constexpr Color DIM       = rgb(0x9A, 0x9C, 0xAD);
        inline constexpr Color SHINY     = rgb(0xFF, 0xC4, 0x3D);
        inline constexpr Color WARN      = rgb(0xFF, 0x7A, 0x6B);
        inline constexpr Color GOOD      = rgb(0x7A, 0xE0, 0x8E);
        inline constexpr Color SELECT    = rgb(0x4F, 0xC3, 0xF7);
        inline constexpr Color OVERLAY   = rgb(0x00, 0x00, 0x00, 0xB0);
        inline constexpr Color SHADOW    = rgb(0x00, 0x00, 0x00, 0x60);
        inline constexpr Color GEN[10]   = {
            rgb(0x9B, 0x6B, 0xD6), // 0: bank
            rgb(0xE0, 0x5A, 0x5A), // Gen 1 red
            rgb(0xD9, 0xA9, 0x3A), // Gen 2 gold
            rgb(0x4F, 0xB3, 0x6B), // Gen 3 green
            rgb(0x4F, 0x8F, 0xD9), // Gen 4 blue
            rgb(0x8A, 0x8F, 0xA0), // Gen 5 gray
            rgb(0x3F, 0xB8, 0xB0), // Gen 6 teal
            rgb(0xE9, 0x87, 0x3A), // Gen 7 orange
            rgb(0xC0, 0x4F, 0x8A), // Gen 8 magenta (PK8)
            rgb(0xD6, 0x4A, 0x3E), // Gen 9 scarlet (PK9)
        };
    }

    enum class Align
    {
        Left,
        Center,
        Right,
    };

    class Gfx
    {
    public:
        bool init(std::string& err);
        void fini(); // safe to call more than once

        void begin();
        void end(); // presents, then frees text/icons not drawn for a while

        void rect(int x, int y, int w, int h, Color c);
        void frame(int x, int y, int w, int h, int t, Color c);
        // Draws text with its top-left (or top-center / top-right) at x, y. `size` is the
        // font's pixel size. maxW > 0 squeezes the text horizontally to fit. Returns the
        // drawn width.
        int text(int x, int y, int size, Color c, const std::string& s, Align a = Align::Left,
            int maxW = 0, bool bold = false);
        [[nodiscard]] int textWidth(int size, const std::string& s, bool bold = false);
        // A Pokemon icon (64x56 source) scaled into w x h. Missing icons draw nothing.
        void icon(int key, int x, int y, int w, int h, uint8_t alpha = 255);

    private:
        struct Tex
        {
            SDL_Texture* tex = nullptr;
            int w = 0, h = 0;
            uint64_t lastUsed = 0;
        };
        TTF_Font* font(int size, bool bold);
        Tex* textTex(int size, Color c, const std::string& s, bool bold);
        void evict();

        SDL_Window* window     = nullptr;
        SDL_Renderer* renderer = nullptr;
        std::map<std::pair<int, bool>, TTF_Font*> fonts;
        std::unordered_map<std::string, Tex> texts;
        std::unordered_map<int, Tex> icons; // missing files are cached as tex == nullptr
        uint64_t frameNo = 0;
        bool sdlUp = false, ttfUp = false, imgUp = false;
    };
}
