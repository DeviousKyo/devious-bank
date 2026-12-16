#include "core/db_audio.hpp"
#include <3ds.h>
#include <cstdio>
#include <cstring>

namespace db::audio
{
    namespace
    {
        constexpr size_t BUF_SIZE = 32 * 1024;
        Thread thread = nullptr;
        volatile bool running = false;
        bool ndspUp = false;

        FILE* file = nullptr;
        u8* buffers[2] = {nullptr, nullptr};
        ndspWaveBuf waveBufs[2];

        void fillBuffer(int idx)
        {
            if (!file) return;

            size_t bytesRead = fread(buffers[idx], 1, BUF_SIZE, file);
            if (bytesRead < BUF_SIZE)
            {
                fseek(file, 44, SEEK_SET);
                bytesRead += fread(buffers[idx] + bytesRead, 1, BUF_SIZE - bytesRead, file);
            }

            if (bytesRead > 0)
            {
                DSP_FlushDataCache(buffers[idx], bytesRead);
                waveBufs[idx].nsamples = bytesRead / 4;
                ndspChnWaveBufAdd(0, &waveBufs[idx]);
            }
        }

        void audioLoop(void*)
        {
            while (running)
            {
                for (int i = 0; i < 2; i++)
                {
                    if (waveBufs[i].status == NDSP_WBUF_DONE)
                    {
                        fillBuffer(i);
                    }
                }
                svcSleepThread(5000000ULL); //sleep 5ms inbetween checks or something loop
            }
        }
    }

    bool start(const char* path)
    {
        if (R_FAILED(ndspInit())) return false;
        ndspUp = true;

        file = fopen(path, "rb");
        if (!file)
        {
            stop();
            return false;
        }
        fseek(file, 44, SEEK_SET);

        ndspSetOutputMode(NDSP_OUTPUT_STEREO);
        ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
        ndspChnSetRate(0, 44100.0f);
        ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);

        for (int i = 0; i < 2; i++)
        {
            buffers[i] = (u8*)linearAlloc(BUF_SIZE);
            memset(&waveBufs[i], 0, sizeof(ndspWaveBuf));
            waveBufs[i].data_vaddr = buffers[i];
            waveBufs[i].status = NDSP_WBUF_DONE;
        }

        running = true;
        thread = threadCreate(audioLoop, nullptr, 4096, 0x30, 0, false);
        return true;
    }

    void stop()
    {
        if (running)
        {
            running = false;
            threadJoin(thread, U64_MAX);
            threadFree(thread);
            thread = nullptr;
        }
        if (ndspUp)
        {
            ndspChnReset(0);
            ndspExit();
            ndspUp = false;
        }
        for (int i = 0; i < 2; i++)
        {
            if (buffers[i])
            {
                linearFree(buffers[i]);
                buffers[i] = nullptr;
            }
        }
        if (file)
        {
            fclose(file);
            file = nullptr;
        }
    }
}
