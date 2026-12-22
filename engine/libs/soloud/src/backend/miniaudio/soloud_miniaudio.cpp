/*
SoLoud audio engine
Copyright (c) 2013-2020 Jari Komppa

This software is provided 'as-is', without any express or implied
warranty. In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must not
claim that you wrote the original software. If you use this software
in a product, an acknowledgment in the product documentation would be
appreciated but is not required.

2. Altered source versions must be plainly marked as such, and must not be
misrepresented as being the original software.

3. This notice may not be removed or altered from any source
distribution.
*/
#include <stdlib.h>
#include <string.h>

#include "soloud.h"

// JasperEngine patch: TARGET_OS_IOS
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#if !defined(WITH_MINIAUDIO)

namespace SoLoud
{
    result miniaudio_init(SoLoud::Soloud *aSoloud, unsigned int aFlags, unsigned int aSamplerate, unsigned int aBuffer)
    {
        return NOT_IMPLEMENTED;
    }

    // JasperEngine patch: the capture device (soloud.h)
    int miniaudio_capture_devices(void (*)(void *, const char *, int), void *) { return CAPTURE_NOT_IMPLEMENTED; }
    int miniaudio_capture_open(const char *, unsigned int, captureCallback, void *, unsigned int *) { return CAPTURE_NOT_IMPLEMENTED; }
    int miniaudio_capture_lost() { return 0; }
    void miniaudio_capture_close() {}
}

#else

#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_NULL
#define MA_NO_DECODING
#define MA_NO_WAV
#define MA_NO_FLAC
#define MA_NO_MP3
#include "miniaudio.h"
#include <math.h>
#include <atomic>

namespace SoLoud
{
    ma_device gDevice;

    void soloud_miniaudio_audiomixer(ma_device* pDevice, void* pOutput, const void* pInput, ma_uint32 frameCount)
    {
        SoLoud::Soloud *soloud = (SoLoud::Soloud *)pDevice->pUserData;
            soloud->mix((float *)pOutput, frameCount);
    }

    // JasperEngine patch: the iOS session category (Soloud::mIosSessionCategory), which miniaudio takes
    // from a context. 0 leaves miniaudio its own default, and no context of ours. iOS only: elsewhere
    // no player pays for it.
#if defined(__APPLE__) && TARGET_OS_IOS
    static ma_context gContext;
    static bool gContextInited = false;

    static ma_context *soloud_miniaudio_context(unsigned int aCategory)
    {
        if (aCategory == 0)
            return NULL;
        ma_context_config config = ma_context_config_init();
        config.coreaudio.sessionCategory = aCategory == 1 ? ma_ios_session_category_ambient
                                         : aCategory == 2 ? ma_ios_session_category_solo_ambient
                                                          : ma_ios_session_category_playback;
        if (ma_context_init(NULL, 0, &config, &gContext) != MA_SUCCESS)
            return NULL;
        gContextInited = true;
        return &gContext;
    }

    static void soloud_miniaudio_uninit_context()
    {
        if (gContextInited)
        {
            ma_context_uninit(&gContext);
            gContextInited = false;
        }
    }
#else
    static ma_context *soloud_miniaudio_context(unsigned int) { return NULL; }
    static void soloud_miniaudio_uninit_context() {}
#endif

    static void soloud_miniaudio_deinit(SoLoud::Soloud *aSoloud)
    {
        ma_device_uninit(&gDevice);
        soloud_miniaudio_uninit_context(); // JasperEngine patch
    }

    result miniaudio_init(SoLoud::Soloud *aSoloud, unsigned int aFlags, unsigned int aSamplerate, unsigned int aBuffer, unsigned int aChannels)
    {
        ma_device_config config = ma_device_config_init(ma_device_type_playback);
        //config.periodSizeInFrames = aBuffer; // setting to aBuffer (like 2048) causes miniaudio to crash; let's just use the default.
        config.playback.format    = ma_format_f32;
        config.playback.channels  = aChannels;
        config.sampleRate         = aSamplerate;
        config.dataCallback       = soloud_miniaudio_audiomixer;
        config.pUserData          = (void *)aSoloud;

        // JasperEngine patch: a context when the session category asks for one
        if (ma_device_init(soloud_miniaudio_context(aSoloud->mIosSessionCategory), &config, &gDevice) != MA_SUCCESS)
        {
            soloud_miniaudio_uninit_context(); // JasperEngine patch
            return UNKNOWN_ERROR;
        }

        aSoloud->postinit_internal(gDevice.sampleRate, gDevice.playback.internalPeriodSizeInFrames, aFlags, gDevice.playback.channels);
        // JasperEngine patch: what the device buffers between a mix and the speaker (AudioSystem::getOutputLatency)
        aSoloud->mBackendLatencyFrames = gDevice.playback.internalPeriodSizeInFrames * gDevice.playback.internalPeriods;

        aSoloud->mBackendCleanupFunc = soloud_miniaudio_deinit;

        ma_device_start(&gDevice);
        aSoloud->mBackendString = "MiniAudio";
        return 0;
    }

    // JasperEngine patch: one capture device (soloud.h), on a context of its own so the playback
    // device is left as it is. On iOS that context leaves the audio session's category alone: the
    // engine switches it for the time it captures and back (engine/platform/apple).
    static ma_context gCaptureContext;
    static ma_device gCaptureDevice;
    static bool gCaptureOpen = false;
    // set before the device starts and cleared after it is closed: the capture thread reads them
    // only between the two
    static captureCallback gCaptureCallback = NULL;
    static void *gCaptureUserData = NULL;
    static std::atomic<int> gCaptureLost{0};
    static std::atomic<int> gCaptureClosing{0};

    static void soloud_miniaudio_capture_data(ma_device *, void *, const void *pInput, ma_uint32 frameCount)
    {
        if (pInput != NULL && gCaptureCallback != NULL)
            gCaptureCallback(gCaptureUserData, (const float *)pInput, frameCount);
    }

    static void soloud_miniaudio_capture_notification(const ma_device_notification *pNotification)
    {
        if (gCaptureClosing)
            return;
        if (pNotification->type == ma_device_notification_type_stopped ||
            pNotification->type == ma_device_notification_type_interruption_began)
            gCaptureLost = 1;
    }

    static ma_result soloud_miniaudio_capture_context()
    {
        ma_context_config config = ma_context_config_init();
#if defined(__APPLE__) && TARGET_OS_IOS
        config.coreaudio.sessionCategory = ma_ios_session_category_none;
#endif
        return ma_context_init(NULL, 0, &config, &gCaptureContext);
    }

    int miniaudio_capture_devices(void (*aEach)(void *, const char *, int), void *aUserData)
    {
        ma_context context;
        ma_context_config config = ma_context_config_init();
#if defined(__APPLE__) && TARGET_OS_IOS
        config.coreaudio.sessionCategory = ma_ios_session_category_none;
#endif
        if (ma_context_init(NULL, 0, &config, &context) != MA_SUCCESS)
            return CAPTURE_FAILED;
        ma_device_info *infos = NULL;
        ma_uint32 count = 0;
        const ma_result listed = ma_context_get_devices(&context, NULL, NULL, &infos, &count);
        if (listed == MA_SUCCESS)
        {
            for (int pass = 0; pass < 2; pass++)
                for (ma_uint32 i = 0; i < count; i++)
                    if ((infos[i].isDefault != 0) == (pass == 0))
                        aEach(aUserData, infos[i].name, pass == 0 ? 1 : 0);
        }
        ma_context_uninit(&context);
        return listed == MA_SUCCESS ? CAPTURE_OK : CAPTURE_FAILED;
    }

    void miniaudio_capture_close()
    {
        if (!gCaptureOpen)
            return;
        gCaptureClosing = 1;
        ma_device_uninit(&gCaptureDevice);
        ma_context_uninit(&gCaptureContext);
        gCaptureOpen = false;
        gCaptureCallback = NULL;
        gCaptureUserData = NULL;
        gCaptureClosing = 0;
    }

    int miniaudio_capture_open(const char *aDevice, unsigned int aSamplerate, captureCallback aCallback, void *aUserData,
                               unsigned int *aOpenedSamplerate)
    {
        miniaudio_capture_close();
        if (soloud_miniaudio_capture_context() != MA_SUCCESS)
            return CAPTURE_FAILED;

        ma_device_id id;
        bool named = aDevice != NULL && aDevice[0] != 0;
        if (named)
        {
            ma_device_info *infos = NULL;
            ma_uint32 count = 0;
            bool found = false;
            if (ma_context_get_devices(&gCaptureContext, NULL, NULL, &infos, &count) == MA_SUCCESS)
            {
                for (ma_uint32 i = 0; i < count && !found; i++)
                {
                    if (strcmp(infos[i].name, aDevice) == 0)
                    {
                        id = infos[i].id;
                        found = true;
                    }
                }
            }
            if (!found)
            {
                ma_context_uninit(&gCaptureContext);
                return CAPTURE_NO_DEVICE;
            }
        }

        ma_device_config config = ma_device_config_init(ma_device_type_capture);
        config.capture.pDeviceID = named ? &id : NULL;
        config.capture.format = ma_format_f32;
        config.capture.channels = 1;
        config.sampleRate = aSamplerate;
        config.dataCallback = soloud_miniaudio_capture_data;
        config.notificationCallback = soloud_miniaudio_capture_notification;

        gCaptureCallback = aCallback;
        gCaptureUserData = aUserData;
        gCaptureLost = 0;
        const ma_result opened = ma_device_init(&gCaptureContext, &config, &gCaptureDevice);
        if (opened != MA_SUCCESS)
        {
            ma_context_uninit(&gCaptureContext);
            gCaptureCallback = NULL;
            gCaptureUserData = NULL;
            if (opened == MA_ACCESS_DENIED)
                return CAPTURE_DENIED;
            if (opened == MA_NO_DEVICE || opened == MA_DOES_NOT_EXIST)
                return CAPTURE_NO_DEVICE;
            return CAPTURE_FAILED;
        }
        gCaptureOpen = true;
        if (ma_device_start(&gCaptureDevice) != MA_SUCCESS)
        {
            miniaudio_capture_close();
            return CAPTURE_FAILED;
        }
        if (aOpenedSamplerate)
            *aOpenedSamplerate = gCaptureDevice.sampleRate;
        return CAPTURE_OK;
    }

    int miniaudio_capture_lost()
    {
        return gCaptureLost;
    }
};
#endif
