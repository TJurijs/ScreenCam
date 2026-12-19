// Standalone offline rendering test. Link with tray.cpp, /DSCREENCAM_TEST
// and the icon resources. It never enumerates windows or turns on a camera.
#include "tray.h"

int RenderTrayPreview(const wchar_t* path, bool live, bool help);
int CheckTrayInteractions();

int wmain(int argc, wchar_t** argv) {
    const int result = CheckTrayInteractions();
    if (result || argc < 2) return result;
    return RenderTrayPreview(argv[1], argc > 2, argc > 3);
}
