// Native integration test. Runs the exact in-proc server without COM registry
// entries, camera access, capture permissions, or a call to MFCreateVirtualCamera.
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <ks.h>
#include <ksmedia.h>
#include <ksproxy.h>
#include <wrl/client.h>
#include <cstdio>
#include <vector>
#include "../shared/frames.h"

using Microsoft::WRL::ComPtr;
#define CHECK(expr) do { HRESULT hr_ = (expr); if (FAILED(hr_)) { \
    std::fprintf(stderr, "Line %d: %s failed (0x%08lx)\n", __LINE__, #expr, hr_); return hr_; } } while (0)
#define EXPECT(expr) CHECK((expr) ? S_OK : E_FAIL)

static HRESULT Next(IMFMediaEventGenerator* queue, MediaEventType expected, IUnknown** value = nullptr) {
    const auto deadline = GetTickCount64() + 5000;
    ComPtr<IMFMediaEvent> event;
    while (true) {
        HRESULT hr = queue->GetEvent(MF_EVENT_FLAG_NO_WAIT, &event);
        if (hr != MF_E_NO_EVENTS_AVAILABLE) {
            CHECK(hr);
            break;
        }
        if (GetTickCount64() > deadline) return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        Sleep(1);
    }
    MediaEventType type;
    HRESULT status;
    CHECK(event->GetType(&type));
    CHECK(event->GetStatus(&status));
    CHECK(status);
    EXPECT(type == expected);
    if (value) {
        PROPVARIANT data{};
        CHECK(event->GetValue(&data));
        if (data.vt != VT_UNKNOWN || !data.punkVal) {
            PropVariantClear(&data);
            return E_UNEXPECTED;
        }
        *value = data.punkVal; // transfer ownership
    }
    return S_OK;
}

static HRESULT TestMode(IMFMediaSourceEx* source, DWORD index, FrameWriter& writer, bool connected) {
    ComPtr<IMFPresentationDescriptor> presentation;
    ComPtr<IMFStreamDescriptor> descriptor;
    ComPtr<IMFMediaTypeHandler> handler;
    ComPtr<IMFMediaType> type;
    BOOL enabled = FALSE;
    CHECK(source->CreatePresentationDescriptor(&presentation));
    CHECK(presentation->GetStreamDescriptorByIndex(0, &enabled, &descriptor));
    EXPECT(enabled);
    CHECK(descriptor->GetMediaTypeHandler(&handler));
    DWORD count;
    CHECK(handler->GetMediaTypeCount(&count));
    EXPECT(count == 3);
    CHECK(handler->GetMediaTypeByIndex(index, &type));
    CHECK(handler->SetCurrentMediaType(type.Get()));
    GUID subtype;
    UINT32 w, h, fps, denominator;
    CHECK(type->GetGUID(MF_MT_SUBTYPE, &subtype));
    CHECK(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &w, &h));
    CHECK(MFGetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, &fps, &denominator));
    EXPECT(subtype == MFVideoFormat_NV12);
    EXPECT(w == (index == 2 ? 1280u : 1920u) && h == (index == 2 ? 720u : 1080u));
    EXPECT(fps == (index == 0 ? 60u : 30u) && denominator == 1);
    PROPVARIANT start{};
    CHECK(presentation->DeselectStream(0));
    EXPECT(source->Start(presentation.Get(), nullptr, &start) == MF_E_MEDIA_SOURCE_NO_STREAMS_SELECTED);
    CHECK(presentation->SelectStream(0));
    CHECK(source->Start(presentation.Get(), nullptr, &start));
    ComPtr<IUnknown> obj;
    CHECK(Next(source, index ? MEUpdatedStream : MENewStream, &obj));
    CHECK(Next(source, MESourceStarted));
    ComPtr<IMFMediaStream2> stream;
    CHECK(obj.As(&stream));
    CHECK(Next(stream.Get(), MEStreamStarted));
    MF_STREAM_STATE state;
    CHECK(stream->GetStreamState(&state));
    EXPECT(state == MF_STREAM_STATE_RUNNING);

    constexpr UINT plane = 1920 * 1080;
    std::vector<BYTE> pixels(plane * 3 / 2, 91);
    memset(pixels.data() + plane, 173, plane / 2);
    ComPtr<IUnknown> token;
    CHECK(type.As(&token));
    if (connected) EXPECT(writer.Publish(pixels.data(), pixels.data() + plane, 1920, 1920));
    // Queue alternately tagged and untagged samples. Reuse pooled buffers.
    constexpr int frames = 10;
    for (int i = 0; i < frames; ++i) CHECK(stream->RequestSample(i % 2 ? nullptr : token.Get()));
    LONGLONG first = 0, last = 0;
    bool received = false;
    for (int i = 0; i < frames; ++i) {
        ComPtr<IUnknown> payload;
        CHECK(Next(stream.Get(), MEMediaSample, &payload));
        ComPtr<IMFSample> sample;
        CHECK(payload.As(&sample));
        ComPtr<IUnknown> attached;
        auto tokenResult = sample->GetUnknown(MFSampleExtension_Token, IID_PPV_ARGS(&attached));
        if (i % 2) EXPECT(tokenResult == MF_E_ATTRIBUTENOTFOUND);
        else EXPECT(SUCCEEDED(tokenResult) && attached.Get() == token.Get());
        LONGLONG timestamp, duration;
        CHECK(sample->GetSampleTime(&timestamp));
        CHECK(sample->GetSampleDuration(&duration));
        EXPECT(timestamp > last && duration == (10000000LL + fps / 2) / fps);
        if (!i) first = timestamp;
        last = timestamp;
        ComPtr<IMFMediaBuffer> buffer;
        CHECK(sample->GetBufferByIndex(0, &buffer));
        BYTE* data;
        DWORD length;
        CHECK(buffer->Lock(&data, nullptr, &length));
        const bool rightSize = length == w * h * 3 / 2;
        const bool live = rightSize && data[0] == 91 && data[w * h - 1] == 91 &&
                          data[w * h] == 173 && data[length - 1] == 173;
        const bool black = rightSize && data[0] == 16 && data[w * h - 1] == 16 &&
                           data[w * h] == 128 && data[length - 1] == 128;
        CHECK(buffer->Unlock());
        EXPECT(black || (connected && live));
        received |= live;
        if (connected) EXPECT(writer.Publish(pixels.data(), pixels.data() + plane, 1920, 1920));
    }
    EXPECT(received == connected);
    EXPECT(last - first > (frames - 1) * 7500000LL / fps);
    CHECK(source->Stop());
    CHECK(Next(stream.Get(), MEStreamStopped));
    CHECK(Next(source, MESourceStopped));
    EXPECT(stream->RequestSample(nullptr) == MF_E_INVALIDREQUEST);
    std::printf("NV12 %ux%u %u fps, measured %.1f, %s OK\n", w, h, fps,
                (frames - 1) * 10000000. / (last - first), connected ? "synthetic IPC" : "disconnected black");
    return S_OK;
}

// Exercise the asynchronous event path as a Media Foundation client would.
static HRESULT TestReader(IClassFactory* factory) {
    GUID channel;
    CHECK(CoCreateGuid(&channel));
    FrameWriter writer;
    CHECK(writer.Open(channel));
    std::vector<BYTE> pixels(1920 * 1080 * 3 / 2, 109);
    EXPECT(writer.Publish(pixels.data(), pixels.data() + 1920 * 1080, 1920, 1920));
    ComPtr<IMFActivate> activation;
    CHECK(factory->CreateInstance(nullptr, IID_PPV_ARGS(&activation)));
    CHECK(activation->SetGUID(SCREENCAM_CHANNEL, channel));
    ComPtr<IMFMediaSource> source;
    CHECK(activation->ActivateObject(IID_PPV_ARGS(&source)));
    ComPtr<IMFSourceReader> reader;
    CHECK(MFCreateSourceReaderFromMediaSource(source.Get(), nullptr, &reader));
    ComPtr<IMFMediaType> type;
    constexpr DWORD video = MF_SOURCE_READER_FIRST_VIDEO_STREAM;
    CHECK(reader->GetNativeMediaType(video, 0, &type));
    CHECK(reader->SetCurrentMediaType(video, nullptr, type.Get()));
    LONGLONG previous = 0;
    for (int i = 0; i < 10; ++i) {
        if (i == 5) {
            CHECK(reader->Flush(video));
            type.Reset();
            CHECK(reader->GetNativeMediaType(video, 2, &type));
            CHECK(reader->SetCurrentMediaType(video, nullptr, type.Get()));
        }
        ComPtr<IMFSample> sample;
        DWORD flags = 0;
        LONGLONG timestamp;
        CHECK(reader->ReadSample(video, 0, nullptr, &flags, &timestamp, &sample));
        EXPECT(sample && !(flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM)));
        EXPECT(i == 0 || timestamp > previous);
        previous = timestamp;
        ComPtr<IMFMediaBuffer> buffer;
        CHECK(sample->GetBufferByIndex(0, &buffer));
        BYTE* data;
        DWORD length;
        CHECK(buffer->Lock(&data, nullptr, &length));
        const bool ok = length == (i < 5 ? pixels.size() : 1280 * 720 * 3 / 2) &&
                        data[0] == 109 && data[length - 1] == 109;
        CHECK(buffer->Unlock());
        EXPECT(ok);
    }
    reader.Reset();
    source->Shutdown();
    std::puts("Media Foundation source reader OK");
    return S_OK;
}

static HRESULT Test(HMODULE dll) {
    auto getFactory = reinterpret_cast<decltype(&DllGetClassObject)>(GetProcAddress(dll, "DllGetClassObject"));
    EXPECT(getFactory);
    GUID clsid;
    CHECK(CLSIDFromString(L"{34ADCB99-4FA2-4F60-83E2-3A803C1DBBA3}", &clsid));
    ComPtr<IClassFactory> factory;
    CHECK(getFactory(clsid, IID_PPV_ARGS(&factory)));
    ComPtr<IMFActivate> activation;
    CHECK(factory->CreateInstance(nullptr, IID_PPV_ARGS(&activation)));
    GUID channel;
    CHECK(CoCreateGuid(&channel));
    CHECK(activation->SetGUID(SCREENCAM_CHANNEL, channel));
    ComPtr<IMFMediaSource> base;
    CHECK(activation->ActivateObject(IID_PPV_ARGS(&base)));
    ComPtr<IMFMediaSourceEx> source;
    CHECK(base.As(&source));
    ComPtr<IKsControl> controls;
    ComPtr<IMFGetService> services;
    ComPtr<IMFSampleAllocatorControl> allocations;
    CHECK(source.As(&controls));
    CHECK(source.As(&services));
    CHECK(source.As(&allocations));
    MFSampleAllocatorUsage usage;
    CHECK(allocations->GetAllocatorUsage(0, nullptr, &usage));
    EXPECT(usage == MFSampleAllocatorUsage_UsesProvidedAllocator);
    ComPtr<IMFAttributes> attrs;
    CHECK(source->GetSourceAttributes(&attrs));
    GUID id;
    CHECK(attrs->GetGUID(SCREENCAM_CHANNEL, &id));
    EXPECT(id == channel);
    attrs.Reset();
    CHECK(source->GetStreamAttributes(0, &attrs));
    CHECK(attrs->GetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, &id));
    EXPECT(id == PINNAME_VIDEO_CAPTURE);
    EXPECT(source->Pause() == MF_E_INVALID_STATE_TRANSITION);
    FrameWriter writer;
    CHECK(writer.Open(channel));
    ComPtr<IMFVideoSampleAllocator> allocator;
    CHECK(MFCreateVideoSampleAllocatorEx(IID_PPV_ARGS(&allocator)));
    CHECK(allocations->SetDefaultAllocator(0, allocator.Get()));
    HRESULT result = TestMode(source.Get(), 0, writer, true);
    if (SUCCEEDED(result)) result = TestMode(source.Get(), 1, writer, true);
    if (SUCCEEDED(result)) result = TestMode(source.Get(), 2, writer, true);
    writer.Close();
    if (SUCCEEDED(result)) {
        CHECK(allocations->SetDefaultAllocator(0, nullptr));
        result = TestMode(source.Get(), 1, writer, false);
    }
    CHECK(source->Shutdown());
    DWORD caps;
    EXPECT(source->GetCharacteristics(&caps) == MF_E_SHUTDOWN);
    CHECK(result);
    return TestReader(factory.Get());
}

int wmain(int argc, wchar_t** argv) {
    CHECK(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    CHECK(MFStartup(MF_VERSION));
    auto dll = LoadLibraryW(argc > 1 ? argv[1] : L"ScreenCamSource.dll");
    EXPECT(dll);
    HRESULT hr = Test(dll);
    auto idle = reinterpret_cast<decltype(&DllCanUnloadNow)>(GetProcAddress(dll, "DllCanUnloadNow"));
    EXPECT(idle);
    for (int i = 0; i < 200 && idle() == S_FALSE; ++i) Sleep(5);
    EXPECT(idle() == S_OK);
    FreeLibrary(dll);
    MFShutdown();
    CoUninitialize();
    return FAILED(hr) ? 1 : 0;
}
