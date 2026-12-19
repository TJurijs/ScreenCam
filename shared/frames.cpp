#include "frames.h"
#include <sddl.h>
#include <mutex>
#include <thread>
#include <cstring>
#include <cstdio>

namespace {
constexpr UINT W = 1920, H = 1080;
constexpr DWORD Bytes = W * H * 3 / 2;

void PipeName(const GUID& id, wchar_t (&name)[96]) {
    wchar_t guid[40]{};
    StringFromGUID2(id, guid, ARRAYSIZE(guid));
    swprintf_s(name, L"\\\\.\\pipe\\ScreenCam.%ls", guid);
}

// Cancel pending I/O before reusing OVERLAPPED or releasing the frame.
bool FinishIO(HANDLE pipe, OVERLAPPED& op, BOOL ready, DWORD count, HANDLE cancel = nullptr) {
    if (!ready && GetLastError() != ERROR_IO_PENDING) return false;
    if (!ready) {
        HANDLE events[]{op.hEvent, cancel};
        if (WaitForMultipleObjects(cancel ? 2 : 1, events, FALSE, cancel ? INFINITE : 100)
            != WAIT_OBJECT_0) {
            CancelIoEx(pipe, &op);
            DWORD done;
            GetOverlappedResult(pipe, &op, &done, TRUE);
            return false;
        }
    }
    DWORD done = 0;
    return GetOverlappedResult(pipe, &op, &done, FALSE) && count == done;
}

bool Transfer(HANDLE pipe, HANDLE event, HANDLE cancel, BYTE* bytes, DWORD count, bool write) {
    OVERLAPPED op{};
    op.hEvent = event;
    ResetEvent(event);
    BOOL ready = write ? WriteFile(pipe, bytes, count, nullptr, &op)
                       : ReadFile(pipe, bytes, count, nullptr, &op);
    return FinishIO(pipe, op, ready, count, cancel);
}

void CopyPlane(BYTE* dest, UINT dstStride, const BYTE* src, UINT srcStride, UINT lines) {
    if (dstStride == W && srcStride == W) {
        memcpy(dest, src, W * lines);
        return;
    }
    for (UINT i = 0; i < lines; ++i)
        memcpy(dest + size_t(i) * dstStride, src + size_t(i) * srcStride, W);
}
} // namespace

// Frame Server runs outside the interactive desktop. A request/response pipe
// crosses that boundary without granting users a global memory mapping.
// Keep the latest complete frame only, including when a window is static.
struct FrameWriter::State {
    HANDLE stop = nullptr, event = nullptr, pipe = INVALID_HANDLE_VALUE;
    std::mutex frames;
    std::unique_ptr<BYTE[]> writing{new BYTE[Bytes]}, latest{new BYTE[Bytes]}, sending{new BYTE[Bytes]};
    bool updated = false;
    std::thread worker;

    ~State() {
        if (stop) SetEvent(stop);
        if (worker.joinable()) worker.join();
        if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
        if (event) CloseHandle(event);
        if (stop) CloseHandle(stop);
    }

    HRESULT Start(const GUID& id) {
        memset(sending.get(), 16, W * H);
        memset(sending.get() + W * H, 128, W * H / 2);
        stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!stop) return HRESULT_FROM_WIN32(GetLastError());
        event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!event) return HRESULT_FROM_WIN32(GetLastError());
        wchar_t name[96];
        PipeName(id, name);
        PSECURITY_DESCRIPTOR sd = nullptr;
        // Only the owner, SYSTEM, and Local Service. No impersonation or remote I/O.
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;;GA;;;OW)(A;;GA;;;SY)(A;;0x12019B;;;LS)", SDDL_REVISION_1, &sd, nullptr))
            return HRESULT_FROM_WIN32(GetLastError());
        SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
        pipe = CreateNamedPipeW(name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED |
            FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE |
            PIPE_REJECT_REMOTE_CLIENTS, 1, 65536, 16, 0, &sa);
        DWORD error = GetLastError();
        LocalFree(sd);
        if (pipe == INVALID_HANDLE_VALUE) return HRESULT_FROM_WIN32(error);
        worker = std::thread([this] { Serve(); });
        return S_OK;
    }

    void Serve() {
        while (WaitForSingleObject(stop, 0) == WAIT_TIMEOUT) {
            OVERLAPPED op{};
            op.hEvent = event;
            ResetEvent(event);
            BOOL ready = ConnectNamedPipe(pipe, &op);
            bool connected = (!ready && GetLastError() == ERROR_PIPE_CONNECTED)
                          || FinishIO(pipe, op, ready, 0, stop);
            BYTE request;
            while (connected && WaitForSingleObject(stop, 0) == WAIT_TIMEOUT &&
                   Transfer(pipe, event, stop, &request, 1, false) && request == 1) {
                {
                    std::lock_guard lock(frames);
                    if (updated) {
                        latest.swap(sending);
                        updated = false;
                    }
                }
                if (!Transfer(pipe, event, stop, sending.get(), Bytes, true)) break;
            }
            DisconnectNamedPipe(pipe);
            if (!connected) WaitForSingleObject(stop, 10);
        }
    }
};

FrameWriter::FrameWriter() = default;
FrameWriter::~FrameWriter() = default;
HRESULT FrameWriter::Open(const GUID& channel) {
    if (state_) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
    try {
        auto state = std::make_unique<State>();
        HRESULT hr = state->Start(channel);
        if (SUCCEEDED(hr)) state_ = std::move(state);
        return hr;
    } catch (...) { return E_OUTOFMEMORY; }
}

void FrameWriter::Close() { state_.reset(); }

// Single capture producer. Stop the producer before calling Close.
bool FrameWriter::Publish(const BYTE* y, const BYTE* uv, UINT strideY, UINT strideUV) {
    if (!state_ || !y || !uv || strideY < W || strideUV < W) return false;
    auto& s = *state_;
    CopyPlane(s.writing.get(), W, y, strideY, H);
    CopyPlane(s.writing.get() + W * H, W, uv, strideUV, H / 2);
    std::lock_guard lock(s.frames);
    s.latest.swap(s.writing);
    s.updated = true;
    return true;
}

FrameReader::FrameReader() = default;
FrameReader::~FrameReader() {
    Disconnect();
    if (event_) CloseHandle(event_);
}
void FrameReader::Disconnect() {
    if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_);
    pipe_ = INVALID_HANDLE_VALUE;
}
void FrameReader::SetChannel(const GUID& channel) {
    Disconnect();
    channel_ = channel;
}

bool FrameReader::Read(BYTE* dest, LONG stride, UINT width, UINT height) {
    if (!dest || stride < static_cast<LONG>(width) ||
        !((width == W && height == H) || (width == 1280 && height == 720))) return false;
    if (!event_) event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!event_) return false;
    if (pipe_ == INVALID_HANDLE_VALUE) {
        wchar_t name[96];
        PipeName(channel_, name);
        pipe_ = CreateFileW(name, FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE, 0, nullptr,
            OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS, nullptr);
        if (pipe_ == INVALID_HANDLE_VALUE) return false;
    }
    bool direct = width == W && stride == W;
    if (!direct && !buffer_) buffer_.reset(new(std::nothrow) BYTE[Bytes]);
    BYTE* raw = direct ? dest : buffer_.get();
    BYTE request = 1;
    if (!raw || !Transfer(pipe_, event_, nullptr, &request, 1, true) ||
        !Transfer(pipe_, event_, nullptr, raw, Bytes, false)) {
        Disconnect();
        return false;
    }
    if (direct) return true;
    if (width == W) {
        CopyPlane(dest, stride, raw, W, H * 3 / 2);
    } else {
        // 1080p -> 720p. Average a 3x3 group into 2x2 samples per channel.
        auto scale = [&](UINT yBase, UINT lines, UINT channels) {
            for (UINT y = 0; y < lines; ++y) {
                auto src = raw + size_t(yBase + y * 3 / 2) * W;
                auto row = dest + size_t((yBase ? height : 0) + y) * stride;
                for (UINT x = 0; x < width; ++x) {
                    const UINT j = x / channels;
                    const UINT sx = (j * 3 / 2) * channels + x % channels;
                    const UINT dx = (j & 1) ? 2 : 1, dy = (y & 1) ? 2 : 1;
                    const auto p = src + sx;
                    row[x] = static_cast<BYTE>(((p[0] * (3-dx) + p[channels]*dx) * (3-dy)
                       + (p[W] * (3-dx) + p[W+channels]*dx) * dy + 4) / 9);
                }
            }
        };
        scale(0, height, 1);
        scale(H, height / 2, 2);
    }
    return true;
}
