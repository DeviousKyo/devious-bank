// The few things the shared core needs from the system it runs on.
// One implementation per platform: source/platform/3ds/ and source/platform/switch/.
#pragma once

#include <cstdint>
#include <string>

namespace db::platform
{
    // Milliseconds from a monotonic-enough clock (only differences are used).
    [[nodiscard]] uint64_t nowMs();
    void sleepMs(uint32_t ms);

    // Starts / stops the system's socket service. netExit() is safe to call even if
    // netInit() failed or was never called.
    bool netInit(std::string& err);
    void netExit();

    // This system's IPv4 address in network byte order, or 0 if not connected.
    [[nodiscard]] uint32_t ipv4();
    // The local network's broadcast address in network byte order (255.255.255.255 if the
    // system can't say).
    [[nodiscard]] uint32_t broadcastIpv4();
}
