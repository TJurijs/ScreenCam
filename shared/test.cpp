#include "frames.h"
#include <cstdio>
#include <vector>
#include <algorithm>
#include <cassert>

int main() {
    const UINT w=1920, h=1080;
    GUID id{};
    assert(SUCCEEDED(CoCreateGuid(&id)));
    FrameWriter writer;
    assert(SUCCEEDED(writer.Open(id)));
    FrameReader reader;
    std::vector<BYTE> src((w+16)*h*3/2,112), dst((w+16)*h*3/2,0);
    auto uv = src.data() + (w+16)*h;
    for (UINT i=0; i<(w+16)*h/2; i+=2) { uv[i]=77; uv[i+1]=160; }
    assert(writer.Publish(src.data(),uv,w+16,w+16));
    assert(!reader.Read(dst.data(),w,w,h));
    reader.SetChannel(id);
    if (!reader.Read(dst.data(),w+16,w,h)) {printf("Read failed %lu\n", GetLastError()); return 1;}
    assert(dst[w] == 0 && dst[w+16] == 112 && dst[(w+16)*h] == 77);
    assert(reader.Read(dst.data(),1280,1280,720));
    assert(dst[0]==112 && dst[1280*720]==77 && dst[1280*720+1]==160);
    assert(!reader.Read(dst.data(),100,1280,720));
    auto start = GetTickCount64();
    for (UINT i=0; i<120; ++i) {
        src[0] = static_cast<BYTE>(i);
        assert(writer.Publish(src.data(),uv,w+16,w+16));
        assert(reader.Read(dst.data(),w,w,h) && dst[0]==i && dst[w*h]==77);
    }
    printf("120 NV12 frame round trips in %llu ms\n",GetTickCount64() - start);
    writer.Close();
    assert(!reader.Read(dst.data(),w,w,h));
    puts("Frames OK");
}
