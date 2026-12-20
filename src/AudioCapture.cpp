/*---------------------------------------------------------*\
| AudioCapture.cpp                                          |
|                                                           |
|   WASAPI loopback capture of the default playback device  |
|                                                           |
|   This program is free software; you can redistribute it  |
|   and/or modify it under the terms of the GNU General     |
|   Public License as published by the Free Software        |
|   Foundation; either version 2 of the License, or (at     |
|   your option) any later version.                         |
\*---------------------------------------------------------*/

#include "AudioCapture.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>

#include <chrono>
#include <cmath>
#include <cstring>

/*---------------------------------------------------------*\
| PKEY_Device_FriendlyName is defined in                           |
| functiondiscoverykeys_devpkey.h (already included above).       |
\*---------------------------------------------------------*/

AudioCapture::AudioCapture()
{
}

AudioCapture::~AudioCapture()
{
    Stop();
}

void AudioCapture::Start()
{
    if(running.exchange(true))
    {
        return;
    }
    worker = std::thread(&AudioCapture::ThreadMain, this);
}

void AudioCapture::Stop()
{
    running = false;
    if(worker.joinable())
    {
        worker.join();
    }
}

float AudioCapture::GetRms()
{
    std::lock_guard<std::mutex> lock(rms_mutex);
    return(latest_rms);
}

std::string AudioCapture::GetDeviceName()
{
    std::lock_guard<std::mutex> lock(dev_mutex);
    return(device_name);
}

void AudioCapture::ThreadMain()
{
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    (void)hr;

    IMMDeviceEnumerator* enumerator     = nullptr;
    IAudioClient*        audio_client   = nullptr;
    IAudioCaptureClient* capture_client = nullptr;

    bool        is_float    = true;
    int         channels    = 2;
    int         bits        = 32;

    auto release_all = [&]()
    {
        if(audio_client != nullptr)
        {
            audio_client->Stop();
            audio_client->Release();
            audio_client = nullptr;
        }
        if(capture_client != nullptr)
        {
            capture_client->Release();
            capture_client = nullptr;
        }
        if(enumerator != nullptr)
        {
            enumerator->Release();
            enumerator = nullptr;
        }
    };

    auto open_default = [&](std::string& name_out) -> bool
    {
        release_all();

        IMMDeviceEnumerator* en = nullptr;
        HRESULT h = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                                     CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                     (void**)&en);
        if(FAILED(h) || en == nullptr)
        {
            return(false);
        }

        IMMDevice* device = nullptr;
        h = en->GetDefaultAudioEndpoint(eRender, eConsole, &device);
        if(FAILED(h) || device == nullptr)
        {
            en->Release();
            return(false);
        }

        name_out = "(default device)";
        IPropertyStore* props = nullptr;
        if(SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props)) && props != nullptr)
        {
            PROPVARIANT var;
            PropVariantInit(&var);
            if(SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &var)) && var.pwszVal != nullptr)
            {
                int len = WideCharToMultiByte(CP_UTF8, 0, var.pwszVal, -1, nullptr, 0, nullptr, nullptr);
                if(len > 1)
                {
                    std::vector<char> buf(len);
                    WideCharToMultiByte(CP_UTF8, 0, var.pwszVal, -1, buf.data(), len, nullptr, nullptr);
                    name_out = buf.data();
                }
            }
            PropVariantClear(&var);
            props->Release();
        }

        IAudioClient* client = nullptr;
        h = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&client);
        device->Release();
        if(FAILED(h) || client == nullptr)
        {
            en->Release();
            return(false);
        }

        WAVEFORMATEX* mix_format = nullptr;
        h = client->GetMixFormat(&mix_format);
        if(FAILED(h) || mix_format == nullptr)
        {
            client->Release();
            en->Release();
            return(false);
        }

        /*-------------------------------------------------*\
        | Remember the sample format so we can decode the   |
        | loopback packets                                  |
        \*-------------------------------------------------*/
        channels = mix_format->nChannels > 0 ? mix_format->nChannels : 2;
        bits     = mix_format->wBitsPerSample;
        is_float = (mix_format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT);
        if(mix_format->wFormatTag == WAVE_FORMAT_EXTENSIBLE
           && mix_format->cbSize >= 22)
        {
            WAVEFORMATEXTENSIBLE* ext = (WAVEFORMATEXTENSIBLE*)mix_format;
            is_float = (ext->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);
            bits     = ext->Samples.wValidBitsPerSample ? ext->Samples.wValidBitsPerSample
                                                        : mix_format->wBitsPerSample;
        }
        if(bits == 0)
        {
            bits = 32;
        }

        h = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                               AUDCLNT_STREAMFLAGS_LOOPBACK,
                               0, 0, mix_format, nullptr);
        CoTaskMemFree(mix_format);

        if(FAILED(h))
        {
            client->Release();
            en->Release();
            return(false);
        }

        IAudioCaptureClient* capture = nullptr;
        h = client->GetService(__uuidof(IAudioCaptureClient), (void**)&capture);
        if(FAILED(h) || capture == nullptr)
        {
            client->Release();
            en->Release();
            return(false);
        }

        h = client->Start();
        if(FAILED(h))
        {
            capture->Release();
            client->Release();
            en->Release();
            return(false);
        }

        enumerator     = en;
        audio_client   = client;
        capture_client = capture;
        return(true);
    };

    std::string name;
    if(!open_default(name))
    {
        {
            std::lock_guard<std::mutex> lock(dev_mutex);
            device_name = "(打开音频设备失败)";
        }
        {
            std::lock_guard<std::mutex> lock(rms_mutex);
            latest_rms = 0.0f;
        }
        CoUninitialize();
        return;
    }

    {
        std::lock_guard<std::mutex> lock(dev_mutex);
        device_name = name;
    }

    double sum_sq      = 0.0;
    double sample_cnt  = 0.0;

    while(running)
    {
        UINT32 packet_frames = 0;
        HRESULT h = capture_client->GetNextPacketSize(&packet_frames);
        if(FAILED(h))
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            if(!running)
            {
                break;
            }
            std::string new_name;
            if(open_default(new_name))
            {
                std::lock_guard<std::mutex> lock(dev_mutex);
                device_name = new_name;
            }
            continue;
        }

        if(packet_frames == 0)
        {
            /*-------------------------------------------------*\
            | No new data: let the loudness fall toward zero    |
            \*-------------------------------------------------*/
            {
                std::lock_guard<std::mutex> lock(rms_mutex);
                latest_rms *= 0.55f;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }

        while(packet_frames > 0)
        {
            BYTE*  data         = nullptr;
            UINT32 frames_avail = 0;
            DWORD  flags        = 0;

            h = capture_client->GetBuffer(&data, &frames_avail, &flags, nullptr, nullptr);
            if(FAILED(h))
            {
                break;
            }

            if((flags & AUDCLNT_BUFFERFLAGS_SILENT) == 0 && data != nullptr)
            {
                const int samples = int(frames_avail) * channels;

                if(is_float)
                {
                    const float* p = (const float*)data;
                    for(int i = 0; i < samples; i++)
                    {
                        double v = (double)p[i];
                        sum_sq += v * v;
                    }
                }
                else if(bits == 16)
                {
                    const short* p = (const short*)data;
                    for(int i = 0; i < samples; i++)
                    {
                        double v = (double)p[i] / 32768.0;
                        sum_sq += v * v;
                    }
                }
                else
                {
                    const int* p = (const int*)data;
                    for(int i = 0; i < samples; i++)
                    {
                        double v = (double)p[i] / 2147483648.0;
                        sum_sq += v * v;
                    }
                }
                sample_cnt += samples;
            }

            capture_client->ReleaseBuffer(frames_avail);
            packet_frames -= frames_avail;

            h = capture_client->GetNextPacketSize(&packet_frames);
            if(FAILED(h))
            {
                break;
            }
        }

        /*-----------------------------------------------------*\
        | One RMS value per ~20 ms (about 50 updates/sec)       |
        \*-----------------------------------------------------*/
        if(sample_cnt > 0.0)
        {
            float rms = (float)std::sqrt(sum_sq / sample_cnt);
            sum_sq     = 0.0;
            sample_cnt = 0.0;

            std::lock_guard<std::mutex> lock(rms_mutex);
            latest_rms = rms;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }

    release_all();
    CoUninitialize();
}
