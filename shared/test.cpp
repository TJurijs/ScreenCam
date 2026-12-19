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
    assert(SUCCEEDED(CoCreateGuid(&id)));
    assert(SUCCEEDED(writer.Open(id,true)));
    reader.SetChannel(id,true);
    src.assign(UltraHD.bytes(), 65);
    for (UINT i=3840*2160; i<src.size(); i+=2) { src[i]=49; src[i+1]=205; }
    assert(writer.Publish(src.data(),src.data()+3840*2160,3840,3840));
    for (UINT width : {3840u,1920u,1280u}) {
        UINT height=width*9/16;
        dst.assign((width+32)*height*3/2,0);
        start = GetTickCount64();
        for (int i=0;i<15;++i) {
            assert(reader.Read(dst.data(), width+32, width, height));
            assert(dst[0]==65 && dst[width]==0 && dst[(width+32)*height]==49);
            assert(dst[dst.size()-33]==205 && dst.back()==0);
        }
        printf("4K -> %u padded NV12 output: %.1f ms per frame\n",width, (GetTickCount64()-start)/15.);
    }
    puts("Frames OK");
}
