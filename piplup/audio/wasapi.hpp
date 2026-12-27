// piplup - sound output on Windows (WASAPI, shared with other programs). No public API: see audio.hpp.
//
// To port, write one file like this with the three functions at the end. Its thread calls pip__mix for as many frames as
// the sound card has room for: stereo floats, 48000 per second.
#if defined(PIP_IMPLEMENTATION) && !defined(PIP_WASAPI_IMPL)
#define PIP_WASAPI_IMPL
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <avrt.h>
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "avrt.lib")

static struct {
    std::thread thread;
    std::atomic<bool> quit, moved;          // moved: another device became the default one, like headphones plugged in
} pip__out;

// Windows calls this when devices come and go.
struct pip__device_watch : IMMNotificationClient {
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eRender && role == eConsole) pip__out.moved = true;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
    // It lives as long as the thread, so nobody has to count who uses it.
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        bool known = id == __uuidof(IUnknown) || id == __uuidof(IMMNotificationClient);
        *out = known ? this : nullptr;
        return known ? S_OK : E_NOINTERFACE;
    }
};

template <typename T> static void pip__release(T*& thing) { if (thing) thing->Release(); thing = nullptr; }

// Plays on the default device until it goes away, another becomes the default, or the program ends. False if it never began.
static bool pip__play_on_device(IMMDeviceEnumerator* devices, HANDLE wants_more) {
    IMMDevice* device = nullptr;
    IAudioClient* client = nullptr;
    IAudioRenderClient* render = nullptr;
    WAVEFORMATEX format = { .wFormatTag = WAVE_FORMAT_IEEE_FLOAT, .nChannels = 2, .nSamplesPerSec = PIP__AUDIO_RATE,
                            .nAvgBytesPerSec = PIP__AUDIO_RATE * 8, .nBlockAlign = 8, .wBitsPerSample = 32 };
    UINT32 size = 0, filled = 0;
    BYTE* room;
    // Windows turns our 48000 Hz stereo into whatever the device runs at. A length of 0 is the shortest it can do, about 20 ms.
    bool began = SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device))
        && SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&client))
        && SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
                                        | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 0, 0, &format, nullptr))
        && SUCCEEDED(client->SetEventHandle(wants_more)) && SUCCEEDED(client->GetBufferSize(&size))
        && SUCCEEDED(client->GetService(__uuidof(IAudioRenderClient), (void**)&render)) && SUCCEEDED(client->Start());
    while (began && !pip__out.quit && !pip__out.moved) {
        if (FAILED(client->GetCurrentPadding(&filled))) break;      // the device is gone
        if (filled < size) {
            if (FAILED(render->GetBuffer(size - filled, &room))) break;
            pip__mix((float*)room, (int)(size - filled));
            render->ReleaseBuffer(size - filled, 0);
        }
        WaitForSingleObject(wants_more, 100);
    }
    if (began) client->Stop();
    pip__release(render);
    pip__release(client);
    pip__release(device);
    return began;
}

static void pip__audio_thread() {
    bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    DWORD task = 0;
    HANDLE priority = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);     // before other programs, so that a busy computer does not break the sound up
    HANDLE wants_more = CreateEventW(nullptr, false, false, nullptr);
    IMMDeviceEnumerator* devices = nullptr;
    pip__device_watch watch;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&devices))) devices = nullptr;
    if (devices) devices->RegisterEndpointNotificationCallback(&watch);
    bool told = false;
    while (!pip__out.quit) {
        pip__out.moved = false;
        if (devices && pip__play_on_device(devices, wants_more)) continue;
        if (!told) pip_log("piplup: no sound card can be used, so sounds play unheard until there is one");
        told = true;
        // Mixes for nobody, at the usual speed, so that sounds end when they should. Looks for a device once a second.
        float unheard[PIP__MIX_BLOCK * 2];
        auto next = std::chrono::steady_clock::now();
        for (int i = 0; i < 100 && !pip__out.quit && !pip__out.moved; i++) {
            pip__mix(unheard, PIP__MIX_BLOCK);
            std::this_thread::sleep_until(next += std::chrono::milliseconds(10));
        }
    }
    if (devices) devices->UnregisterEndpointNotificationCallback(&watch);
    pip__release(devices);
    CloseHandle(wants_more);
    if (priority) AvRevertMmThreadCharacteristics(priority);
    if (com) CoUninitialize();
}

static bool pip__audio_device_running() { return pip__out.thread.joinable(); }
static void pip__start_audio_device() {
    if (!pip__audio_device_running()) { pip__out.quit = false; pip__out.thread = std::thread(pip__audio_thread); }
}
static void pip__stop_audio_device() {
    pip__out.quit = true;
    if (pip__audio_device_running()) pip__out.thread.join();
}

#endif // PIP_WASAPI_IMPL
