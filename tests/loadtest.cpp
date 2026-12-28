// Loads the proxy next to the real game libraries and checks forwarding. The log shows whether hooks installed.
#include <windows.h>
#include <cstdio>
int main()
{
    HMODULE ogg = LoadLibraryW(L"libogg.dll");
    if (!ogg) { printf("FAIL load libogg %lu\n", GetLastError()); return 1; }
    auto init = reinterpret_cast<int (*)(void*, int)>(GetProcAddress(ogg, "ogg_stream_init"));
    auto clear = reinterpret_cast<int (*)(void*)>(GetProcAddress(ogg, "ogg_stream_clear"));
    char state[1024]{};
    if (!init || !clear || init(state, 7) != 0) { puts("FAIL forwarded call"); return 1; }
    clear(state);
    HMODULE vorbis = LoadLibraryW(L"libvorbisfile.dll");
    HMODULE engine = LoadLibraryW(L"Engine.dll"); const DWORD e = GetLastError();
    HMODULE game = LoadLibraryW(L"Game.dll"); const DWORD g = GetLastError();
    printf("vorbisfile %d engine %d (%lu) game %d (%lu)\n", vorbis != nullptr, engine != nullptr, e, game != nullptr, g);
    Sleep(4000);
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), vorbis && engine && game ? 0 : 1);
}
