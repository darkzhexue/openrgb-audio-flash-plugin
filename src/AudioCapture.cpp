/*---------------------------------------------------------*\
| AudioCapture.cpp                                          |
|                                                           |
|   WASAPI capture with selectable audio source:            |
|     - default playback loopback (what you hear)           |
|     - any playback endpoint loopback                      |
|     - any capture endpoint (microphone / line-in)         |
|     - a single application's audio (process loopback)     |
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
#include <audiopolicy.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>
#include <audioclientactivationparams.h>
#include <tlhelp32.h>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <map>
#include <memory>
#include <vector>

namespace
{
    /*-----------------------------------------------------*\
    | Minimal COM smart pointer                             |
    \*-----------------------------------------------------*/
    template<typename T>
    class ComPtr
    {
    public:
        ComPtr() = default;
        ~ComPtr() { Reset(); }

        ComPtr(const ComPtr&) = delete;
        ComPtr& operator=(const ComPtr&) = delete;

        T* Get() const { return(ptr); }
        T* operator->() const { return(ptr); }
        explicit operator bool() const { return(ptr != nullptr); }

        T** Put()
        {
            Reset();
            return(&ptr);
        }

        void** PutVoid()
        {
            return(reinterpret_cast<void**>(Put()));
        }

        void Reset()
        {
            if(ptr != nullptr)
            {
                ptr->Release();
                ptr = nullptr;
            }
        }

        void Attach(T* p)
        {
            Reset();
            ptr = p;
        }

        T* Detach()
        {
            T* p = ptr;
            ptr = nullptr;
            return(p);
        }

    private:
        T* ptr = nullptr;
    };

    /*-----------------------------------------------------*\
    | CoInitializeEx / CoUninitialize guard                 |
    \*-----------------------------------------------------*/
    class ComInit
    {
    public:
        ComInit()
            : hr(CoInitializeEx(nullptr, COINIT_MULTITHREADED))
            , owns(SUCCEEDED(hr))
        {
        }

        ~ComInit()
        {
            if(owns)
            {
                CoUninitialize();
            }
        }

        ComInit(const ComInit&) = delete;
        ComInit& operator=(const ComInit&) = delete;

        bool ok() const
        {
            return(SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE);
        }

    private:
        HRESULT hr;
        bool    owns;
    };

    /*-----------------------------------------------------*\
    | String / process helpers                              |
    \*-----------------------------------------------------*/
    std::string WideToUtf8(const wchar_t* w)
    {
        std::string out;
        if(w == nullptr)
        {
            return(out);
        }
        int len = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
        if(len > 1)
        {
            std::vector<char> buf(static_cast<size_t>(len));
            WideCharToMultiByte(CP_UTF8, 0, w, -1, buf.data(), len, nullptr, nullptr);
            out = buf.data();
        }
        return(out);
    }

    std::string GetFriendlyName(IMMDevice* device)
    {
        std::string name;
        ComPtr<IPropertyStore> props;
        if(SUCCEEDED(device->OpenPropertyStore(STGM_READ, props.Put())) && props)
        {
            PROPVARIANT var;
            PropVariantInit(&var);
            if(SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &var))
               && var.vt == VT_LPWSTR && var.pwszVal != nullptr)
            {
                name = WideToUtf8(var.pwszVal);
            }
            PropVariantClear(&var);
        }
        return(name);
    }

    std::string GetDeviceId(IMMDevice* device)
    {
        std::string id;
        LPWSTR wid = nullptr;
        if(SUCCEEDED(device->GetId(&wid)) && wid != nullptr)
        {
            id = WideToUtf8(wid);
            CoTaskMemFree(wid);
        }
        return(id);
    }

    std::string ToLowerAscii(std::string s)
    {
        for(char& c : s)
        {
            if(c >= 'A' && c <= 'Z')
            {
                c = static_cast<char>(c - 'A' + 'a');
            }
        }
        return(s);
    }

    std::wstring Utf8ToWide(const std::string& s)
    {
        std::wstring out;
        if(s.empty())
        {
            return(out);
        }
        int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
        if(len > 1)
        {
            std::vector<wchar_t> buf(static_cast<size_t>(len));
            MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, buf.data(), len);
            out = buf.data();
        }
        return(out);
    }

    bool ParseAppSource(const std::string& source_id, DWORD& pid_out)
    {
        if(source_id.rfind("app:", 0) != 0)
        {
            return(false);
        }
        const char* start = source_id.c_str() + 4;
        char* end = nullptr;
        unsigned long pid = strtoul(start, &end, 10);
        if(end == start || pid == 0)
        {
            return(false);
        }
        pid_out = static_cast<DWORD>(pid);
        return(true);
    }

    bool ParseAppNameSource(const std::string& source_id, std::string& exe_lower_out)
    {
        const char* prefix = "appname:";
        if(source_id.rfind(prefix, 0) != 0)
        {
            return(false);
        }
        std::string exe = ToLowerAscii(source_id.substr(std::strlen(prefix)));
        if(exe.empty())
        {
            return(false);
        }
        exe_lower_out = exe;
        return(true);
    }

    bool ProcessAlive(DWORD pid)
    {
        HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
        if(h == nullptr)
        {
            return(false);
        }
        DWORD wait = WaitForSingleObject(h, 0);
        CloseHandle(h);
        return(wait == WAIT_TIMEOUT);
    }

    /*-----------------------------------------------------*\
    | Resolve an executable name to a process id. Prefer a  |
    | process that currently owns an audio session (handles |
    | multi-process apps where only one process plays audio)|
    | and fall back to any running process with that name.  |
    \*-----------------------------------------------------*/
    DWORD FindAppPidByName(const std::string& exe_lower)
    {
        ComPtr<IMMDeviceEnumerator> enumerator;
        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator),
                                      nullptr,
                                      CLSCTX_ALL,
                                      __uuidof(IMMDeviceEnumerator),
                                      enumerator.PutVoid());
        if(SUCCEEDED(hr) && enumerator)
        {
            ComPtr<IMMDeviceCollection> collection;
            if(SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, collection.Put()))
               && collection)
            {
                UINT count = 0;
                collection->GetCount(&count);
                for(UINT i = 0; i < count; i++)
                {
                    ComPtr<IMMDevice> dev;
                    if(FAILED(collection->Item(i, dev.Put())) || !dev)
                    {
                        continue;
                    }

                    ComPtr<IAudioSessionManager2> mgr;
                    if(FAILED(dev->Activate(__uuidof(IAudioSessionManager2),
                                            CLSCTX_ALL,
                                            nullptr,
                                            mgr.PutVoid()))
                       || !mgr)
                    {
                        continue;
                    }

                    ComPtr<IAudioSessionEnumerator> sessions;
                    if(FAILED(mgr->GetSessionEnumerator(sessions.Put())) || !sessions)
                    {
                        continue;
                    }

                    int session_count = 0;
                    if(FAILED(sessions->GetCount(&session_count)))
                    {
                        continue;
                    }

                    for(int s = 0; s < session_count; s++)
                    {
                        ComPtr<IAudioSessionControl> ctl;
                        if(FAILED(sessions->GetSession(s, ctl.Put())) || !ctl)
                        {
                            continue;
                        }
                        ComPtr<IAudioSessionControl2> ctl2;
                        if(FAILED(ctl->QueryInterface(__uuidof(IAudioSessionControl2), ctl2.PutVoid()))
                           || !ctl2)
                        {
                            continue;
                        }
                        DWORD pid = 0;
                        if(FAILED(ctl2->GetProcessId(&pid)) || pid == 0)
                        {
                            continue;
                        }
                        if(ToLowerAscii(AudioCapture::GetProcessNameUtf8(static_cast<unsigned int>(pid))) == exe_lower)
                        {
                            return(pid);
                        }
                    }
                }
            }
        }

        /*-------------------------------------------------*\
        | No audio session yet: look for any process with    |
        | this executable name (lowest pid = usually the     |
        | main process).                                     |
        \*-----------------------------------------------------*/
        std::wstring exe_wide = Utf8ToWide(exe_lower);
        if(exe_wide.empty())
        {
            return(0);
        }

        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if(snapshot == INVALID_HANDLE_VALUE)
        {
            return(0);
        }

        DWORD best = 0;
        PROCESSENTRY32W entry;
        entry.dwSize = sizeof(entry);
        if(Process32FirstW(snapshot, &entry))
        {
            do
            {
                if(_wcsicmp(entry.szExeFile, exe_wide.c_str()) == 0)
                {
                    if(best == 0 || entry.th32ProcessID < best)
                    {
                        best = entry.th32ProcessID;
                    }
                }
            }
            while(Process32NextW(snapshot, &entry));
        }
        CloseHandle(snapshot);
        return(best);
    }

    /*-----------------------------------------------------*\
    | Process loopback activation handler                   |
    |                                                       |
    | Windows calls ActivateCompleted from a COM worker      |
    | thread. The handler must be agile (IAgileObject),      |
    | otherwise ActivateAudioInterfaceAsync fails with       |
    | E_ILLEGAL_METHOD_CALL.                                 |
    \*-----------------------------------------------------*/
    class ProcessLoopbackActivator final : public IActivateAudioInterfaceCompletionHandler
    {
    public:
        ProcessLoopbackActivator()
            : event_handle(CreateEventW(nullptr, TRUE, FALSE, nullptr))
        {
        }

        ~ProcessLoopbackActivator()
        {
            if(client_ != nullptr)
            {
                client_->Release();
            }
            if(event_handle != nullptr)
            {
                CloseHandle(event_handle);
            }
        }

        HANDLE event()
        {
            return(event_handle);
        }

        HRESULT activation_result() const
        {
            return(activation_hr_);
        }

        /*-------------------------------------------------*\
        | Take ownership of the activated IAudioClient       |
        \*-----------------------------------------------------*/
        IAudioClient* TakeClient()
        {
            IAudioClient* client = client_;
            client_ = nullptr;
            return(client);
        }

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override
        {
            if(ppv == nullptr)
            {
                return(E_POINTER);
            }
            if(riid == __uuidof(IUnknown)
               || riid == __uuidof(IActivateAudioInterfaceCompletionHandler)
               || riid == __uuidof(IAgileObject))
            {
                *ppv = static_cast<IActivateAudioInterfaceCompletionHandler*>(this);
                AddRef();
                return(S_OK);
            }
            *ppv = nullptr;
            return(E_NOINTERFACE);
        }

        ULONG STDMETHODCALLTYPE AddRef() override
        {
            return(static_cast<ULONG>(InterlockedIncrement(&ref_count)));
        }

        ULONG STDMETHODCALLTYPE Release() override
        {
            ULONG count = static_cast<ULONG>(InterlockedDecrement(&ref_count));
            if(count == 0)
            {
                delete this;
            }
            return(count);
        }

        HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* operation) override
        {
            HRESULT hr_activate = E_FAIL;
            IUnknown* unknown = nullptr;
            HRESULT hr = (operation != nullptr)
                         ? operation->GetActivateResult(&hr_activate, &unknown)
                         : E_FAIL;

            activation_hr_ = SUCCEEDED(hr) ? hr_activate : hr;

            if(unknown != nullptr)
            {
                if(SUCCEEDED(activation_hr_))
                {
                    IAudioClient* client = nullptr;
                    HRESULT hr_qi = unknown->QueryInterface(__uuidof(IAudioClient),
                                                            reinterpret_cast<void**>(&client));
                    if(SUCCEEDED(hr_qi) && client != nullptr)
                    {
                        client_ = client;
                    }
                    else
                    {
                        activation_hr_ = hr_qi;
                    }
                }
                unknown->Release();
            }

            SetEvent(event_handle);
            return(S_OK);
        }

    private:
        LONG          ref_count = 1;
        HANDLE        event_handle = nullptr;
        HRESULT       activation_hr_ = E_PENDING;
        IAudioClient* client_ = nullptr;
    };

    /*-----------------------------------------------------*\
    | Open a single application's audio (process loopback)  |
    \*-----------------------------------------------------*/
    bool OpenProcessLoopback(DWORD pid,
                             std::string& name_out,
                             IAudioClient** client_out,
                             int& channels_out,
                             int& bits_out,
                             bool& is_float_out)
    {
        *client_out = nullptr;

        AUDIOCLIENT_ACTIVATION_PARAMS activation;
        ZeroMemory(&activation, sizeof(activation));
        activation.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
        activation.ProcessLoopbackParams.TargetProcessId = pid;
        activation.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;

        /*-------------------------------------------------*\
        | PropVariantClear() frees a VT_BLOB payload with   |
        | CoTaskMemFree, so the blob must be allocated with |
        | CoTaskMemAlloc (a stack buffer here corrupts the  |
        | heap when the PROPVARIANT is cleared).            |
        \*-----------------------------------------------------*/
        PROPVARIANT pv;
        PropVariantInit(&pv);
        pv.vt = VT_BLOB;
        pv.blob.cbSize = sizeof(activation);
        pv.blob.pBlobData = static_cast<BYTE*>(CoTaskMemAlloc(sizeof(activation)));
        if(pv.blob.pBlobData == nullptr)
        {
            return(false);
        }
        std::memcpy(pv.blob.pBlobData, &activation, sizeof(activation));

        ProcessLoopbackActivator* activator = new ProcessLoopbackActivator();
        IActivateAudioInterfaceAsyncOperation* operation = nullptr;
        HRESULT hr = E_FAIL;

        if(activator->event() != nullptr)
        {
            hr = ActivateAudioInterfaceAsync(L"VAD\\Process_Loopback",
                                             __uuidof(IAudioClient),
                                             &pv,
                                             activator,
                                             &operation);
        }

        bool ok = false;
        bool activation_finished = FAILED(hr) || operation == nullptr;

        if(SUCCEEDED(hr) && operation != nullptr)
        {
            if(WaitForSingleObject(activator->event(), 3000) == WAIT_OBJECT_0)
            {
                activation_finished = true;

                if(SUCCEEDED(activator->activation_result()))
                {
                    ComPtr<IAudioClient> client;
                    client.Attach(activator->TakeClient());

                    if(client)
                    {
                        WAVEFORMATEX fmt;
                        ZeroMemory(&fmt, sizeof(fmt));
                        fmt.wFormatTag      = WAVE_FORMAT_PCM;
                        fmt.nChannels       = 2;
                        fmt.nSamplesPerSec  = 48000;
                        fmt.wBitsPerSample  = 16;
                        fmt.nBlockAlign     = 4;
                        fmt.nAvgBytesPerSec = 48000 * 4;

                        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                                AUDCLNT_STREAMFLAGS_LOOPBACK
                                                | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
                                                | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                                1000000,
                                                0,
                                                &fmt,
                                                nullptr);
                        if(SUCCEEDED(hr))
                        {
                            *client_out  = client.Detach();
                            channels_out = 2;
                            bits_out     = 16;
                            is_float_out = false;
                            name_out     = "应用 PID " + std::to_string(pid);
                            ok = true;
                        }
                    }
                }
            }
        }

        if(operation != nullptr)
        {
            operation->Release();
        }
        activator->Release();

        /*-------------------------------------------------*\
        | Only release the blob once the async activation   |
        | is finished (or never started). If it timed out,  |
        | leaving 12 bytes behind is safer than freeing     |
        | memory the activation might still reference.      |
        \*-----------------------------------------------------*/
        if(activation_finished)
        {
            PropVariantClear(&pv);
        }

        return(ok);
    }

    /*-----------------------------------------------------*\
    | Open a playback (loopback) or capture endpoint        |
    \*-----------------------------------------------------*/
    bool OpenDeviceEndpoint(const std::string& wanted_id,
                            std::string& name_out,
                            IAudioClient** client_out,
                            int& channels_out,
                            int& bits_out,
                            bool& is_float_out)
    {
        *client_out = nullptr;

        ComPtr<IMMDeviceEnumerator> enumerator;
        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator),
                                      nullptr,
                                      CLSCTX_ALL,
                                      __uuidof(IMMDeviceEnumerator),
                                      enumerator.PutVoid());
        if(FAILED(hr) || !enumerator)
        {
            return(false);
        }

        ComPtr<IMMDevice> device;
        bool is_capture = false;

        if(wanted_id.empty())
        {
            hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, device.Put());
            if(FAILED(hr) || !device)
            {
                return(false);
            }
        }
        else
        {
            const EDataFlow flows[2] = { eRender, eCapture };

            for(EDataFlow flow : flows)
            {
                ComPtr<IMMDeviceCollection> collection;
                if(FAILED(enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, collection.Put()))
                   || !collection)
                {
                    continue;
                }

                UINT count = 0;
                collection->GetCount(&count);
                for(UINT i = 0; i < count && !device; i++)
                {
                    ComPtr<IMMDevice> candidate;
                    if(FAILED(collection->Item(i, candidate.Put())) || !candidate)
                    {
                        continue;
                    }
                    if(GetDeviceId(candidate.Get()) == wanted_id)
                    {
                        is_capture = (flow == eCapture);
                        device.Attach(candidate.Detach());
                    }
                }

                if(device)
                {
                    break;
                }
            }

            if(!device)
            {
                /*-----------------------------------------*\
                | Selected device vanished: fall back to the |
                | current default playback device.           |
                \*-----------------------------------------*/
                hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, device.Put());
                if(FAILED(hr) || !device)
                {
                    return(false);
                }
                is_capture = false;
            }
        }

        name_out = GetFriendlyName(device.Get());
        if(name_out.empty())
        {
            name_out = "(unknown device)";
        }

        ComPtr<IAudioClient> client;
        hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, client.PutVoid());
        if(FAILED(hr) || !client)
        {
            return(false);
        }

        WAVEFORMATEX* raw_format = nullptr;
        hr = client->GetMixFormat(&raw_format);
        if(FAILED(hr) || raw_format == nullptr)
        {
            return(false);
        }

        struct CoTaskMemDeleter
        {
            void operator()(void* p) const { CoTaskMemFree(p); }
        };
        std::unique_ptr<WAVEFORMATEX, CoTaskMemDeleter> mix_format(raw_format);

        int channels = raw_format->nChannels > 0 ? static_cast<int>(raw_format->nChannels) : 2;
        int bits = raw_format->wBitsPerSample;
        bool is_float = (raw_format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT);

        if(raw_format->wFormatTag == WAVE_FORMAT_EXTENSIBLE && raw_format->cbSize >= 22)
        {
            const WAVEFORMATEXTENSIBLE* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(raw_format);
            is_float = (ext->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);
            bits = ext->Samples.wValidBitsPerSample ? ext->Samples.wValidBitsPerSample
                                                    : raw_format->wBitsPerSample;
        }
        if(bits == 0)
        {
            bits = 32;
        }

        DWORD flags = is_capture ? 0 : AUDCLNT_STREAMFLAGS_LOOPBACK;
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 0, 0, raw_format, nullptr);
        if(FAILED(hr))
        {
            return(false);
        }

        *client_out  = client.Detach();
        channels_out = channels;
        bits_out     = bits;
        is_float_out = is_float;
        return(true);
    }

    /*-----------------------------------------------------*\
    | A live capture stream (client + capture service)      |
    \*-----------------------------------------------------*/
    struct CaptureStream
    {
        ComPtr<IAudioClient>        audio;
        ComPtr<IAudioCaptureClient> capture;
        int                         channels = 2;
        int                         bits     = 32;
        bool                        is_float = true;

        bool IsOpen() const
        {
            return(audio && capture);
        }

        void Close()
        {
            if(audio)
            {
                audio->Stop();
            }
            capture.Reset();
            audio.Reset();
        }

        bool Open(const std::string& source_id, std::string& name_out)
        {
            Close();

            IAudioClient* raw = nullptr;
            bool ok = false;
            DWORD app_pid = 0;

            if(ParseAppSource(source_id, app_pid))
            {
                ok = OpenProcessLoopback(app_pid, name_out, &raw, channels, bits, is_float);
            }
            else
            {
                ok = OpenDeviceEndpoint(source_id, name_out, &raw, channels, bits, is_float);
            }

            if(!ok || raw == nullptr)
            {
                return(false);
            }
            audio.Attach(raw);

            HRESULT hr = audio->GetService(__uuidof(IAudioCaptureClient), capture.PutVoid());
            if(FAILED(hr) || !capture)
            {
                Close();
                return(false);
            }

            hr = audio->Start();
            if(FAILED(hr))
            {
                Close();
                return(false);
            }
            return(true);
        }
    };

    /*-----------------------------------------------------*\
    | Accumulate sum-of-squares for one PCM packet          |
    \*-----------------------------------------------------*/
    void AccumulateRms(const BYTE* data,
                       UINT32 frames,
                       DWORD flags,
                       int channels,
                       int bits,
                       bool is_float,
                       double& sum_sq,
                       double& sample_cnt)
    {
        const double samples = static_cast<double>(frames) * channels;
        if(samples <= 0.0)
        {
            return;
        }

        if((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0 || data == nullptr)
        {
            /* Silent packet still counts toward the average -> RMS drops to 0 */
            sample_cnt += samples;
            return;
        }

        if(is_float)
        {
            const float* p = reinterpret_cast<const float*>(data);
            for(long long i = 0; i < static_cast<long long>(samples); i++)
            {
                double v = static_cast<double>(p[i]);
                sum_sq += v * v;
            }
        }
        else if(bits == 16)
        {
            const short* p = reinterpret_cast<const short*>(data);
            for(long long i = 0; i < static_cast<long long>(samples); i++)
            {
                double v = static_cast<double>(p[i]) / 32768.0;
                sum_sq += v * v;
            }
        }
        else
        {
            const int* p = reinterpret_cast<const int*>(data);
            for(long long i = 0; i < static_cast<long long>(samples); i++)
            {
                double v = static_cast<double>(p[i]) / 2147483648.0;
                sum_sq += v * v;
            }
        }
        sample_cnt += samples;
    }
}

/*---------------------------------------------------------*\
| AudioCapture                                               |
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

void AudioCapture::SetSourceId(const std::string& id)
{
    std::lock_guard<std::mutex> lock(src_mutex);
    if(source_id == id)
    {
        return;
    }
    source_id = id;
    restart_gen++;
}

std::string AudioCapture::GetSourceId()
{
    std::lock_guard<std::mutex> lock(src_mutex);
    return(source_id);
}

void AudioCapture::Refresh()
{
    std::lock_guard<std::mutex> lock(src_mutex);
    restart_gen++;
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

/*---------------------------------------------------------*\
| Enumerate sources:                                         |
|   render endpoints (loopback), capture endpoints, and      |
|   running applications that own an audio session           |
\*---------------------------------------------------------*/
std::vector<AudioSourceInfo> AudioCapture::ListSources()
{
    std::vector<AudioSourceInfo> out;

    ComInit com;
    if(!com.ok())
    {
        return(out);
    }

    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator),
                                  nullptr,
                                  CLSCTX_ALL,
                                  __uuidof(IMMDeviceEnumerator),
                                  enumerator.PutVoid());
    if(FAILED(hr) || !enumerator)
    {
        return(out);
    }

    std::string default_render_id;
    {
        ComPtr<IMMDevice> def;
        if(SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, def.Put())) && def)
        {
            default_render_id = GetDeviceId(def.Get());
        }
    }

    /*-----------------------------------------------------*\
    | Render endpoints (loopback = what you actually hear)   |
    \*-----------------------------------------------------*/
    ComPtr<IMMDeviceCollection> render_coll;
    if(SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, render_coll.Put()))
       && render_coll)
    {
        UINT count = 0;
        render_coll->GetCount(&count);
        for(UINT i = 0; i < count; i++)
        {
            ComPtr<IMMDevice> dev;
            if(FAILED(render_coll->Item(i, dev.Put())) || !dev)
            {
                continue;
            }
            AudioSourceInfo info;
            info.kind       = 0;
            info.name       = GetFriendlyName(dev.Get());
            info.id         = GetDeviceId(dev.Get());
            info.is_default = (!info.id.empty() && info.id == default_render_id);
            if(!info.id.empty())
            {
                out.push_back(info);
            }
        }
    }

    /*-----------------------------------------------------*\
    | Capture endpoints (microphones / line-in)              |
    \*-----------------------------------------------------*/
    ComPtr<IMMDeviceCollection> capture_coll;
    if(SUCCEEDED(enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, capture_coll.Put()))
       && capture_coll)
    {
        UINT count = 0;
        capture_coll->GetCount(&count);
        for(UINT i = 0; i < count; i++)
        {
            ComPtr<IMMDevice> dev;
            if(FAILED(capture_coll->Item(i, dev.Put())) || !dev)
            {
                continue;
            }
            AudioSourceInfo info;
            info.kind = 1;
            info.name = GetFriendlyName(dev.Get());
            info.id   = GetDeviceId(dev.Get());
            if(!info.id.empty())
            {
                out.push_back(info);
            }
        }
    }

    /*-----------------------------------------------------*\
    | Applications with an audio session, across all active  |
    | render endpoints. Deduplicated by executable name so   |
    | multi-process apps appear once.                        |
    \*-----------------------------------------------------*/
    std::map<std::string, AudioSourceInfo> apps;

    if(render_coll)
    {
        UINT count = 0;
        render_coll->GetCount(&count);
        for(UINT i = 0; i < count; i++)
        {
            ComPtr<IMMDevice> dev;
            if(FAILED(render_coll->Item(i, dev.Put())) || !dev)
            {
                continue;
            }

            ComPtr<IAudioSessionManager2> mgr;
            if(FAILED(dev->Activate(__uuidof(IAudioSessionManager2),
                                    CLSCTX_ALL,
                                    nullptr,
                                    mgr.PutVoid()))
               || !mgr)
            {
                continue;
            }

            ComPtr<IAudioSessionEnumerator> sessions;
            if(FAILED(mgr->GetSessionEnumerator(sessions.Put())) || !sessions)
            {
                continue;
            }

            int session_count = 0;
            if(FAILED(sessions->GetCount(&session_count)))
            {
                continue;
            }

            for(int s = 0; s < session_count; s++)
            {
                ComPtr<IAudioSessionControl> ctl;
                if(FAILED(sessions->GetSession(s, ctl.Put())) || !ctl)
                {
                    continue;
                }

                ComPtr<IAudioSessionControl2> ctl2;
                if(FAILED(ctl->QueryInterface(__uuidof(IAudioSessionControl2), ctl2.PutVoid()))
                   || !ctl2)
                {
                    continue;
                }

                DWORD pid = 0;
                if(FAILED(ctl2->GetProcessId(&pid)) || pid == 0)
                {
                    continue;
                }

                std::string exe = GetProcessNameUtf8(static_cast<unsigned int>(pid));
                if(exe.empty())
                {
                    continue;
                }

                std::string id = "appname:" + ToLowerAscii(exe);
                if(apps.find(id) != apps.end())
                {
                    continue;
                }

                AudioSourceInfo info;
                info.kind    = 2;
                info.app_pid = static_cast<unsigned int>(pid);
                info.name    = exe;
                info.id      = id;
                apps[id]     = info;
            }
        }
    }

    for(const auto& kv : apps)
    {
        out.push_back(kv.second);
    }

    return(out);
}

/*---------------------------------------------------------*\
| Leaf exe name for a process id (e.g. "cloudmusic.exe")     |
\*---------------------------------------------------------*/
std::string AudioCapture::GetProcessNameUtf8(unsigned int pid)
{
    std::string name;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if(h != nullptr)
    {
        wchar_t path[MAX_PATH] = L"";
        DWORD size = MAX_PATH;
        if(QueryFullProcessImageNameW(h, 0, path, &size))
        {
            std::string full = WideToUtf8(path);
            size_t slash = full.find_last_of("\\/");
            name = (slash == std::string::npos) ? full : full.substr(slash + 1);
        }
        CloseHandle(h);
    }
    return(name);
}

/*---------------------------------------------------------*\
| Capture thread                                             |
\*---------------------------------------------------------*/
void AudioCapture::ThreadMain()
{
    ComInit com;

    CaptureStream stream;

    auto set_device_name = [this](const std::string& name)
    {
        std::lock_guard<std::mutex> lock(dev_mutex);
        device_name = name;
    };

    auto set_rms = [this](float value)
    {
        std::lock_guard<std::mutex> lock(rms_mutex);
        latest_rms = value;
    };

    unsigned int seen_gen = 0;
    std::string current_id;
    {
        std::lock_guard<std::mutex> lock(src_mutex);
        seen_gen = restart_gen;
        current_id = source_id;
    }

    DWORD current_app_pid = 0;      /* resolved pid for "appname:<exe>" sources */

    bool open_attempted = false;
    auto last_attempt = std::chrono::steady_clock::now();
    auto last_alive_check = std::chrono::steady_clock::now();

    double sum_sq = 0.0;
    double sample_cnt = 0.0;

    while(running)
    {
        /*-------------------------------------------------*\
        | Source changed from the UI (or Refresh()): reopen   |
        \*-----------------------------------------------------*/
        {
            unsigned int gen;
            std::string id;
            {
                std::lock_guard<std::mutex> lock(src_mutex);
                gen = restart_gen;
                id  = source_id;
            }
            if(gen != seen_gen)
            {
                seen_gen = gen;
                current_id = id;
                current_app_pid = 0;
                stream.Close();
                open_attempted = false;
                sum_sq = 0.0;
                sample_cnt = 0.0;
                set_rms(0.0f);
            }
        }

        /*-------------------------------------------------*\
        | Open (or retry opening) the selected source         |
        \*-----------------------------------------------------*/
        if(!stream.IsOpen())
        {
            auto now = std::chrono::steady_clock::now();
            if(!open_attempted
               || (now - last_attempt) >= std::chrono::milliseconds(500))
            {
                open_attempted = true;
                last_attempt = now;

                DWORD app_pid = 0;
                std::string app_exe;
                bool app_by_pid  = ParseAppSource(current_id, app_pid);
                bool app_by_name = ParseAppNameSource(current_id, app_exe);
                bool app_ready   = true;
                std::string waiting_name;

                if(app_by_name)
                {
                    /*-----------------------------------------*\
                    | Resolve the exe name to the current process |
                    | (PID changes every time the app restarts).  |
                    \*-----------------------------------------*/
                    app_pid = FindAppPidByName(app_exe);
                    if(app_pid == 0 || !ProcessAlive(app_pid))
                    {
                        app_pid = 0;
                        current_app_pid = 0;
                        app_ready = false;
                        waiting_name = "应用 " + app_exe + "（未运行，等待启动）";
                    }
                    else
                    {
                        current_app_pid = app_pid;
                    }
                }
                else if(app_by_pid)
                {
                    if(!ProcessAlive(app_pid))
                    {
                        /*-----------------------------------------*\
                        | Process loopback activation succeeds even  |
                        | for a dead pid, so check before opening.   |
                        \*-----------------------------------------*/
                        app_ready = false;
                        waiting_name = "(应用已退出，等待重新打开)";
                    }
                }

                if(!app_ready)
                {
                    stream.Close();
                    set_device_name(waiting_name);
                    set_rms(0.0f);
                }
                else
                {
                    std::string name;
                    if(stream.Open(current_id, name))
                    {
                        if(app_by_name)
                        {
                            std::string display = GetProcessNameUtf8(static_cast<unsigned int>(app_pid));
                            if(display.empty())
                            {
                                display = app_exe;
                            }
                            name = "应用 " + display + "（PID " + std::to_string(app_pid) + "）";
                        }
                        set_device_name(name);
                        last_alive_check = now;
                    }
                    else
                    {
                        stream.Close();
                        if(app_by_name)
                        {
                            set_device_name("应用 " + app_exe + "（采集失败，重试中）");
                        }
                        else if(app_by_pid)
                        {
                            set_device_name("(应用已退出，等待重新打开)");
                        }
                        else
                        {
                            set_device_name("(音频设备不可用)");
                        }
                        set_rms(0.0f);
                    }
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }

        /*-------------------------------------------------*\
        | For application sources, detect when the target     |
        | process exits and go back to waiting / re-resolve   |
        \*-----------------------------------------------------*/
        {
            DWORD app_pid = 0;
            std::string app_exe;
            bool app_by_pid  = ParseAppSource(current_id, app_pid);
            bool app_by_name = ParseAppNameSource(current_id, app_exe);

            if(app_by_pid || app_by_name)
            {
                auto now = std::chrono::steady_clock::now();
                if((now - last_alive_check) >= std::chrono::milliseconds(500))
                {
                    last_alive_check = now;
                    DWORD pid_to_check = app_by_name ? current_app_pid : app_pid;
                    if(pid_to_check == 0 || !ProcessAlive(pid_to_check))
                    {
                        stream.Close();
                        open_attempted = false;
                        current_app_pid = 0;
                        sum_sq = 0.0;
                        sample_cnt = 0.0;
                        set_rms(0.0f);
                        set_device_name(app_by_name
                                        ? ("应用 " + app_exe + "（未运行，等待启动）")
                                        : "(应用已退出，等待重新打开)");
                        continue;
                    }
                }
            }
        }

        /*-------------------------------------------------*\
        | Drain all queued packets                            |
        \*-----------------------------------------------------*/
        bool stream_broken = false;
        bool drained_any = false;

        for(;;)
        {
            UINT32 packet_frames = 0;
            HRESULT hr = stream.capture->GetNextPacketSize(&packet_frames);
            if(FAILED(hr))
            {
                stream_broken = true;
                break;
            }
            if(packet_frames == 0)
            {
                break;
            }

            BYTE* data = nullptr;
            UINT32 frames_avail = 0;
            DWORD flags = 0;

            hr = stream.capture->GetBuffer(&data, &frames_avail, &flags, nullptr, nullptr);
            if(FAILED(hr))
            {
                stream_broken = true;
                break;
            }

            AccumulateRms(data,
                          frames_avail,
                          flags,
                          stream.channels,
                          stream.bits,
                          stream.is_float,
                          sum_sq,
                          sample_cnt);
            drained_any = true;

            hr = stream.capture->ReleaseBuffer(frames_avail);
            if(FAILED(hr))
            {
                stream_broken = true;
                break;
            }
        }

        if(stream_broken)
        {
            stream.Close();
            open_attempted = false;
            sum_sq = 0.0;
            sample_cnt = 0.0;
            set_rms(0.0f);
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            continue;
        }

        if(sample_cnt > 0.0)
        {
            set_rms(static_cast<float>(std::sqrt(sum_sq / sample_cnt)));
            sum_sq = 0.0;
            sample_cnt = 0.0;
        }
        else
        {
            /*-------------------------------------------------*\
            | No new data: let the loudness fall toward zero    |
            \*-----------------------------------------------------*/
            std::lock_guard<std::mutex> lock(rms_mutex);
            latest_rms *= 0.55f;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(drained_any ? 15 : 10));
    }

    stream.Close();
}
