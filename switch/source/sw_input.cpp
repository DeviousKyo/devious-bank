#include "sw_input.hpp"

namespace sw
{
    namespace
    {
        constexpr int REPEAT_DELAY = 18;
        constexpr int REPEAT_EVERY = 5;
        constexpr uint32_t REPEATING = K_UP | K_DOWN | K_LEFT | K_RIGHT | K_L | K_R;

        uint32_t mapButtons(u64 b)
        {
            uint32_t k = 0;
            if (b & HidNpadButton_A) k |= K_A;
            if (b & HidNpadButton_B) k |= K_B;
            if (b & HidNpadButton_X) k |= K_X;
            if (b & HidNpadButton_Y) k |= K_Y;
            if (b & (HidNpadButton_L | HidNpadButton_ZL)) k |= K_L;
            if (b & (HidNpadButton_R | HidNpadButton_ZR)) k |= K_R;
            if (b & HidNpadButton_Plus) k |= K_PLUS;
            if (b & HidNpadButton_Minus) k |= K_MINUS;
            if (b & (HidNpadButton_Up | HidNpadButton_StickLUp)) k |= K_UP;
            if (b & (HidNpadButton_Down | HidNpadButton_StickLDown)) k |= K_DOWN;
            if (b & (HidNpadButton_Left | HidNpadButton_StickLLeft)) k |= K_LEFT;
            if (b & (HidNpadButton_Right | HidNpadButton_StickLRight)) k |= K_RIGHT;
            return k;
        }
    }

    void Input::init()
    {
        padConfigureInput(1, HidNpadStyleSet_NpadStandard);
        padInitializeDefault(&pad);
        hidInitializeTouchScreen();
    }

    void Input::update()
    {
        padUpdate(&pad);
        const uint32_t now = mapButtons(padGetButtons(&pad));
        downKeys           = now & ~heldKeys;
        heldKeys           = now;
        repeatKeys         = downKeys;
        for (int i = 0; i < 12; i++)
        {
            const uint32_t bit = 1u << i;
            if (!(now & bit) || !(REPEATING & bit))
            {
                holdFrames[i] = 0;
                continue;
            }
            holdFrames[i]++;
            if (holdFrames[i] > REPEAT_DELAY && (holdFrames[i] - REPEAT_DELAY) % REPEAT_EVERY == 0)
            {
                repeatKeys |= bit;
            }
        }

        HidTouchScreenState ts{};
        const bool wasActive = t.active;
        t.began = t.ended = false;
        if (hidGetTouchScreenStates(&ts, 1) && ts.count > 0)
        {
            t.active = true;
            t.x      = (int)ts.touches[0].x;
            t.y      = (int)ts.touches[0].y;
            t.began  = !wasActive;
        }
        else
        {
            t.active = false;
            t.ended  = wasActive;
        }
    }
}
