// Devious Bank for Switch: entry point.
#include "sw_app.hpp"

#include <switch.h>

#include <cstdio>
#include <exception>

// Heap size when nothing supplies one (run directly, e.g. in an emulator). By default libnx
// asks for all the memory the app may use - several GB - and an emulator on a PC with little
// free RAM can't reserve that and crashes at startup. 256 MB is plenty for this app.
// Under the Homebrew Launcher the loader provides the heap and this is not used.
extern "C"
{
    size_t __nx_heap_size = 256 * 1024 * 1024;
}

namespace
{
    // Shown with the plain text console when the app can't start its graphics.
    void showFatal(const std::string& text)
    {
        consoleInit(nullptr);
        PadState pad;
        padConfigureInput(1, HidNpadStyleSet_NpadStandard);
        padInitializeDefault(&pad);
        std::printf("Devious Bank couldn't start:\n\n%s\n\nPress + to exit.\n", text.c_str());
        while (appletMainLoop())
        {
            padUpdate(&pad);
            if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
            consoleUpdate(nullptr);
        }
        consoleExit(nullptr);
    }
}

int main(int, char**)
{
    std::string err;
    {
        sw::App app;
        try
        {
            if (app.init(err))
            {
                app.run();
            }
        }
        catch (const std::exception& e)
        {
            err = std::string("Unexpected error: ") + e.what();
        }
        catch (...)
        {
            err = "Unexpected error";
        }
        app.fini(); // always: closes sockets, unblocks HOME, frees graphics
    }
    if (!err.empty())
    {
        showFatal(err);
    }
    return 0;
}
