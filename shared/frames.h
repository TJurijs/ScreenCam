#pragma once
#include <windows.h>
#include <memory>

// Each Start gets a fresh channel passed to the source by Media Foundation.
inline constexpr GUID SCREENCAM_CHANNEL =
    {0x56397c0d, 0x436a, 0x454a, {0xb7,0x10,0x2d,0x09,0x21,0x4e,0x6a,0x4c}};
inline constexpr GUID SCREENCAM_UHD =
    {0x21ae42fb, 0x86b9, 0x41b0, {0x9a,0x3f,0x5c,0x71,0x5e,0xa9,0x70,0xb7}};

struct VideoProfile {
    UINT width, height, fps;
    constexpr DWORD bytes() const noexcept { return width * height * 3 / 2; }
    constexpr LONGLONG period() const noexcept { return (10000000LL + fps / 2) / fps; }
};
inline constexpr VideoProfile FullHD{1920,1080,60}, UltraHD{3840,2160,30};

class FrameWriter {
public:
    FrameWriter();
    ~FrameWriter();
    HRESULT Open(const GUID& channel = GUID_NULL, bool uhd = false);
    VideoProfile profile() const;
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
    void SetChannel(const GUID& channel, bool uhd = false);
    bool Read(BYTE* dest, LONG stride, UINT width, UINT height);
private:
    GUID channel_{};
    VideoProfile input_ = FullHD;
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    HANDLE event_ = nullptr;
    std::unique_ptr<BYTE[]> buffer_;
    void Disconnect();
};
