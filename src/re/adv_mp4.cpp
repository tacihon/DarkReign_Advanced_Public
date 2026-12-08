#include "adv_mp4.h"

#include "video.h"

#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#include <mfapi.h>
#pragma warning(disable : 4996) // MFPlay is marked "legacy" but ships with every Windows 7+
#include <mfplay.h>

#include <SDL3/SDL.h>

#include <atomic>
#include <string>

namespace dk::adv {
namespace {

class Callback final : public IMFPMediaPlayerCallback {
public:
    std::atomic<bool> ended{false};
    std::atomic<bool> failed{false};

    STDMETHODIMP QueryInterface(REFIID riid, void** object) override {
        if (!object) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFPMediaPlayerCallback)) {
            *object = static_cast<IMFPMediaPlayerCallback*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++references_; }
    STDMETHODIMP_(ULONG) Release() override { return --references_; } // lives on the stack

    void STDMETHODCALLTYPE OnMediaPlayerEvent(MFP_EVENT_HEADER* header) override {
        if (!header) return;
        if (FAILED(header->hrEvent)) failed = true;
        if (header->eEventType == MFP_EVENT_TYPE_PLAYBACK_ENDED || header->eEventType == MFP_EVENT_TYPE_ERROR) ended = true;
    }

private:
    std::atomic<ULONG> references_{1};
};

std::wstring widen(const char* text) {
    const int length = MultiByteToWideChar(CP_ACP, 0, text, -1, nullptr, 0);
    if (length <= 0) return {};
    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_ACP, 0, text, -1, wide.data(), length);
    wide.resize(static_cast<std::size_t>(length - 1));
    return wide;
}

} // namespace

bool PlayMp4(const char* path, bool (*interrupted)()) {
    const DWORD attributes = GetFileAttributesA(path);
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    auto* window = static_cast<HWND>(Video_NativeWindow());
    if (!window) return false;
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        if (com) CoUninitialize();
        return false;
    }
    Callback callback;
    IMFPMediaPlayer* player = nullptr;
    const auto wide = widen(path);
    bool played = false;
    if (SUCCEEDED(MFPCreateMediaPlayer(wide.c_str(), TRUE, 0, &callback, window, &player)) && player) {
        played = true;
        RECT previous{};
        while (!callback.ended && !callback.failed) {
            if (interrupted && interrupted()) break;
            RECT client{};
            GetClientRect(window, &client);
            if (!EqualRect(&client, &previous)) {
                previous = client;
                player->UpdateVideo();
            }
            SDL_Delay(5);
        }
        if (callback.failed) played = false;
        player->Stop();
        player->Shutdown();
        player->Release();
        InvalidateRect(window, nullptr, TRUE);
    }
    MFShutdown();
    if (com) CoUninitialize();
    return played;
}

} // namespace dk::adv

#else

namespace dk::adv {
bool PlayMp4(const char*, bool (*)()) { return false; }
} // namespace dk::adv

#endif
