#include "sw_gfx.hpp"

#include "core/db_summary.hpp"

#include <SDL2/SDL_image.h>

#include <vector>

namespace sw
{
    namespace
    {
        constexpr const char* FONT_REGULAR = "romfs:/font/NotoSans-Regular.ttf";
        constexpr const char* FONT_BOLD    = "romfs:/font/NotoSans-Bold.ttf";
        // Text and icons not drawn for this many frames (~4 s) are freed.
        constexpr uint64_t EVICT_AFTER = 240;
    }

    bool Gfx::init(std::string& err)
    {
        if (SDL_Init(SDL_INIT_VIDEO) != 0)
        {
            err = std::string("SDL: ") + SDL_GetError();
            return false;
        }
        sdlUp = true;
        if (TTF_Init() != 0)
        {
            err = std::string("SDL_ttf: ") + TTF_GetError();
            return false;
        }
        ttfUp = true;
        if ((IMG_Init(IMG_INIT_PNG) & IMG_INIT_PNG) == 0)
        {
            err = std::string("SDL_image: ") + IMG_GetError();
            return false;
        }
        imgUp  = true;
        window = SDL_CreateWindow("Devious Bank", SDL_WINDOWPOS_CENTERED,
            SDL_WINDOWPOS_CENTERED, SCREEN_W, SCREEN_H, SDL_WINDOW_SHOWN);
        if (!window)
        {
            err = std::string("window: ") + SDL_GetError();
            return false;
        }
        renderer = SDL_CreateRenderer(
            window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        if (!renderer)
        {
            err = std::string("renderer: ") + SDL_GetError();
            return false;
        }
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
        if (!font(22, false))
        {
            err = std::string("font missing: ") + FONT_REGULAR;
            return false;
        }
        return true;
    }

    void Gfx::fini()
    {
        for (auto& [k, t] : texts)
        {
            if (t.tex) SDL_DestroyTexture(t.tex);
        }
        texts.clear();
        for (auto& [k, t] : icons)
        {
            if (t.tex) SDL_DestroyTexture(t.tex);
        }
        icons.clear();
        for (auto& [k, f] : fonts)
        {
            if (f) TTF_CloseFont(f);
        }
        fonts.clear();
        if (renderer)
        {
            SDL_DestroyRenderer(renderer);
            renderer = nullptr;
        }
        if (window)
        {
            SDL_DestroyWindow(window);
            window = nullptr;
        }
        if (imgUp)
        {
            IMG_Quit();
            imgUp = false;
        }
        if (ttfUp)
        {
            TTF_Quit();
            ttfUp = false;
        }
        if (sdlUp)
        {
            SDL_Quit();
            sdlUp = false;
        }
    }

    void Gfx::begin()
    {
        frameNo++;
        SDL_SetRenderDrawColor(renderer, col::BG.r, col::BG.g, col::BG.b, 255);
        SDL_RenderClear(renderer);
    }

    void Gfx::end()
    {
        SDL_RenderPresent(renderer);
        if (frameNo % 60 == 0)
        {
            evict();
        }
    }

    void Gfx::rect(int x, int y, int w, int h, Color c)
    {
        SDL_SetRenderDrawColor(renderer, c.r, c.g, c.b, c.a);
        SDL_Rect r{x, y, w, h};
        SDL_RenderFillRect(renderer, &r);
    }

    void Gfx::frame(int x, int y, int w, int h, int t, Color c)
    {
        rect(x, y, w, t, c);
        rect(x, y + h - t, w, t, c);
        rect(x, y + t, t, h - 2 * t, c);
        rect(x + w - t, y + t, t, h - 2 * t, c);
    }

    TTF_Font* Gfx::font(int size, bool bold)
    {
        auto key = std::make_pair(size, bold);
        auto it  = fonts.find(key);
        if (it != fonts.end())
        {
            return it->second;
        }
        TTF_Font* f = TTF_OpenFont(bold ? FONT_BOLD : FONT_REGULAR, size);
        if (!f && bold)
        {
            f = TTF_OpenFont(FONT_REGULAR, size);
        }
        fonts[key] = f;
        return f;
    }

    Gfx::Tex* Gfx::textTex(int size, Color c, const std::string& s, bool bold)
    {
        std::string key = std::to_string(size) + (bold ? "b" : "r") + std::to_string(c.r) + "," +
                          std::to_string(c.g) + "," + std::to_string(c.b) + "," +
                          std::to_string(c.a) + "|" + s;
        auto it = texts.find(key);
        if (it != texts.end())
        {
            it->second.lastUsed = frameNo;
            return &it->second;
        }
        TTF_Font* f = font(size, bold);
        if (!f)
        {
            return nullptr;
        }
        SDL_Surface* surf = TTF_RenderUTF8_Blended(f, s.c_str(), SDL_Color{c.r, c.g, c.b, c.a});
        if (!surf)
        {
            return nullptr;
        }
        Tex t;
        t.tex      = SDL_CreateTextureFromSurface(renderer, surf);
        t.w        = surf->w;
        t.h        = surf->h;
        t.lastUsed = frameNo;
        SDL_FreeSurface(surf);
        if (!t.tex)
        {
            return nullptr;
        }
        return &(texts[key] = t);
    }

    int Gfx::text(int x, int y, int size, Color c, const std::string& s, Align a, int maxW,
        bool bold)
    {
        if (s.empty())
        {
            return 0;
        }
        Tex* t = textTex(size, c, s, bold);
        if (!t)
        {
            return 0;
        }
        int w = t->w;
        if (maxW > 0 && w > maxW)
        {
            w = maxW;
        }
        int dx = x;
        if (a == Align::Center) dx = x - w / 2;
        if (a == Align::Right) dx = x - w;
        SDL_Rect dst{dx, y, w, t->h};
        SDL_RenderCopy(renderer, t->tex, nullptr, &dst);
        return w;
    }

    int Gfx::textWidth(int size, const std::string& s, bool bold)
    {
        TTF_Font* f = font(size, bold);
        int w = 0, h = 0;
        if (!f || s.empty() || TTF_SizeUTF8(f, s.c_str(), &w, &h) != 0)
        {
            return 0;
        }
        return w;
    }

    void Gfx::icon(int key, int x, int y, int w, int h, uint8_t alpha)
    {
        if (key == db::ui::ICON_NONE)
        {
            return;
        }
        auto it = icons.find(key);
        if (it == icons.end())
        {
            const std::string path = key == db::ui::ICON_EGG
                                         ? std::string("romfs:/pkm/egg.png")
                                         : "romfs:/pkm/" + std::to_string(key) + ".png";
            Tex t;
            if (SDL_Surface* surf = IMG_Load(path.c_str()))
            {
                t.tex = SDL_CreateTextureFromSurface(renderer, surf);
                t.w   = surf->w;
                t.h   = surf->h;
                SDL_FreeSurface(surf);
            }
            it = icons.emplace(key, t).first;
        }
        it->second.lastUsed = frameNo;
        if (!it->second.tex)
        {
            return;
        }
        SDL_SetTextureAlphaMod(it->second.tex, alpha);
        SDL_Rect dst{x, y, w, h};
        SDL_RenderCopy(renderer, it->second.tex, nullptr, &dst);
    }

    void Gfx::evict()
    {
        for (auto it = texts.begin(); it != texts.end();)
        {
            if (frameNo - it->second.lastUsed > EVICT_AFTER)
            {
                SDL_DestroyTexture(it->second.tex);
                it = texts.erase(it);
            }
            else
            {
                ++it;
            }
        }
        for (auto it = icons.begin(); it != icons.end();)
        {
            if (frameNo - it->second.lastUsed > EVICT_AFTER)
            {
                if (it->second.tex) SDL_DestroyTexture(it->second.tex);
                it = icons.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }
}
