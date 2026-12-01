// Stand-in for eldenring.exe: records which DLLs were already loaded when main() starts.
#include <windows.h>
#include <cstdio>
int main() {
    FILE* f = fopen("fakegame_report.txt", "w");
    fprintf(f, "ersc_loaded_at_main=%d\ner_vroid_loaded_at_main=%d\n", GetModuleHandleW(L"ersc.dll") != nullptr, GetModuleHandleW(L"er_vroid.dll") != nullptr);
    char v[32] = {}; GetEnvironmentVariableA("SteamAppId", v, 32);
    fprintf(f, "SteamAppId=%s\n", v);
    fclose(f);
    Sleep(4000);  // let er_vroid's start thread run
    return 0;
}
