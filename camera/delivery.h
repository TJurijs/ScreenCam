#pragma once

#include "../shared/frames.h"
#include <array>
#include <atomic>
#include <mutex>
#include <thread>

namespace camera {

struct Mode {
    UINT width, height, fps;
    constexpr DWORD bytes() const noexcept { return width * height * 3 / 2; }
    constexpr LONGLONG period() const noexcept { return (10000000LL + fps / 2) / fps; }
};

// All three are native NV12 modes. The reader scales the 720p fallback.
constexpr Mode modes[] = {{1920, 1080, 60}, {1920, 1080, 30}, {1280, 720, 30}};

// One worker exists only while a client has started this stream. It consumes
// requests in order, sleeps between frames, and never wakes when there is no
// demand. RequestSample itself must not wait on a timer or IPC.
class Delivery final {
    Mode mode_{};
    GUID channel_{};
    Microsoft::WRL::ComPtr<IMFVideoSampleAllocator> allocator_;
    Microsoft::WRL::ComPtr<IMFMediaEventQueue> events_;
    bool initialized_ = false;
    HANDLE wake_ = nullptr;
    HANDLE timer_ = nullptr;
    std::thread worker_;
    std::atomic<bool> stopping_{false};

    std::mutex mutex_;
    std::array<Microsoft::WRL::ComPtr<IUnknown>, 64> tokens_{};
    size_t head_ = 0, count_ = 0;
    HRESULT error_ = S_OK;

    // The allocator can hand out either a 2D surface or a linear buffer.
    // Locking the latter with IMFMediaBuffer::Lock yields tightly packed NV12.
    HRESULT Fill(IMFMediaBuffer* buffer, FrameReader& reader) {
        Microsoft::WRL::ComPtr<IMF2DBuffer2> surface;
        BYTE *pixels = nullptr, *base = nullptr;
        LONG stride = static_cast<LONG>(mode_.width);
        DWORD length = 0;
        if (SUCCEEDED(buffer->QueryInterface(IID_PPV_ARGS(&surface)))) {
            TRY_MF(surface->Lock2DSize(MF2DBuffer_LockFlags_Write, &pixels, &stride, &base, &length));
        } else {
            TRY_MF(buffer->Lock(&pixels, &length, nullptr));
            base = pixels;
        }

        HRESULT result = S_OK;
        const auto offset = reinterpret_cast<UINT_PTR>(pixels) - reinterpret_cast<UINT_PTR>(base);
        if (!pixels || offset > length || stride < static_cast<LONG>(mode_.width) ||
            static_cast<UINT64>(stride) * (mode_.height * 3 / 2 - 1) + mode_.width > length - offset) {
            result = MF_E_BUFFERTOOSMALL;
        } else {
            bool valid = false;
            try {
                // Never connect a service to a predictable default pipe if
                // the activation data is missing or malformed.
                valid = channel_ != GUID_NULL && reader.Read(pixels, stride, mode_.width, mode_.height);
            } catch (...) {
                // A failed read must never leak a previous frame out of the pool.
            }
            if (!valid) {
                for (UINT y = 0; y < mode_.height * 3 / 2; ++y) {
                    memset(pixels + static_cast<size_t>(stride) * y, y < mode_.height ? 16 : 128, mode_.width);
                }
            }
        }
        TRY_MF(surface ? surface->Unlock2D() : buffer->Unlock());
        TRY_MF(result);
        return buffer->SetCurrentLength(mode_.bytes());
    }

    HRESULT Send(FrameReader& reader, IUnknown* token) {
        Microsoft::WRL::ComPtr<IMFSample> sample;
        TRY_MF(allocator_->AllocateSample(&sample));
        Microsoft::WRL::ComPtr<IMFMediaBuffer> buffer;
        TRY_MF(sample->GetBufferByIndex(0, &buffer));
        TRY_MF(Fill(buffer.Get(), reader));
        TRY_MF(sample->SetSampleTime(MFGetSystemTime()));
        TRY_MF(sample->SetSampleDuration(mode_.period()));
        TRY_MF(sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE));
        if (token) {
            TRY_MF(sample->SetUnknown(MFSampleExtension_Token, token));
        } else {
            sample->DeleteItem(MFSampleExtension_Token);
        }
        if (stopping_) return S_OK;
        return events_->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, sample.Get());
    }

    HRESULT Pump() {
        FrameReader reader;
        if (channel_ != GUID_NULL) reader.SetChannel(channel_);
        LONGLONG next = 0;
        HANDLE handles[] = {wake_, timer_};
        while (!stopping_) {
            Microsoft::WRL::ComPtr<IUnknown> token;
            bool pending;
            {
                std::lock_guard lock(mutex_);
                pending = count_ != 0;
                if (pending) token = tokens_[head_];
            }
            if (!pending) {
                if (WaitForSingleObject(wake_, INFINITE) == WAIT_FAILED) return HRESULT_FROM_WIN32(GetLastError());
                continue;
            }
            const auto now = MFGetSystemTime();
            if (next > now) {
                LARGE_INTEGER delay;
                delay.QuadPart = now - next;
                if (!SetWaitableTimer(timer_, &delay, 0, nullptr, nullptr, FALSE) ||
                    WaitForMultipleObjects(2, handles, FALSE, INFINITE) == WAIT_FAILED) {
                    return HRESULT_FROM_WIN32(GetLastError());
                }
                continue;
            }
            const HRESULT hr = Send(reader, token.Get());
            if (hr == MF_E_SAMPLEALLOCATOR_EMPTY) {
                // A slow consumer is holding all the buffers. Keep its token.
                next = now + 20000;
                continue;
            }
            TRY_MF(hr);
            {
                std::lock_guard lock(mutex_);
                tokens_[head_].Reset();
                head_ = (head_ + 1) % tokens_.size();
                --count_;
            }
            // Correct small scheduling jitter, but never burst after a stall.
            if (now - next >= mode_.period()) next = now;
            next += mode_.period();
        }
        return S_OK;
    }

    void Run() noexcept {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        HRESULT hr = com;
        if (SUCCEEDED(com)) {
            try { hr = Pump(); }
            catch (...) { hr = E_UNEXPECTED; }
        }
        if (FAILED(hr) && !stopping_) {
            {
                std::lock_guard lock(mutex_);
                error_ = hr;
            }
            events_->QueueEventParamVar(MEError, GUID_NULL, hr, nullptr);
        }
        if (SUCCEEDED(com)) CoUninitialize();
    }

public:
    HRESULT Start(IMFVideoSampleAllocator* allocator, IMFMediaEventQueue* events,
                  IMFMediaType* type, Mode mode, REFGUID channel) {
        allocator_ = allocator;
        events_ = events;
        mode_ = mode;
        channel_ = channel;
        if (!allocator_) TRY_MF(MFCreateVideoSampleAllocatorEx(IID_PPV_ARGS(&allocator_)));
        TRY_MF(allocator_->InitializeSampleAllocator(5, type));
        initialized_ = true;
        wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!wake_) return HRESULT_FROM_WIN32(GetLastError());
        timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                        TIMER_MODIFY_STATE | SYNCHRONIZE);
        if (!timer_) timer_ = CreateWaitableTimerW(nullptr, FALSE, nullptr);
        if (!timer_) return HRESULT_FROM_WIN32(GetLastError());
        try { worker_ = std::thread(&Delivery::Run, this); }
        catch (...) { return E_OUTOFMEMORY; }
        return S_OK;
    }

    HRESULT Request(IUnknown* token) {
        std::lock_guard lock(mutex_);
        TRY_MF(error_);
        if (count_ == tokens_.size()) return MF_E_NOTACCEPTING;
        tokens_[(head_ + count_) % tokens_.size()] = token;
        if (++count_ == 1) SetEvent(wake_);
        return S_OK;
    }

    ~Delivery() {
        if (worker_.joinable()) {
            stopping_ = true;
            SetEvent(wake_);
            worker_.join();
        }
        if (timer_) CloseHandle(timer_);
        if (wake_) CloseHandle(wake_);
        if (initialized_) allocator_->UninitializeSampleAllocator();
    }
};

} // namespace camera
