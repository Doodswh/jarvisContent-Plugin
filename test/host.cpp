// Stands in for the game and Jarvis: loads the plugin and checks what it does with files, without starting the game.
//   host.exe <plugin.dll> <MarvelHeroesOmega.exe> <case>     cases: content, nothing, version, changed
// Has to be in <folder>\UnrealEngine3\Binaries\Win64, with that as the current folder (test\run.sh does all of it).
#include <windows.h>

#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "PluginApi.h"

namespace
{
struct FString { const wchar_t* data; int32_t num, max; };
int s_bad = 0;
void Check(bool ok, const char* what) { printf("%s %s\n", ok ? "ok  " : "BAD ", what); if (!ok) s_bad++; }

std::string ReadHandle(HANDLE h)
{
    if (h == INVALID_HANDLE_VALUE) return "(none)";
    char b[64]; DWORD n = 0; ReadFile(h, b, 64, &n, nullptr); CloseHandle(h);
    std::string s(b, n); while (!s.empty() && s.back() <= ' ') s.pop_back(); return s;
}
std::string Open(const wchar_t* p, DWORD access = GENERIC_READ) { return ReadHandle(CreateFileW(p, access, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr)); }

// ---- the game's functions ----
int s_cacheVtable, s_formats; bool s_changed; int s_order;
void* s_cache[] = { &s_cacheVtable }; void* s_cachePointer = s_cache; int s_map; void* s_mapPointer = &s_map;
uint8_t s_database[0x400]; void* s_databasePointer = s_database; uint64_t s_locale[4]; uint64_t s_zero[2] = { 0x1111, 0x2222 };
std::vector<std::wstring> s_packages; std::string s_manifest; std::vector<std::string> s_texts;

int32_t __fastcall CachePackage(void* c, const wchar_t* p, int32_t over, int32_t warn) { Check(c == s_cache && over == 1 && warn == 0, "CachePackage gets the list"); s_packages.push_back(p); return 1; }
int32_t __fastcall LoadManifest(void* m, const FString* p) { Check(m == &s_map && p->num == static_cast<int32_t>(wcslen(p->data)) + 1, "the texture list's path"); s_manifest = Open(p->data); return s_manifest != "(none)"; }
void* __fastcall GetLoadTime(void*, void* out, void*) { static_cast<uint64_t*>(out)[1] = 99; return out; }
using Time = void*(__fastcall*)(void*, void*, void*); Time s_getLoadTime = GetLoadTime, s_queued = nullptr;
bool __fastcall LoadStringFiles(void* locale, void* folder)
{
    Check(locale == s_locale && folder == s_locale + 1, "the language's folder");
    WIN32_FIND_DATAW d; HANDLE h = FindFirstFileExW(L"../../../Data/Game/Loco/eng.all/*.string", FindExInfoStandard, &d, FindExSearchNameMatch, nullptr, 0);
    do
    {
        uint64_t t[2] = {}; if (s_getLoadTime(locale, t, nullptr) != t || t[1] != 0x2222) continue;
        s_texts.push_back(Open((std::wstring(L"../../../Data/Game/Loco/eng.all/") + d.cFileName).c_str()));
    } while (FindNextFileW(h, &d));
    FindClose(h); return true;
}
void __fastcall LoadFormatStrings(void* locale) { Check(locale == s_locale && !s_texts.empty(), "text styles come after the texts"); s_formats++; }

// ---- Jarvis ----
const std::map<uint64_t, void*> s_places = {
    { 0x777B10, reinterpret_cast<void*>(&CachePackage) }, { 0x13BF820, reinterpret_cast<void*>(&LoadManifest) }, { 0x18BE2E0, reinterpret_cast<void*>(&LoadStringFiles) },
    { 0x18BD530, reinterpret_cast<void*>(&LoadFormatStrings) }, { 0x18BBDC0, reinterpret_cast<void*>(&GetLoadTime) }, { 0x2B211A0, &s_cachePointer },
    { 0x1E03268, &s_cacheVtable }, { 0x2C4C6A8, &s_mapPointer }, { 0x2C5C0E8, &s_databasePointer }, { 0x2AE4F78, s_zero } };
std::vector<uint8_t> s_exe;

void* GetPointer(uint64_t rva) { auto it = s_places.find(rva); if (it == s_places.end()) { Check(false, "an unknown place was asked for"); return nullptr; } return it->second; }
bool Read(const void* target, void* out, size_t size)
{
    for (auto& p : s_places)
        if (p.second == target && p.first < 0x1DBB000)                              // code: what the real game has there
        {
            auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(&s_exe[reinterpret_cast<IMAGE_DOS_HEADER*>(s_exe.data())->e_lfanew]); auto text = IMAGE_FIRST_SECTION(nt);
            memcpy(out, &s_exe[p.first - text->VirtualAddress + text->PointerToRawData], size); if (s_changed && p.first == 0x18BBDC0) static_cast<uint8_t*>(out)[0] = 0xE9; return true;
        }
    memcpy(out, target, size); return true;
}
bool CreateHook(void* target, void* detour, void** original) { Check(target == reinterpret_cast<void*>(&GetLoadTime), "hooks only getLoadTime"); *original = target; s_queued = reinterpret_cast<Time>(detour); return true; }
bool RemoveHook(void*) { s_queued = nullptr; return true; }
bool s_enable; bool Enable(void*) { s_enable = true; return true; } bool Disable(void*) { s_enable = false; return true; }
bool Apply() { s_getLoadTime = s_enable ? s_queued : GetLoadTime; return true; }

int Size(const wchar_t* search, const wchar_t* find)
{
    WIN32_FIND_DATAW d; HANDLE h = FindFirstFileW(search, &d); if (h == INVALID_HANDLE_VALUE) return -1; int n = -1;
    do { if (_wcsicmp(d.cFileName, find) == 0) n = static_cast<int>(d.nFileSizeLow); } while (FindNextFileW(h, &d)); FindClose(h); return n;
}
int List(const wchar_t* search, const wchar_t* find)
{
    WIN32_FIND_DATAW d; int n = 0; HANDLE h = FindFirstFileW(search, &d); if (h == INVALID_HANDLE_VALUE) return -1;
    do { if (_wcsicmp(d.cFileName, find) == 0) n++; } while (FindNextFileW(h, &d));
    DWORD e = GetLastError(); FindClose(h); return e == ERROR_NO_MORE_FILES ? n : -2;
}
}

int wmain(int argc, wchar_t** argv)
{
    if (argc < 4) return 2;
    std::wstring which = argv[3]; s_changed = which == L"changed"; *reinterpret_cast<void**>(s_database + 0x368) = s_locale;
    HANDLE h = CreateFileW(argv[2], GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); if (h == INVALID_HANDLE_VALUE) return 2;
    s_exe.resize(GetFileSize(h, nullptr)); DWORD n; if (!ReadFile(h, s_exe.data(), static_cast<DWORD>(s_exe.size()), &n, nullptr)) return 2; CloseHandle(h);
    const wchar_t* cooked = L"..\\..\\MarvelGame\\CookedPCConsole\\"; auto in = [&](const wchar_t* f) { return std::wstring(cooked) + f; };
    Check(Open(in(L"New.upk").c_str()) == "(none)" && Open(in(L"AssetPackageCache.bin").c_str()) == "game", "before: only the game's files");

    // every start leaves its options, so that the test sees who was started how
    if (FILE* f = _wfopen(L"starts.txt", L"a")) { fwprintf(f, L"%ls\n", GetCommandLineW()); fclose(f); }
    HMODULE dll = LoadLibraryW(argv[1]); Check(dll != nullptr, "the plugin loads"); if (!dll) return 1;
    auto init = reinterpret_cast<Jarvis::PluginInitFunc>(GetProcAddress(dll, "JarvisPlugin_Init")); auto stop = reinterpret_cast<Jarvis::PluginShutdownFunc>(GetProcAddress(dll, "JarvisPlugin_Shutdown"));
    Check(init && stop, "Jarvis finds both functions"); if (!init || !stop) return 1;
    Jarvis::PluginApi api = { GetPointer, Read, CreateHook, RemoveHook, Enable, Disable, Apply }; Jarvis::PluginMetadata about{}; Jarvis::PluginInitData data{};
    data.apiVersion = Jarvis::kCurrentApiVersion; strcpy(data.gameVersion, which == L"version" ? "1.48.0.1712" : "1.52.0.1700"); data.api = &api; data.metadata = &about;
    auto result = init(&data);

    if (which != L"content")
    {
        Check(result == (which == L"nothing" ? Jarvis::ePIR_Success : Jarvis::ePIR_IncompatibleGameVersion), "the right answer to Jarvis");
        Check(s_packages.empty() && s_manifest.empty() && s_texts.empty() && s_formats == 0, "nothing was called");
        Check(Open(in(L"New.upk").c_str()) == "(none)" && Open(in(L"AssetPackageCache.bin").c_str()) == "game", "nothing was hooked");
        return s_bad;
    }
    Check(result == Jarvis::ePIR_Success, "started"); printf("     %s %s by %s: %s\n", about.name, about.version, about.developer, about.description);
    Check(s_packages.size() == 2 && (s_packages[0] == in(L"New.upk") || s_packages[1] == in(L"New.upk")), "both packages are added to the list, with the game's kind of path");
    Check(s_manifest == "ours", "the texture list was read again, ours"); Check(s_formats == 1, "text styles were read again");
    Check(s_texts.size() == 2 && s_texts[0] == "ours" && s_texts[1] == "game", "texts: ours where there is one, the game's for the rest");
    Check(s_getLoadTime == GetLoadTime, "the hook on getLoadTime is gone again");
    Check(Open(in(L"New.upk").c_str()) == "ours" && Open(in(L"AssetPackageCache.bin").c_str()) == "ours" && Open(in(L"Old.upk").c_str()) == "game", "opening files");
    Check(Open(L"../../MarvelGame/cookedpcconsole/NEW.UPK") == "ours", "opening with / and other capitals");
    Check(ReadHandle(CreateFileA("..\\..\\MarvelGame\\CookedPCConsole\\New.upk", GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr)) == "ours", "opening with CreateFileA");
    Check(Open(in(L"AssetPackageCache.bin").c_str(), GENERIC_READ | GENERIC_WRITE) == "game", "writing never goes to ours");
    Check(Open(L"..\\..\\..\\Data\\AssetPackageCache.bin") == "(none)", "other folders stay as they are");
    Check(GetFileAttributesW(in(L"New.upk").c_str()) != INVALID_FILE_ATTRIBUTES && GetFileAttributesW(in(L"No.upk").c_str()) == INVALID_FILE_ATTRIBUTES, "file attributes");
    Check(List(in(L"*.*").c_str(), L"New.upk") == 1 && List(in(L"*.upk").c_str(), L"Old.upk") == 1, "listing shows ours too");
    Check(List(in(L"*.*").c_str(), L"AssetPackageCache.bin") == 1, "files both have are listed once"); Check(List(in(L"O*.upk").c_str(), L"New.upk") == 0, "listing follows the pattern");
    int real = Size(L"..\\..\\..\\Data\\content\\*", L"AssetPackageCache.bin"); Check(real > 5 && Size(in(L"*.*").c_str(), L"AssetPackageCache.bin") == real && Size(in(L"AssetPackageCache.bin").c_str(), L"AssetPackageCache.bin") == real, "listing shows the size of ours");
    Check(Size(L"..\\..\\..\\Data\\Game\\Loco\\eng.all\\*.string", L"a.string") == real && Size(in(L"Old.upk").c_str(), L"Old.upk") == 5, "and of our texts, and leaves the rest"); Check(List(in(L"New.upk").c_str(), L"New.upk") == 1 && List(in(L"No.upk").c_str(), L"No.upk") == -1, "looking for one file by name");
    Check(GetLastError() == ERROR_FILE_NOT_FOUND, "the right error when there is nothing"); Check(Open(in(L"New.upk").c_str(), GENERIC_READ | FILE_WRITE_ATTRIBUTES) != "x", "still standing");
    stop(); Check(Open(in(L"New.upk").c_str()) == "ours", "still works after Jarvis' goodbye");
    return s_bad;
}
