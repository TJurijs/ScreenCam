// Windows Camera Frame Server media source. This DLL never captures screen
// content or opens a physical camera. The tray app owns the active session.
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <ks.h>
#include <ksmedia.h>
#include <ksproxy.h>
#include <wrl.h>
#include <atomic>
#include <memory>
#include <mutex>

#define TRY_MF(expr) do { const HRESULT checked_ = (expr); if (FAILED(checked_)) return checked_; } while (0)
#include "delivery.h"

namespace camera {
using namespace Microsoft::WRL;
constexpr CLSID id = {0x34adcb99, 0x4fa2, 0x4f60, {0x83,0xe2,0x3a,0x80,0x3c,0x1d,0xbb,0xa3}};
std::atomic<long> locks{0};

template<typename... Interfaces>
class Object : public RuntimeClass<RuntimeClassFlags<ClassicCom>, Interfaces...> {
public:
    Object() noexcept { ++locks; }
    ~Object() override { --locks; }
};

// Each object owns its own queue. Its address stays stable across Shutdown,
// so GetEvent can safely block without holding a source or stream mutex.
template<typename... Interfaces>
class MediaObject : public Object<Interfaces...> {
protected:
    ComPtr<IMFMediaEventQueue> events_;
    std::mutex mutex_;
    bool closed_ = false;
public:
    STDMETHODIMP GetEvent(DWORD flags, IMFMediaEvent** event) override {
        return events_->GetEvent(flags, event);
    }
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state) override {
        return events_->BeginGetEvent(callback, state);
    }
    STDMETHODIMP EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event) override {
        return events_->EndGetEvent(result, event);
    }
    STDMETHODIMP QueueEvent(MediaEventType type, REFGUID extended, HRESULT status, const PROPVARIANT* value) override {
        return events_->QueueEventParamVar(type, extended, status, value);
    }
};

HRESULT CreateType(Mode mode, IMFMediaType** result) {
    ComPtr<IMFMediaType> type;
    TRY_MF(MFCreateMediaType(&type));
    TRY_MF(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
    TRY_MF(type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12));
    TRY_MF(MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, mode.width, mode.height));
    TRY_MF(MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, mode.fps, 1));
    TRY_MF(MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1));
    TRY_MF(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive));
    TRY_MF(type->SetUINT32(MF_MT_DEFAULT_STRIDE, mode.width));
    TRY_MF(type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE));
    TRY_MF(type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE));
    TRY_MF(type->SetUINT32(MF_MT_SAMPLE_SIZE, mode.bytes()));
    TRY_MF(type->SetUINT32(MF_MT_AVG_BITRATE, mode.bytes() * mode.fps * 8));
    TRY_MF(type->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709));
    TRY_MF(type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709));
    TRY_MF(type->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709));
    TRY_MF(type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235));
    return type.CopyTo(result);
}

HRESULT SelectedMode(IMFPresentationDescriptor* presentation, Mode& selected, bool uhd) {
    DWORD count, id;
    TRY_MF(presentation->GetStreamDescriptorCount(&count));
    if (count != 1) return MF_E_INVALIDSTREAMNUMBER;
    BOOL enabled;
    ComPtr<IMFStreamDescriptor> descriptor;
    TRY_MF(presentation->GetStreamDescriptorByIndex(0, &enabled, &descriptor));
    if (!enabled) return MF_E_MEDIA_SOURCE_NO_STREAMS_SELECTED;
    TRY_MF(descriptor->GetStreamIdentifier(&id));
    if (id != 0) return MF_E_INVALIDSTREAMNUMBER;
    ComPtr<IMFMediaTypeHandler> handler;
    ComPtr<IMFMediaType> type;
    TRY_MF(descriptor->GetMediaTypeHandler(&handler));
    TRY_MF(handler->GetCurrentMediaType(&type));
    GUID major, subtype;
    UINT32 width, height, numerator, denominator;
    TRY_MF(type->GetGUID(MF_MT_MAJOR_TYPE, &major));
    TRY_MF(type->GetGUID(MF_MT_SUBTYPE, &subtype));
    if (major != MFMediaType_Video || subtype != MFVideoFormat_NV12) return MF_E_INVALIDMEDIATYPE;
    TRY_MF(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height));
    TRY_MF(MFGetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, &numerator, &denominator));
    for (auto mode : availableModes(uhd)) {
        if (mode.width == width && mode.height == height && denominator &&
            UINT64(mode.fps) * denominator == numerator) {
            selected = mode;
            return S_OK;
        }
    }
    return MF_E_INVALIDMEDIATYPE;
}

class Stream final : public MediaObject<ChainInterfaces<IMFMediaStream2, IMFMediaStream, IMFMediaEventGenerator>> {
    ComPtr<IMFMediaSource> parent_;
    ComPtr<IMFStreamDescriptor> descriptor_;
    std::unique_ptr<Delivery> delivery_;
    MF_STREAM_STATE state_ = MF_STREAM_STATE_STOPPED;
    bool uhd_ = false;

public:
    HRESULT Initialize(IMFStreamDescriptor** out, bool uhd) {
        uhd_ = uhd;
        const auto modes = availableModes(uhd);
        TRY_MF(MFCreateEventQueue(&events_));
        ComPtr<IMFMediaType> types[std::size(modes)];
        IMFMediaType* list[std::size(modes)];
        for (size_t i = 0; i < std::size(modes); i++) {
            TRY_MF(CreateType(modes[i], &types[i]));
            list[i] = types[i].Get();
        }
        TRY_MF(MFCreateStreamDescriptor(0, static_cast<DWORD>(std::size(modes)), list, &descriptor_));
        ComPtr<IMFMediaTypeHandler> handler;
        TRY_MF(descriptor_->GetMediaTypeHandler(&handler));
        TRY_MF(handler->SetCurrentMediaType(list[0]));
        TRY_MF(descriptor_->SetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, PINNAME_VIDEO_CAPTURE));
        TRY_MF(descriptor_->SetUINT32(MF_DEVICESTREAM_STREAM_ID, 0));
        TRY_MF(descriptor_->SetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED, TRUE));
        TRY_MF(descriptor_->SetUINT32(MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES, MFFrameSourceTypes_Color));
        return descriptor_.CopyTo(out);
    }

    HRESULT Start(IMFMediaSource* parent, IMFVideoSampleAllocator* allocator, Mode mode, REFGUID channel) {
        std::lock_guard lock(mutex_);
        ComPtr<IMFMediaType> type;
        ComPtr<IMFMediaTypeHandler> handler;
        TRY_MF(CreateType(mode, &type));
        TRY_MF(descriptor_->GetMediaTypeHandler(&handler));
        TRY_MF(handler->SetCurrentMediaType(type.Get()));
        auto delivery = std::unique_ptr<Delivery>(new (std::nothrow) Delivery);
        if (!delivery) return E_OUTOFMEMORY;
        TRY_MF(delivery->Start(allocator, events_.Get(), type.Get(), mode, channel, uhd_));
        parent_ = parent;
        delivery_ = std::move(delivery);
        state_ = MF_STREAM_STATE_RUNNING;
        return S_OK;
    }

    void End(bool closing) {
        std::unique_ptr<Delivery> delivery;
        {
            std::lock_guard lock(mutex_);
            state_ = MF_STREAM_STATE_STOPPED;
            delivery = std::move(delivery_);
            if (closing) {
                closed_ = true;
                parent_.Reset();
            }
        }
        // Wait for the worker outside the stream lock and before posting stop.
        delivery.reset();
        if (closing) events_->Shutdown();
    }

    STDMETHODIMP GetMediaSource(IMFMediaSource** parent) override {
        if (!parent) return E_POINTER;
        std::lock_guard lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        return parent_.CopyTo(parent);
    }
    STDMETHODIMP GetStreamDescriptor(IMFStreamDescriptor** descriptor) override {
        if (!descriptor) return E_POINTER;
        std::lock_guard lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        return descriptor_.CopyTo(descriptor);
    }
    STDMETHODIMP RequestSample(IUnknown* token) override {
        std::lock_guard lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        if (state_ != MF_STREAM_STATE_RUNNING || !delivery_) return MF_E_INVALIDREQUEST;
        return delivery_->Request(token);
    }
    STDMETHODIMP GetStreamState(MF_STREAM_STATE* state) override {
        if (!state) return E_POINTER;
        std::lock_guard lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        *state = state_;
        return S_OK;
    }
    STDMETHODIMP SetStreamState(MF_STREAM_STATE state) override {
        std::lock_guard lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        if (state != MF_STREAM_STATE_RUNNING && state != MF_STREAM_STATE_STOPPED)
            return MF_E_INVALID_STATE_TRANSITION;
        state_ = state;
        return S_OK;
    }
};

class Source final : public MediaObject<
    ChainInterfaces<IMFMediaSourceEx, IMFMediaSource, IMFMediaEventGenerator>,
    IMFGetService, IKsControl, IMFSampleAllocatorControl> {
    ComPtr<IMFAttributes> attrs_;
    ComPtr<IMFStreamDescriptor> descriptor_;
    ComPtr<IMFPresentationDescriptor> presentation_;
    ComPtr<Stream> stream_;
    ComPtr<IMFVideoSampleAllocator> allocator_;
    GUID channel_{};
    bool uhd_ = false;
    bool running_ = false;
    bool announced_ = false;

    HRESULT Initialize(IMFAttributes* activation) {
        TRY_MF(MFCreateEventQueue(&events_));
        TRY_MF(MFCreateAttributes(&attrs_, 8));
        if (activation) {
            TRY_MF(activation->CopyAllItems(attrs_.Get()));
            activation->GetGUID(SCREENCAM_CHANNEL, &channel_);
            UINT32 requested = 0;
            uhd_ = SUCCEEDED(activation->GetUINT32(SCREENCAM_UHD, &requested)) && requested == 1;
        }
        TRY_MF(attrs_->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID));
        stream_ = Make<Stream>();
        if (!stream_) return E_OUTOFMEMORY;
        TRY_MF(stream_->Initialize(&descriptor_, uhd_));
        IMFStreamDescriptor* descriptors[] = {descriptor_.Get()};
        TRY_MF(MFCreatePresentationDescriptor(1, descriptors, &presentation_));
        return presentation_->SelectStream(0);
    }

public:
    static HRESULT Create(IMFAttributes* activation, REFIID iid, void** object) {
        if (!object) return E_POINTER;
        *object = nullptr;
        auto source = Make<Source>();
        if (!source) return E_OUTOFMEMORY;
        TRY_MF(source->Initialize(activation));
        return source->QueryInterface(iid, object);
    }

    STDMETHODIMP GetCharacteristics(DWORD* characteristics) override {
        if (!characteristics) return E_POINTER;
        std::lock_guard lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        *characteristics = MFMEDIASOURCE_IS_LIVE;
        return S_OK;
    }
    STDMETHODIMP CreatePresentationDescriptor(IMFPresentationDescriptor** descriptor) override {
        if (!descriptor) return E_POINTER;
        std::lock_guard lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        return presentation_->Clone(descriptor);
    }
    STDMETHODIMP Start(IMFPresentationDescriptor* presentation, const GUID* timeFormat,
                       const PROPVARIANT* position) override {
        if (!presentation || !position) return E_INVALIDARG;
        if (timeFormat && *timeFormat != GUID_NULL) return MF_E_UNSUPPORTED_TIME_FORMAT;
        std::lock_guard lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        Mode mode{};
        TRY_MF(SelectedMode(presentation, mode, uhd_));
        // The source reader can renegotiate a live format with Start alone.
        // Cancel queued requests before reinitializing its sample allocator.
        if (running_) {
            running_ = false;
            stream_->End(false);
        }
        TRY_MF(stream_->Start(this, allocator_.Get(), mode, channel_));
        PROPVARIANT time{};
        time.vt = VT_I8;
        time.hVal.QuadPart = MFGetSystemTime();
        HRESULT hr = events_->QueueEventParamUnk(announced_ ? MEUpdatedStream : MENewStream,
                                                  GUID_NULL, S_OK, stream_.Get());
        if (SUCCEEDED(hr)) hr = stream_->QueueEvent(MEStreamStarted, GUID_NULL, S_OK, &time);
        if (SUCCEEDED(hr)) hr = QueueEvent(MESourceStarted, GUID_NULL, S_OK, &time);
        if (FAILED(hr)) {
            stream_->End(false);
            return hr;
        }
        announced_ = running_ = true;
        return S_OK;
    }
    STDMETHODIMP Stop() override {
        std::lock_guard lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        if (running_) {
            running_ = false;
            stream_->End(false);
            TRY_MF(stream_->QueueEvent(MEStreamStopped, GUID_NULL, S_OK, nullptr));
        }
        return QueueEvent(MESourceStopped, GUID_NULL, S_OK, nullptr);
    }
    STDMETHODIMP Pause() override {
        std::lock_guard lock(mutex_);
        return closed_ ? MF_E_SHUTDOWN : MF_E_INVALID_STATE_TRANSITION;
    }
    STDMETHODIMP Shutdown() override {
        {
            std::lock_guard lock(mutex_);
            if (closed_) return MF_E_SHUTDOWN;
            closed_ = true;
        }
        stream_->End(true);
        events_->Shutdown();
        allocator_.Reset();
        stream_.Reset();
        presentation_.Reset();
        descriptor_.Reset();
        attrs_.Reset();
        return S_OK;
    }
    STDMETHODIMP GetSourceAttributes(IMFAttributes** attrs) override {
        if (!attrs) return E_POINTER;
        std::lock_guard lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        return attrs_.CopyTo(attrs);
    }
    STDMETHODIMP GetStreamAttributes(DWORD index, IMFAttributes** attrs) override {
        if (!attrs) return E_POINTER;
        std::lock_guard lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        if (index != 0) return MF_E_INVALIDSTREAMNUMBER;
        return descriptor_.CopyTo(attrs);
    }
    STDMETHODIMP SetD3DManager(IUnknown*) override {
        // CPU output only. Frame Server handles upload to GPU consumers.
        std::lock_guard lock(mutex_);
        return closed_ ? MF_E_SHUTDOWN : E_NOTIMPL;
    }
    STDMETHODIMP GetService(REFGUID, REFIID, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        std::lock_guard lock(mutex_);
        return closed_ ? MF_E_SHUTDOWN : MF_E_UNSUPPORTED_SERVICE;
    }
    STDMETHODIMP SetDefaultAllocator(DWORD index, IUnknown* allocator) override {
        std::lock_guard lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        if (index != 0) return MF_E_INVALIDSTREAMNUMBER;
        if (running_) return MF_E_INVALIDREQUEST;
        ComPtr<IMFVideoSampleAllocator> candidate;
        if (allocator) TRY_MF(allocator->QueryInterface(IID_PPV_ARGS(&candidate)));
        allocator_ = std::move(candidate);
        return S_OK;
    }
    STDMETHODIMP GetAllocatorUsage(DWORD index, DWORD* input, MFSampleAllocatorUsage* usage) override {
        if (!usage) return E_POINTER;
        std::lock_guard lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        if (index != 0) return MF_E_INVALIDSTREAMNUMBER;
        if (input) *input = 0;
        *usage = MFSampleAllocatorUsage_UsesProvidedAllocator;
        return S_OK;
    }
    STDMETHODIMP KsProperty(PKSPROPERTY, ULONG, void*, ULONG, ULONG*) override {
        return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
    }
    STDMETHODIMP KsMethod(PKSMETHOD, ULONG, void*, ULONG, ULONG*) override {
        return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
    }
    STDMETHODIMP KsEvent(PKSEVENT, ULONG, void*, ULONG, ULONG*) override {
        return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);
    }
};

} // namespace camera

#include "activation.h"

namespace camera {
class Factory final : public Object<IClassFactory> {
public:
    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        if (iid == __uuidof(IMFMediaSource) || iid == __uuidof(IMFMediaSourceEx))
            return Source::Create(nullptr, iid, object);
        auto activation = Make<Activation>();
        if (!activation) return E_OUTOFMEMORY;
        TRY_MF(activation->Initialize());
        return activation->QueryInterface(iid, object);
    }
    STDMETHODIMP LockServer(BOOL lock) override {
        locks += lock ? 1 : -1;
        return S_OK;
    }
};
} // namespace camera

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void** object) {
    if (!object) return E_POINTER;
    *object = nullptr;
    if (clsid != camera::id) return CLASS_E_CLASSNOTAVAILABLE;
    auto factory = Microsoft::WRL::Make<camera::Factory>();
    if (!factory) return E_OUTOFMEMORY;
    return factory->QueryInterface(iid, object);
}

STDAPI DllCanUnloadNow() {
    return camera::locks.load() == 0 ? S_OK : S_FALSE;
}
