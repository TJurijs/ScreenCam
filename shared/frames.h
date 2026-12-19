#pragma once
#include <windows.h>
#include <memory>

// Each Start gets a fresh channel passed to the source by Media Foundation.
inline constexpr GUID SCREENCAM_CHANNEL =
    {0x56397c0d, 0x436a, 0x454a, {0xb7,0x10,0x2d,0x09,0x21,0x4e,0x6a,0x4c}};

class FrameWriter {
public:
    FrameWriter();
    ~FrameWriter();
    HRESULT Open(const GUID& channel = GUID_NULL);
    bool Publish(const BYTE* y, const BYTE* uv, UINT strideY, UINT strideUV);
    void Close();
private:
    struct State;
    std::unique_ptr<State> state_;
};

class FrameReader {
public:
    FrameReader();
    ~FrameReader();
    void SetChannel(const GUID& channel);
    bool Read(BYTE* dest, LONG stride, UINT width, UINT height);
private:
    GUID channel_{};
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    HANDLE event_ = nullptr;
    std::unique_ptr<BYTE[]> buffer_;
    void Disconnect();
};
