#include "engine.h"
#include "../capture/capture.h"
#include "../shared/frames.h"
#include <mfapi.h>
#include <mfvirtualcamera.h>
#include <wrl/client.h>
#include <thread>

namespace {
constexpr wchar_t sourceId[] = L"{34ADCB99-4FA2-4F60-83E2-3A803C1DBBA3}";
constexpr wchar_t registration[] =
    L"SOFTWARE\\Classes\\CLSID\\{34ADCB99-4FA2-4F60-83E2-3A803C1DBBA3}\\InprocServer32";
}

// The WinRT capture session belongs to the tray thread. Camera registration
// and shutdown run in an MTA, as required by the Windows camera privacy UI.
struct Engine::Session {
    GUID channel{};
    bool uhd = false;
    FrameWriter writer;
    ScreenCapture capture;
    HANDLE ready = nullptr, stop = nullptr;
    HRESULT result = E_FAIL;
    std::thread media;

    HRESULT Begin(HWND window, HMONITOR display, HWND notify, UINT failureMessage,
                  bool use4K, present::Scene* scene) {
        uhd = use4K;
        wchar_t dll[MAX_PATH]{};
        DWORD bytes = sizeof(dll);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, registration, nullptr, RRF_RT_REG_SZ,
                         nullptr, dll, &bytes) != ERROR_SUCCESS ||
            GetFileAttributesW(dll) == INVALID_FILE_ATTRIBUTES)
            return REGDB_E_CLASSNOTREG;
        HRESULT hr = CoCreateGuid(&channel);
        if (FAILED(hr)) return hr;
        ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ready) return HRESULT_FROM_WIN32(GetLastError());
        stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!stop) return HRESULT_FROM_WIN32(GetLastError());
        hr = writer.Open(channel, uhd);
        if (FAILED(hr)) return hr;
        media = std::thread(&Session::Register, this);
        if (WaitForSingleObject(ready, INFINITE) != WAIT_OBJECT_0)
            return HRESULT_FROM_WIN32(GetLastError());
        if (FAILED(result)) return result;
        return capture.Start(window, display, writer, notify, failureMessage, scene);
    }

    void Register() {
        HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        HRESULT mf = FAILED(com) ? com : MFStartup(MF_VERSION);
        Microsoft::WRL::ComPtr<IMFVirtualCamera> camera;
        HRESULT hr = mf;
        if (SUCCEEDED(hr))
            hr = MFCreateVirtualCamera(MFVirtualCameraType_SoftwareCameraSource,
               MFVirtualCameraLifetime_Session, MFVirtualCameraAccess_CurrentUser,
               L"ScreenCam", sourceId, nullptr, 0, &camera);
        if (SUCCEEDED(hr)) hr = camera->SetGUID(SCREENCAM_CHANNEL, channel);
        if (SUCCEEDED(hr)) hr = camera->SetUINT32(SCREENCAM_UHD, uhd ? 1 : 0);
        if (SUCCEEDED(hr)) hr = camera->Start(nullptr);
        result = hr;
        SetEvent(ready);
        if (SUCCEEDED(hr)) {
            WaitForSingleObject(stop, INFINITE);
            camera->Stop();
        }
        if (camera) {
            camera->Shutdown();
            camera.Reset();
        }
        if (SUCCEEDED(mf)) MFShutdown();
        if (SUCCEEDED(com)) CoUninitialize();
    }

    ~Session() {
        capture.Stop();
        writer.Close();
        if (stop) SetEvent(stop);
        if (media.joinable()) media.join();
        if (stop) CloseHandle(stop);
        if (ready) CloseHandle(ready);
    }
};

Engine::Engine() = default;
Engine::~Engine() = default;

HRESULT Engine::Start(HWND window, HMONITOR display, HWND notify, UINT failureMessage,
                      bool uhd, present::Scene* scene) {
    if ((window == nullptr) == (display == nullptr) || !notify || !failureMessage) return E_INVALIDARG;
    if (session_) return HRESULT_FROM_WIN32(ERROR_BUSY);
    try {
        auto session = std::make_unique<Session>();
        HRESULT hr = session->Begin(window, display, notify, failureMessage, uhd, scene);
        if (SUCCEEDED(hr)) session_ = std::move(session);
        return hr;
    } catch (...) { return E_OUTOFMEMORY; }
}

void Engine::Stop() { session_.reset(); }
