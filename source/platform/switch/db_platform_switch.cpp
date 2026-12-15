// Switch implementation of db::platform (libnx).
#include "core/db_platform.hpp"

#include <switch.h>

#include <arpa/inet.h>
#include <netinet/in.h>

namespace db::platform
{
    namespace
    {
        bool socketsUp = false;
        bool nifmUp    = false;
    }

    uint64_t nowMs() { return armTicksToNs(armGetSystemTick()) / 1000000ULL; }

    void sleepMs(uint32_t ms) { svcSleepThread((s64)ms * 1000 * 1000); }

    bool netInit(std::string& err)
    {
        if (socketsUp)
        {
            return true;
        }
        Result rc = socketInitializeDefault();
        if (R_FAILED(rc))
        {
            err = "Network unavailable (socket service " + std::to_string(R_DESCRIPTION(rc)) + ")";
            return false;
        }
        socketsUp = true;
        // nifm answers "what is my address"; trading still works without it (joining by IP),
        // only the address shown on screen and the beacon's self-filter need it.
        nifmUp = R_SUCCEEDED(nifmInitialize(NifmServiceType_User));
        return true;
    }

    void netExit()
    {
        if (nifmUp)
        {
            nifmExit();
            nifmUp = false;
        }
        if (socketsUp)
        {
            socketExit();
            socketsUp = false;
        }
    }

    uint32_t ipv4()
    {
        u32 ip = 0;
        if (!nifmUp || R_FAILED(nifmGetCurrentIpAddress(&ip)))
        {
            return 0;
        }
        return ip; // network byte order
    }

    uint32_t broadcastIpv4()
    {
        u32 ip = 0, mask = 0, gateway = 0, dns1 = 0, dns2 = 0;
        if (nifmUp &&
            R_SUCCEEDED(nifmGetCurrentIpConfigInfo(&ip, &mask, &gateway, &dns1, &dns2)) &&
            ip != 0 && mask != 0)
        {
            return ip | ~mask;
        }
        return htonl(INADDR_BROADCAST);
    }
}
