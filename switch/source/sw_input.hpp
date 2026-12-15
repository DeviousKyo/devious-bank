// Joy-Con / Pro Controller and touch input through libnx (not SDL), with key repeat for
// moving around like the 3DS app (first repeat after 18 frames, then every 5).
#pragma once

#include <switch.h>

#include <cstdint>

namespace sw
{
    // Our own key bits, so the D-pad and the left stick count as the same direction.
    enum Key : uint32_t
    {
        K_A     = 1u << 0,
        K_B     = 1u << 1,
        K_X     = 1u << 2,
        K_Y     = 1u << 3,
        K_L     = 1u << 4, // L or ZL
        K_R     = 1u << 5, // R or ZR
        K_PLUS  = 1u << 6,
        K_MINUS = 1u << 7,
        K_UP    = 1u << 8,
        K_DOWN  = 1u << 9,
        K_LEFT  = 1u << 10,
        K_RIGHT = 1u << 11,
    };

    struct Touch
    {
        bool active = false; // a finger is down this frame
        bool began  = false; // went down this frame
        bool ended  = false; // lifted this frame (x, y = last position)
        int x = 0, y = 0;    // 1280x720 screen coordinates
    };

    class Input
    {
    public:
        void init();
        void update();

        [[nodiscard]] uint32_t down() const { return downKeys; }     // pressed this frame
        [[nodiscard]] uint32_t held() const { return heldKeys; }     // currently held
        [[nodiscard]] uint32_t repeat() const { return repeatKeys; } // down + auto-repeat
        [[nodiscard]] const Touch& touch() const { return t; }

    private:
        PadState pad{};
        uint32_t downKeys = 0, heldKeys = 0, repeatKeys = 0;
        int holdFrames[12] = {};
        Touch t;
    };
}
