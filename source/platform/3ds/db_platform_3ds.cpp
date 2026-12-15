// 3DS implementation of db::platform (libctru).
#include "core/db_platform.hpp"

#include <3ds.h>

#include <arpa/inet.h>
#include <cstdio>
#include <cstdlib>
#include <malloc.h>
#include <netinet/in.h>
#include <unistd.h>

namespace db::platform
{
    namespace
    {
        constexpr u32 SOC_BUFFER_SIZE = 0x100000;
        u32* socBuffer                = nullptr;
        bool socReady                 = false;
    }

    uint64_t nowMs() { return osGetTime(); }

    void sleepMs(uint32_t ms) { svcSleepThread((s64)ms * 1000 * 1000); }

    bool netInit(std::string& err)
    {
        if (socReady)
        {
            return true;
        }
        socBuffer = static_cast<u32*>(memalign(0x1000, SOC_BUFFER_SIZE));
        if (!socBuffer)
        {
            err = "Wi-Fi unavailable (out of memory)";
            return false;
        }
        Result rc = socInit(socBuffer, SOC_BUFFER_SIZE);
        if (R_FAILED(rc))
        {
            free(socBuffer);
            socBuffer = nullptr;
            char buf[64];
            std::snprintf(buf, sizeof(buf), "Wi-Fi unavailable (0x%08lX)", (unsigned long)rc);
            err = buf;
            return false;
        }
        socReady = true;
        return true;
    }

    void netExit()
    {
        if (socReady)
        {
            socExit();
            socReady = false;
        }
        if (socBuffer)
        {
            // Only safe to free once socExit() has returned the block to us.
            free(socBuffer);
            socBuffer = nullptr;
        }
    }

    uint32_t ipv4()
    {
        if (!socReady)
        {
            return 0;
        }
        return (uint32_t)gethostid(); // already network byte order; 0 when offline
    }

    uint32_t broadcastIpv4()
    {
        in_addr ip{}, mask{}, bcast{};
        if (socReady && SOCU_GetIPInfo(&ip, &mask, &bcast) == 0)
        {
            if (bcast.s_addr != 0)
            {
                return bcast.s_addr;
            }
            if (ip.s_addr != 0 && mask.s_addr != 0)
            {
                return ip.s_addr | ~mask.s_addr;
            }
        }
        return htonl(INADDR_BROADCAST);
    }
}
