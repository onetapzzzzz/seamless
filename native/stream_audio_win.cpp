#define UNICODE
#define NOMINMAX
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmsystem.h>
#include <new>
#include "window_stream.h"

// The activation payload layout is documented by audioclientactivationparams.h;
// MinGW versions without that header still expose ActivateAudioInterfaceAsync.
struct ProcessLoopbackParams {
    UINT32 activationType, targetProcess, mode;
};
struct Activation final : IActivateAudioInterfaceCompletionHandler {
    LONG refs = 1;
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    IAudioClient *client = nullptr;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (!IsEqualIID(id, IID_IUnknown) &&
            !IsEqualIID(id, __uuidof(IActivateAudioInterfaceCompletionHandler)) &&
            !IsEqualIID(id, __uuidof(IAgileObject)))
            return E_NOINTERFACE;
        *out = static_cast<IActivateAudioInterfaceCompletionHandler *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG n = InterlockedDecrement(&refs);
        if (!n) {
            if (client)
                client->Release();
            CloseHandle(ready);
            this->~Activation();
            free(this);
        }
        return n;
    }
    HRESULT STDMETHODCALLTYPE
    ActivateCompleted(IActivateAudioInterfaceAsyncOperation *op) override {
        HRESULT hr;
        IUnknown *result = nullptr;
        if (SUCCEEDED(op->GetActivateResult(&hr, &result)) && SUCCEEDED(hr) && result)
            result->QueryInterface(__uuidof(IAudioClient), (void **)&client);
        if (result)
            result->Release();
        SetEvent(ready);
        return S_OK;
    }
};
struct AudioRoute {
    IAudioClient *client;
    IAudioCaptureClient *capture;
};
extern "C" AudioRoute *stream_audio_open(uint32_t pid) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return nullptr;
    void *storage = malloc(sizeof(Activation));
    auto cb = storage ? new (storage) Activation : nullptr;
    IActivateAudioInterfaceAsyncOperation *op = nullptr;
    AudioRoute *route = nullptr;
    ProcessLoopbackParams params = {1, pid, 0};
    PROPVARIANT arg = {};
    arg.vt = VT_BLOB;
    arg.blob.cbSize = sizeof(params);
    arg.blob.pBlobData = (BYTE *)&params;
    if (cb && cb->ready &&
        SUCCEEDED(ActivateAudioInterfaceAsync(L"VAD\\Process_Loopback", __uuidof(IAudioClient),
                                              &arg, cb, &op)) &&
        WaitForSingleObject(cb->ready, 3000) == WAIT_OBJECT_0 && cb->client) {
        WAVEFORMATEX fmt = {WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0};
        IAudioCaptureClient *capture = nullptr;
        if (SUCCEEDED(cb->client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                             AUDCLNT_STREAMFLAGS_LOOPBACK |
                                                 AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM,
                                             2000000, 0, &fmt, nullptr)) &&
            SUCCEEDED(cb->client->GetService(__uuidof(IAudioCaptureClient), (void **)&capture)) &&
            SUCCEEDED(cb->client->Start())) {
            route = (AudioRoute *)malloc(sizeof(AudioRoute));
            if (route)
                *route = {cb->client, capture};
            if (route) {
                cb->client->AddRef();
                capture = nullptr;
            }
        }
        if (capture)
            capture->Release();
    }
    if (op)
        op->Release();
    if (cb)
        cb->Release();
    if (!route)
        CoUninitialize();
    return route;
}
extern "C" int stream_audio_read(AudioRoute *r, uint8_t *pcm, int cap, int *rate) {
    *rate = 48000;
    int n = 0;
    UINT32 frames = 0;
    while (SUCCEEDED(r->capture->GetNextPacketSize(&frames)) && frames) {
        BYTE *data = nullptr;
        DWORD flags = 0;
        if (FAILED(r->capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr)))
            break;
        int bytes = (int)frames * 4;
        if (bytes > 0 && bytes <= cap) {
            if (n + bytes > cap)
                n = 0;
            if (flags & AUDCLNT_BUFFERFLAGS_SILENT)
                memset(pcm + n, 0, bytes);
            else
                memcpy(pcm + n, data, bytes);
            n += bytes;
        }
        r->capture->ReleaseBuffer(frames);
    }
    return n;
}
extern "C" void stream_audio_close(AudioRoute *r) {
    r->client->Stop();
    r->capture->Release();
    r->client->Release();
    free(r);
    CoUninitialize();
}
struct Speaker {
    HWAVEOUT out;
    int rate;
    WAVEHDR packets[5];
};
static void reset(Speaker *s) {
    if (!s->out)
        return;
    waveOutReset(s->out);
    for (auto &p : s->packets)
        if (p.lpData) {
            waveOutUnprepareHeader(s->out, &p, sizeof(p));
            free(p.lpData);
            p = {};
        }
    waveOutClose(s->out);
    s->out = nullptr;
}
static bool configure(Speaker *s, int rate) {
    reset(s);
    WAVEFORMATEX f = {WAVE_FORMAT_PCM, 2, (DWORD)rate, (DWORD)rate * 4, 4, 16, 0};
    if (waveOutOpen(&s->out, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR)
        return false;
    s->rate = rate;
    return true;
}
extern "C" void *stream_speaker() {
    auto s = (Speaker *)calloc(1, sizeof(Speaker));
    if (s && !configure(s, 48000)) {
        free(s);
        return nullptr;
    }
    return s;
}
extern "C" void stream_play(void *raw, const uint8_t *pcm, int n, int rate) {
    auto s = (Speaker *)raw;
    if ((!s->out || rate != s->rate) && !configure(s, rate))
        return;
    for (auto &p : s->packets) {
        if (p.lpData && !(p.dwFlags & WHDR_DONE))
            continue;
        if (p.lpData) {
            waveOutUnprepareHeader(s->out, &p, sizeof(p));
            free(p.lpData);
            p = {};
        }
        p.lpData = (char *)malloc(n);
        if (!p.lpData)
            return;
        memcpy(p.lpData, pcm, n);
        p.dwBufferLength = n;
        if (waveOutPrepareHeader(s->out, &p, sizeof(p)) != MMSYSERR_NOERROR ||
            waveOutWrite(s->out, &p, sizeof(p)) != MMSYSERR_NOERROR) {
            waveOutUnprepareHeader(s->out, &p, sizeof(p));
            free(p.lpData);
            p = {};
        }
        return;
    }
}
extern "C" void stream_speaker_close(void *raw) {
    auto s = (Speaker *)raw;
    reset(s);
    free(s);
}
