// Content Folder: a Jarvis plugin that lets the game load new packages, lists and texts from <game>\Data\content,
// so that nothing in the game's own folders has to be replaced.
//
// Jarvis starts plugins after the game's own start-up step (ClientApp::Initialize). By then the game has already read
// three things: the list of its packages, TextureFileCacheManifest.bin and the texts. So this does two jobs:
//   1. from now on, opening a file that is also in the content folder opens ours (the hooks on file functions below)
//   2. the three things that were read too early are read again, with the game's own functions (Reread...)
// AssetPackageCache.bin and all packages are opened later, so job 1 is enough for those.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <share.h>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "PluginApi.h"

namespace
{

constexpr const char* kVersion = "1.1.0";
constexpr const char* kGameVersion = "1.52.0.1700";

// ---- Places in MarvelHeroesOmega.exe 1.52.0.1700 (64-bit), relative to its start ----

constexpr uint64_t kPackageFileCache = 0x2B211A0;       // GPackageFileCache: FMapPackageFileCache*
constexpr uint64_t kPackageFileCacheVtable = 0x1E03268; // [0] CachePaths, [1] CachePackage
constexpr uint64_t kTextureManifest = 0x2C4C6A8;        // the texture list: TMap*, null when the game's own was empty
constexpr uint64_t kGameDatabase = 0x2C5C0E8;           // Gazillion::GameDatabase*
constexpr size_t kLocaleOffset = 0x328 + 0x40;          // GameDatabase -> LocaleManager -> current Locale*
constexpr size_t kLocaleDirectoryOffset = 8;            // Locale -> its folder (a StringT)
constexpr uint64_t kNoTime = 0x2AE4F78;                 // Gazillion::Time<DateTime>::Zero: vtable, value

struct Function { uint64_t rva; uint8_t start[24]; const char* name; };

// The first bytes are checked before anything is changed: another build of the game is left alone
constexpr Function kCachePackage = { 0x777B10, { 0x44,0x89,0x4c,0x24,0x20,0x44,0x89,0x44,0x24,0x18,0x48,0x89,0x4c,0x24,0x08,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41 }, "CachePackage" };
constexpr Function kLoadManifest = { 0x13BF820, { 0x40,0x57,0x48,0x81,0xec,0xc0,0x00,0x00,0x00,0x48,0xc7,0x44,0x24,0x20,0xfe,0xff,0xff,0xff,0x48,0x89,0x9c,0x24,0xd0,0x00 }, "LoadFromDisk" };
constexpr Function kLoadStringFiles = { 0x18BE2E0, { 0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x48,0x89,0x7c,0x24,0x18,0x55,0x41,0x56,0x41,0x57,0x48,0x8d,0xac,0x24 }, "loadStringFilesInDirectory" };
constexpr Function kLoadFormatStrings = { 0x18BD530, { 0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8d,0x6c,0x24,0xe8,0x48,0x81,0xec,0x18,0x01,0x00 }, "loadFormatStrings" };
constexpr Function kGetLoadTime = { 0x18BBDC0, { 0x40,0x53,0x48,0x83,0xec,0x20,0x49,0x8b,0x40,0x40,0x48,0x8b,0xda,0x4c,0x8b,0xc9,0x48,0x85,0xc0,0x75,0x13,0x49,0x83,0x78 }, "getLoadTime" };

struct FString { const wchar_t* data; int32_t num; int32_t max; };   // Unreal's string: num counts the 0 at the end

using CachePackageFn = int32_t(__fastcall*)(void* cache, const wchar_t* path, int32_t overrideDupe, int32_t warnIfExists);
using LoadManifestFn = int32_t(__fastcall*)(void* manifest, const FString* path);
using LoadStringFilesFn = bool(__fastcall*)(void* locale, void* directory);
using LoadFormatStringsFn = void(__fastcall*)(void* locale);
using GetLoadTimeFn = void*(__fastcall*)(void* locale, void* outTime, void* path);

const Jarvis::PluginApi* s_api = nullptr;

// ---- Log: Plugins\ContentFolder.log ----

std::wstring s_logPath;
std::mutex s_logLock;

void Log(const char* format, ...)
{
    std::lock_guard<std::mutex> guard(s_logLock);
    FILE* f = _wfsopen(s_logPath.c_str(), L"a", _SH_DENYNO);
    if (!f)
        return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(f, "%02d:%02d:%02d ", t.wHour, t.wMinute, t.wSecond);
    va_list args;
    va_start(args, format);
    vfprintf(f, format, args);
    va_end(args);
    fputc('\n', f);
    fclose(f);
}

// Unlike %ls, this also takes letters that aren't in the computer's own language
std::string Utf8(const std::wstring& s)
{
    std::string out(s.size() * 3, 0);
    out.resize(s.empty() ? 0 : WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &out[0], static_cast<int>(out.size()), nullptr, nullptr));
    return out;
}

// ---- The content folder ----

std::wstring s_folder;
std::unordered_map<std::wstring, std::wstring> s_files;     // "name.upk" in lower case -> full path of ours
std::unordered_map<std::wstring, std::wstring> s_texts;     // "eng.all\name.string" in lower case -> full path of ours

std::wstring Normal(const wchar_t* path)
{
    std::wstring s(path);
    if (!s.empty())
        CharLowerBuffW(&s[0], static_cast<DWORD>(s.size()));
    for (auto& c : s)
        if (c == L'/')
            c = L'\\';
    return s;
}

bool EndsWith(const std::wstring& s, const wchar_t* end)
{
    size_t n = wcslen(end);
    return s.size() >= n && s.compare(s.size() - n, n, end) == 0;
}

template <typename Do> void EachIn(const std::wstring& search, Do&& what)
{
    WIN32_FIND_DATAW data;
    HANDLE h = FindFirstFileW(search.c_str(), &data);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do
    {
        what(data);
    } while (FindNextFileW(h, &data));
    FindClose(h);
}

void ReadFolder()
{
    EachIn(s_folder + L"\\*", [](const WIN32_FIND_DATAW& f)
    {
        if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            s_files[Normal(f.cFileName)] = s_folder + L"\\" + f.cFileName;
    });
    std::wstring loco = s_folder + L"\\Loco\\";
    EachIn(loco + L"*", [&](const WIN32_FIND_DATAW& d)
    {
        std::wstring language = d.cFileName;
        if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || language == L"." || language == L"..")
            return;
        EachIn(loco + language + L"\\*.string", [&](const WIN32_FIND_DATAW& f)
        {
            if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                s_texts[Normal((language + L"\\" + f.cFileName).c_str())] = loco + language + L"\\" + f.cFileName;
        });
    });
}

// Our copy of a file the game asks for ("...\CookedPCConsole\name" or "...\Loco\<language>\name"), or nothing
const std::wstring* Ours(const wchar_t* path)
{
    if (!path)
        return nullptr;
    std::wstring p = Normal(path);
    size_t slash = p.find_last_of(L'\\');
    if (slash == std::wstring::npos)
        return nullptr;
    std::wstring folder = p.substr(0, slash);
    if (EndsWith(folder, L"\\cookedpcconsole"))
    {
        auto it = s_files.find(p.substr(slash + 1));
        return it == s_files.end() ? nullptr : &it->second;
    }
    size_t before = folder.find_last_of(L'\\');
    if (before != std::wstring::npos && EndsWith(folder.substr(0, before), L"\\loco"))
    {
        auto it = s_texts.find(p.substr(before + 1));
        return it == s_texts.end() ? nullptr : &it->second;
    }
    return nullptr;
}

// ---- The game's file functions ----

decltype(&CreateFileW) o_CreateFileW = CreateFileW;
decltype(&CreateFileA) o_CreateFileA = CreateFileA;
decltype(&GetFileAttributesW) o_GetFileAttributesW = GetFileAttributesW;
decltype(&FindFirstFileW) o_FindFirstFileW = FindFirstFileW;
decltype(&FindFirstFileExW) o_FindFirstFileExW = FindFirstFileExW;
decltype(&FindNextFileW) o_FindNextFileW = FindNextFileW;
decltype(&FindClose) o_FindClose = FindClose;

bool OnlyReads(DWORD access, DWORD disposition)
{
    return (access & (GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_ATTRIBUTES | DELETE | MAXIMUM_ALLOWED)) == 0 && disposition == OPEN_EXISTING;
}

HANDLE WINAPI Hook_CreateFileW(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition, DWORD flags, HANDLE tmpl)
{
    const std::wstring* ours = OnlyReads(access, disposition) ? Ours(name) : nullptr;
    return o_CreateFileW(ours ? ours->c_str() : name, access, share, sa, disposition, flags, tmpl);
}

HANDLE WINAPI Hook_CreateFileA(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition, DWORD flags, HANDLE tmpl)
{
    wchar_t wide[1024];
    if (name && OnlyReads(access, disposition) && MultiByteToWideChar(CP_ACP, 0, name, -1, wide, 1024) > 0)
        if (const std::wstring* ours = Ours(wide))
            return o_CreateFileW(ours->c_str(), access, share, sa, disposition, flags, tmpl);
    return o_CreateFileA(name, access, share, sa, disposition, flags, tmpl);
}

DWORD WINAPI Hook_GetFileAttributesW(LPCWSTR name)
{
    const std::wstring* ours = Ours(name);
    return o_GetFileAttributesW(ours ? ours->c_str() : name);
}

// Folder listings: what is ours is listed as ours (its size, not the size of the game's file of that name), and our files that the
// game's own CookedPCConsole doesn't have come after its own
struct Search { bool cooked; std::wstring language; std::vector<std::wstring> more; };
std::mutex s_searchLock;
std::unordered_map<HANDLE, Search> s_searches;

bool Matches(const wchar_t* pattern, const wchar_t* s)
{
    if (*pattern == 0)
        return *s == 0;
    if (*pattern == L'*')
        return Matches(pattern + 1, s) || (*s && Matches(pattern, s + 1));
    return *s && (*pattern == L'?' || *pattern == *s) && Matches(pattern + 1, s + 1);
}

bool Describe(const std::wstring& file, WIN32_FIND_DATAW* data)
{
    WIN32_FIND_DATAW one;
    HANDLE h = o_FindFirstFileW(file.c_str(), &one);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    o_FindClose(h);
    *data = one;
    return true;
}

void ShowOurs(const Search& search, WIN32_FIND_DATAW* data)
{
    auto& all = search.cooked ? s_files : s_texts;
    auto it = all.find(Normal(((search.cooked ? L"" : search.language + L"\\") + data->cFileName).c_str()));
    if (it != all.end())
        Describe(it->second, data);
}

HANDLE StartSearch(HANDLE h, LPCWSTR search, WIN32_FIND_DATAW* data)
{
    {
        // the number of a search that was closed elsewhere can come back
        std::lock_guard<std::mutex> guard(s_searchLock);
        s_searches.erase(h);
    }
    if (!search)
        return h;
    std::wstring p = Normal(search);
    size_t slash = p.find_last_of(L'\\');
    if (slash == std::wstring::npos)
        return h;
    std::wstring folder = p.substr(0, slash), pattern = p.substr(slash + 1);
    if (h == INVALID_HANDLE_VALUE)
    {
        // asking for one file by its name is a way to see if it is there
        const std::wstring* ours = pattern.find_first_of(L"*?") == std::wstring::npos ? Ours(search) : nullptr;
        return ours ? o_FindFirstFileW(ours->c_str(), data) : h;
    }
    Search now{ EndsWith(folder, L"\\cookedpcconsole"), {}, {} };
    if (now.cooked)
    {
        std::wstring real = std::wstring(search).substr(0, slash + 1);
        if (pattern == L"*.*")
            pattern = L"*";
        for (auto& file : s_files)
            if (Matches(pattern.c_str(), file.first.c_str()) && o_GetFileAttributesW((real + file.first).c_str()) == INVALID_FILE_ATTRIBUTES)
                now.more.push_back(file.second);
    }
    else
    {
        size_t before = folder.find_last_of(L'\\');
        if (before == std::wstring::npos || !EndsWith(folder.substr(0, before), L"\\loco"))
            return h;
        now.language = folder.substr(before + 1);
    }
    ShowOurs(now, data);
    std::lock_guard<std::mutex> guard(s_searchLock);
    s_searches[h] = std::move(now);
    return h;
}

HANDLE WINAPI Hook_FindFirstFileW(LPCWSTR search, LPWIN32_FIND_DATAW data)
{
    HANDLE h = o_FindFirstFileW(search, data);
    DWORD error = GetLastError();
    h = StartSearch(h, search, data);
    SetLastError(h == INVALID_HANDLE_VALUE ? error : ERROR_SUCCESS);
    return h;
}

HANDLE WINAPI Hook_FindFirstFileExW(LPCWSTR search, FINDEX_INFO_LEVELS level, LPVOID data, FINDEX_SEARCH_OPS op, LPVOID filter, DWORD flags)
{
    HANDLE h = o_FindFirstFileExW(search, level, data, op, filter, flags);
    DWORD error = GetLastError();
    if (op == FindExSearchNameMatch)
        h = StartSearch(h, search, static_cast<WIN32_FIND_DATAW*>(data));
    SetLastError(h == INVALID_HANDLE_VALUE ? error : ERROR_SUCCESS);
    return h;
}

BOOL WINAPI Hook_FindNextFileW(HANDLE h, LPWIN32_FIND_DATAW data)
{
    BOOL found = o_FindNextFileW(h, data);
    DWORD error = GetLastError();
    if (found || error == ERROR_NO_MORE_FILES)
    {
        std::lock_guard<std::mutex> guard(s_searchLock);
        auto it = s_searches.find(h);
        if (it != s_searches.end() && found)
            ShowOurs(it->second, data);
        while (it != s_searches.end() && !found && !it->second.more.empty())
        {
            std::wstring file = std::move(it->second.more.back());
            it->second.more.pop_back();
            found = Describe(file, data);
        }
    }
    SetLastError(found ? ERROR_SUCCESS : error);
    return found;
}

BOOL WINAPI Hook_FindClose(HANDLE h)
{
    {
        std::lock_guard<std::mutex> guard(s_searchLock);
        s_searches.erase(h);
    }
    return o_FindClose(h);
}

// Only the game's own table of imported functions is changed, so other programs' DLLs in the game keep the real ones
bool PatchImport(HMODULE module, const char* function, void* hook, void** original)
{
    auto base = reinterpret_cast<uint8_t*>(module);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    DWORD table = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    if (!table)
        return false;
    for (auto dll = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + table); dll->Name; dll++)
    {
        if (_stricmp(reinterpret_cast<char*>(base + dll->Name), "KERNEL32.dll") != 0 || !dll->OriginalFirstThunk)
            continue;
        auto name = reinterpret_cast<IMAGE_THUNK_DATA*>(base + dll->OriginalFirstThunk);
        auto slot = reinterpret_cast<IMAGE_THUNK_DATA*>(base + dll->FirstThunk);
        for (; name->u1.AddressOfData; name++, slot++)
        {
            if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal) || strcmp(reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + name->u1.AddressOfData)->Name, function) != 0)
                continue;
            void** place = reinterpret_cast<void**>(&slot->u1.Function);
            DWORD protection;
            if (!VirtualProtect(place, sizeof(void*), PAGE_READWRITE, &protection))
                return false;
            if (original)
                *original = *place;
            InterlockedExchangePointer(place, hook);
            VirtualProtect(place, sizeof(void*), protection, &protection);
            return true;
        }
    }
    return false;
}

bool HookFiles()
{
    HMODULE game = GetModuleHandleW(nullptr);
    bool ok = PatchImport(game, "CreateFileW", reinterpret_cast<void*>(&Hook_CreateFileW), reinterpret_cast<void**>(&o_CreateFileW));
    ok &= PatchImport(game, "CreateFileA", reinterpret_cast<void*>(&Hook_CreateFileA), reinterpret_cast<void**>(&o_CreateFileA));
    ok &= PatchImport(game, "GetFileAttributesW", reinterpret_cast<void*>(&Hook_GetFileAttributesW), reinterpret_cast<void**>(&o_GetFileAttributesW));
    ok &= PatchImport(game, "FindFirstFileW", reinterpret_cast<void*>(&Hook_FindFirstFileW), reinterpret_cast<void**>(&o_FindFirstFileW));
    ok &= PatchImport(game, "FindFirstFileExW", reinterpret_cast<void*>(&Hook_FindFirstFileExW), reinterpret_cast<void**>(&o_FindFirstFileExW));
    ok &= PatchImport(game, "FindNextFileW", reinterpret_cast<void*>(&Hook_FindNextFileW), reinterpret_cast<void**>(&o_FindNextFileW));
    ok &= PatchImport(game, "FindClose", reinterpret_cast<void*>(&Hook_FindClose), reinterpret_cast<void**>(&o_FindClose));
    // fopen and the like open files from the C runtime's own table
    if (HMODULE crt = GetModuleHandleW(L"MSVCR120.dll"))
        ok &= PatchImport(crt, "CreateFileW", reinterpret_cast<void*>(&Hook_CreateFileW), nullptr);
    return ok;
}

// ---- What the game read before plugins were started ----

template <typename T> T At(uint64_t rva) { return reinterpret_cast<T>(s_api->GetPointer(rva)); }

template <typename T> T ReadAt(uint64_t rva)
{
    T value{};
    s_api->Read(s_api->GetPointer(rva), &value, sizeof(value));
    return value;
}

bool IsKnownGame()
{
    for (const Function& f : { kCachePackage, kLoadManifest, kLoadStringFiles, kLoadFormatStrings, kGetLoadTime })
    {
        uint8_t now[sizeof(f.start)];
        if (!s_api->Read(s_api->GetPointer(f.rva), now, sizeof(now)) || memcmp(now, f.start, sizeof(now)) != 0)
        {
            Log("%s isn't where it is in %s: this is another build of the game, or something else has changed it. Nothing is loaded.", f.name, kGameVersion);
            return false;
        }
    }
    return true;
}

void RereadPackages()
{
    void* cache = ReadAt<void*>(kPackageFileCache);
    void* vtable = nullptr;
    if (!cache || !s_api->Read(cache, &vtable, sizeof(vtable)) || vtable != s_api->GetPointer(kPackageFileCacheVtable))
    {
        Log("The game's list of packages isn't there: new packages can't be added.");
        return;
    }
    auto cachePackage = At<CachePackageFn>(kCachePackage.rva);
    int count = 0;
    for (auto& file : s_files)
    {
        if (!EndsWith(file.first, L".upk"))
            continue;
        // the same path as the game's own have. The file is ours, because opening it goes through Hook_CreateFileW
        std::wstring name = file.second.substr(file.second.find_last_of(L'\\') + 1);
        cachePackage(cache, (L"..\\..\\MarvelGame\\CookedPCConsole\\" + name).c_str(), 1, 0);
        count++;
    }
    Log("%d packages added to the game's list", count);
}

void RereadTextureList()
{
    if (s_files.find(L"texturefilecachemanifest.bin") == s_files.end())
        return;
    void* manifest = ReadAt<void*>(kTextureManifest);
    if (!manifest)
    {
        Log("The game has no texture list: TextureFileCacheManifest.bin can't be loaded.");
        return;
    }
    const wchar_t path[] = L"..\\..\\MarvelGame\\CookedPCConsole\\TextureFileCacheManifest.bin";
    FString text = { path, static_cast<int32_t>(_countof(path)), static_cast<int32_t>(_countof(path)) };
    Log("TextureFileCacheManifest.bin: %s", At<LoadManifestFn>(kLoadManifest.rva)(manifest, &text) ? "loaded" : "NOT loaded");
}

// The game loads a text file again only when it is newer than the last time. With this it takes them all as never loaded,
// like at the start: each file's texts replace the ones that came from the file of that name.
void* __fastcall NeverLoaded(void*, void* outTime, void*)
{
    memcpy(outTime, s_api->GetPointer(kNoTime), 16);
    return outTime;
}

void RereadTexts()
{
    if (s_texts.empty())
        return;
    auto database = ReadAt<uint8_t*>(kGameDatabase);
    uint8_t* locale = nullptr;
    if (!database || !s_api->Read(database + kLocaleOffset, &locale, sizeof(locale)) || !locale)
    {
        Log("The game has no language yet: texts can't be loaded.");
        return;
    }
    void* getLoadTime = s_api->GetPointer(kGetLoadTime.rva);
    GetLoadTimeFn original = nullptr;
    if (!s_api->CreateHook(getLoadTime, reinterpret_cast<void*>(&NeverLoaded), reinterpret_cast<void**>(&original)))
    {
        Log("Jarvis can't hook getLoadTime: texts can't be loaded.");
        return;
    }
    bool ok = s_api->QueueEnableHook(getLoadTime) && s_api->ApplyQueued();
    if (ok)
    {
        ok = At<LoadStringFilesFn>(kLoadStringFiles.rva)(locale, locale + kLocaleDirectoryOffset);
        At<LoadFormatStringsFn>(kLoadFormatStrings.rva)(locale);    // these point into the texts that were just replaced
        s_api->QueueDisableHook(getLoadTime);
        s_api->ApplyQueued();
    }
    s_api->RemoveHook(getLoadTime);
    Log("Texts: %s (%d files in the content folder)", ok ? "loaded" : "NOT loaded", static_cast<int>(s_texts.size()));
}

// What people forget when they copy files by hand. None of it stops the plugin
void LogMistakes(const std::wstring& game)
{
    auto exists = [](const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; };
    if (exists(s_folder + L"\\GFx"))
        Log("Look out: Data\\content\\GFx isn't loaded from there. Move the folder GFx to Data.");
    if (exists(s_folder + L"\\content"))
        Log("Look out: there is a folder content in Data\\content. The files have to be in Data\\content itself.");
    if (s_files.empty() && s_texts.empty())
        return;
    for (const wchar_t* list : { L"AssetPackageCache.bin", L"TextureFileCacheManifest.bin" })
        if (s_files.find(Normal(list)) == s_files.end())
            Log("Look out: %s isn't in Data\\content. Without it, new models or pictures can be missing.", Utf8(list).c_str());
    if (Normal(GetCommandLineW()).find(L"-patchpak") == std::wstring::npos)
        Log("Look out: the game wasn't started with -patchpak, so Patch.sip isn't loaded.");
    else if (Normal(GetCommandLineW()).find(L"-patchpak=") == std::wstring::npos && !exists(game + L"\\Data\\Game\\Patch.sip"))
        Log("Look out: there is no Patch.sip in Data\\Game.");
}

// Jarvis only loads Patch.sip when the game is started with -patchpak, and it has decided that before plugins start. Nobody should have
// to know: when a build is in the game and the option is missing, the game starts once more with it. That is seconds after the first
// start, before there is a window, and it works from Steam and from every launcher. -nopatchpak turns it off.
bool StartAgainWithPatch(const std::wstring& game, const std::wstring& binaries, const wchar_t* exe)
{
    auto exists = [](const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; };
    std::wstring mark = binaries + L"\\Plugins\\ContentFolder.restart", options = Normal(GetCommandLineW());
    if (options.find(L"-patchpak") != std::wstring::npos)
    {
        DeleteFileW(mark.c_str());
        return false;
    }
    bool build = !s_files.empty() || !s_texts.empty() || exists(game + L"\\MH Content Creator\\in the game.json");
    if (!build || !exists(game + L"\\Data\\Game\\Patch.sip") || options.find(L"-nopatchpak") != std::wstring::npos)
        return false;

    // If the last try never got here with the option, something starts the game anew without it: not again and again
    WIN32_FILE_ATTRIBUTE_DATA last;
    if (GetFileAttributesExW(mark.c_str(), GetFileExInfoStandard, &last))
    {
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        ULARGE_INTEGER a{ { last.ftLastWriteTime.dwLowDateTime, last.ftLastWriteTime.dwHighDateTime } }, b{ { now.dwLowDateTime, now.dwHighDateTime } };
        if (b.QuadPart >= a.QuadPart && b.QuadPart - a.QuadPart < 3ull * 60 * 10000000)
        {
            Log("Look out: starting the game again with -patchpak didn't work. Add -patchpak to its start options yourself.");
            return false;
        }
        DeleteFileW(mark.c_str());
    }
    HANDLE h = CreateFileW(mark.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    CloseHandle(h);

    std::wstring line = std::wstring(GetCommandLineW()) + L" -patchpak";
    STARTUPINFOW how{ sizeof(how) };
    PROCESS_INFORMATION started{};
    if (!CreateProcessW(exe, &line[0], nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr, &how, &started))
    {
        Log("Look out: the game can't be started again with -patchpak (error %lu). Add -patchpak to its start options yourself.", GetLastError());
        DeleteFileW(mark.c_str());
        return false;
    }
    Log("The game was started without -patchpak: starting it again with it");
    AllowSetForegroundWindow(started.dwProcessId);
    ResumeThread(started.hThread);
    TerminateProcess(GetCurrentProcess(), 0);
    return true;
}

std::wstring Up(std::wstring path, int levels)
{
    while (levels-- > 0)
    {
        size_t slash = path.find_last_of(L'\\');
        if (slash == std::wstring::npos)
            return {};
        path.resize(slash);
    }
    return path;
}

}  // namespace

extern "C" __declspec(dllexport) Jarvis::PluginInitResult JarvisPlugin_Init(Jarvis::PluginInitData* initData)
{
    if (initData->apiVersion != Jarvis::kCurrentApiVersion)
        return Jarvis::ePIR_IncompatibleApiVersion;
    if (std::strcmp(initData->gameVersion, kGameVersion) != 0)
        return Jarvis::ePIR_IncompatibleGameVersion;
    s_api = initData->api;

    wchar_t exe[1024];
    DWORD length = GetModuleFileNameW(nullptr, exe, 1024);
    if (length == 0 || length >= 1024)
        return Jarvis::ePIR_GenericFailure;
    std::wstring binaries = Up(exe, 1), game = Up(exe, 4);      // <game>\UnrealEngine3\Binaries\Win64\the exe
    if (game.empty())
        return Jarvis::ePIR_GenericFailure;
    s_logPath = binaries + L"\\Plugins\\ContentFolder.log";
    s_folder = game + L"\\Data\\content";
    DeleteFileW(s_logPath.c_str());

    ReadFolder();
    Log("Content Folder %s: %d files and %d text files in %s", kVersion, static_cast<int>(s_files.size()), static_cast<int>(s_texts.size()), Utf8(s_folder).c_str());
    if (StartAgainWithPatch(game, binaries, exe))
        return Jarvis::ePIR_GenericFailure;
    LogMistakes(game);

    if (!s_files.empty() || !s_texts.empty())
    {
        if (!IsKnownGame())
            return Jarvis::ePIR_IncompatibleGameVersion;
        if (!HookFiles())
            Log("Not all of the game's file functions could be hooked: some files may not load.");
        RereadTextureList();
        RereadPackages();
        RereadTexts();
    }

    Jarvis::PluginMetadata& about = *initData->metadata;
    std::snprintf(about.name, sizeof(about.name), "Content Folder");
    std::snprintf(about.version, sizeof(about.version), "%s", kVersion);
    std::snprintf(about.developer, sizeof(about.developer), "COA");
    std::snprintf(about.description, sizeof(about.description), "Loads new packages, lists and texts from Data\\content, so nothing in the game has to be replaced. %d files now.",
        static_cast<int>(s_files.size() + s_texts.size()));
    return Jarvis::ePIR_Success;
}

extern "C" __declspec(dllexport) void JarvisPlugin_Shutdown()
{
    // Jarvis keeps the DLL loaded, and the game still closes files after this: the file functions stay as they are
}
