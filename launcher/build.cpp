// From the player's dump to a game that runs: check, extract, translate, compile, link, try out, and only then replace the old build.
#include "launcher.h"
#include "build.h"
#include <algorithm>
#include <filesystem>
#include <map>
#include <winhttp.h>

static const char* const DOL_HASH = "5a309167aac78d67f6fa6e2f4f5f743164134c93ee6c8a72efe08d1a5ce439d7";  // main.dol of SBDE08, revision 0

static char* (*CDECL unix_name)(const WCHAR*) = (char* (*CDECL)(const WCHAR*))(void*)GetProcAddress(GetModuleHandleW(L"kernel32"), "wine_get_unix_file_name");
bool on_wine() { return unix_name != 0; }
static std::string host_path(const std::wstring& p) {  // as a program outside Wine knows it
    char* u = unix_name(p.c_str());
    std::string s = u ? u : "";
    if (u) HeapFree(GetProcessHeap(), 0, u);
    return s;
}

// ---- running tools ----
static std::wstring quoted(const std::wstring& a) {
    if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) return a;
    std::wstring o = L"\"";
    for (size_t i = 0; i < a.size(); i++) {
        size_t n = 0;
        while (i < a.size() && a[i] == L'\\') { n++; i++; }
        if (i == a.size()) { o.append(n * 2, L'\\'); break; }
        if (a[i] == L'"') o.append(n * 2 + 1, L'\\'); else o.append(n, L'\\');
        o += a[i];
    }
    return o + L"\"";
}
typedef std::vector<std::wstring> Args;
static std::wstring command_line(const Args& args) {
    std::wstring line;
    for (auto& a : args) line += (line.empty() ? L"" : L" ") + quoted(a);
    return line;
}
// A Linux program, started from Wine. Wine neither waits for it nor passes it a pipe, so a shell writes output and result to a file.
static int run_host(const Args& args, std::string& output, Work& w) {
    wchar_t dir[MAX_PATH], file[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    if (!GetTempFileNameW(dir, L"dsr", 0, file)) throw Fail("cannot create a temporary file");
    Args a = {L"Z:\\bin\\sh", L"-c", L"\"$@\" >\"$0\" 2>&1; echo \"exit=$?.\" >>\"$0\"", wide(host_path(file))};
    a.insert(a.end(), args.begin(), args.end());
    std::wstring line = command_line(a);
    STARTUPINFOW si = {sizeof si};
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(a[0].c_str(), &line[0], 0, 0, FALSE, CREATE_NO_WINDOW, 0, 0, &si, &pi)) { DeleteFileW(file); throw Fail("cannot run " + narrow(args[0])); }
    if (pi.hProcess) { CloseHandle(pi.hProcess); CloseHandle(pi.hThread); }
    for (;;) {
        Sleep(20);
        if (w.cancel) throw Cancelled();  // the tool ends by itself a few seconds later
        Bytes b;
        try { b = read_file(file); } catch (Fail&) { continue; }
        output.assign(b.begin(), b.end());
        size_t k = output.rfind("exit=");
        if (k == std::string::npos || output.find('.', k) == std::string::npos) continue;
        int code = atoi(output.c_str() + k + 5);
        output.resize(k);
        DeleteFileW(file);
        return code;
    }
}
// Runs a program without a window and collects what it prints.
static int run(const Args& args, std::string& output, Work& w, DWORD timeout = INFINITE, const wchar_t* env = 0, const std::wstring& cwd = L"") {
    if (args[0][0] == L'/') return run_host(args, output, w);
    std::wstring line = command_line(args);
    SECURITY_ATTRIBUTES sa = {sizeof sa, 0, TRUE};
    HANDLE r, wr, nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, 0);
    if (!CreatePipe(&r, &wr, &sa, 1 << 16)) throw Fail("cannot create a pipe");
    SetHandleInformation(r, HANDLE_FLAG_INHERIT, 0);
    // Only these handles go to the child. Otherwise tools started at the same moment would keep each other's output open.
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(0, 1, 0, &size);
    std::vector<u8> list(size);
    STARTUPINFOEXW si = {};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = nul;
    si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = wr;
    si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)list.data();
    HANDLE pass[2] = {nul, wr};
    InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size);
    UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, pass, sizeof pass, 0, 0);
    PROCESS_INFORMATION pi = {};
    BOOL ok = CreateProcessW(0, &line[0], 0, 0, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT | (env ? CREATE_UNICODE_ENVIRONMENT : 0), (void*)env, cwd.empty() ? 0 : cwd.c_str(), &si.StartupInfo, &pi);
    CloseHandle(wr);
    DeleteProcThreadAttributeList(si.lpAttributeList);
    CloseHandle(nul);
    if (!ok) { CloseHandle(r); throw Fail("cannot run " + narrow(args[0])); }
    DWORD start = GetTickCount(), n, code = 0;
    bool stopped = false;
    char buf[4096];
    for (;;) {
        if (!PeekNamedPipe(r, 0, 0, 0, &n, 0)) break;
        if (n) { if (!ReadFile(r, buf, sizeof buf, &n, 0) || !n) break; output.append(buf, n); continue; }
        if (!stopped && (w.cancel || GetTickCount() - start > timeout)) { stopped = true; TerminateProcess(pi.hProcess, 99); }
        if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) { if (!PeekNamedPipe(r, 0, 0, 0, &n, 0) || !n) break; continue; }
        Sleep(5);
    }
    CloseHandle(r);
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (w.cancel) throw Cancelled();
    return stopped ? 99 : (int)code;
}

// ---- toolchain ----
struct Archive { const wchar_t* file; const char* hash; u64 size; };
static const Archive ZIP = {L"llvm-mingw-20261215-ucrt-x86_64.zip", "3a8a99a53ba23f48e8f9c41214e3170a97aeb1b0b7d9dd2eb4e2c514669a2797", 190743735},
                     TAR = {L"llvm-mingw-20261215-ucrt-ubuntu-22.04-x86_64.tar.xz", "7f4e94c4c3a22644d55d161c15c3c0cb4aae2373a83af87e460bb8c0af7058be", 84086044};
static const wchar_t* const FROM = L"github.com";
static std::wstring where_from() { return std::wstring(L"/mstorsjo/llvm-mingw/releases/download/20261215/") + (on_wine() ? TAR : ZIP).file; }
std::string tools_offer() {
    const Archive& a = on_wine() ? TAR : ZIP;
    return narrow(a.file) + ", " + std::to_string(a.size / 1000000) + " MB, from github.com/mstorsjo/llvm-mingw (free and open source: Apache 2.0 with LLVM exceptions)";
}
std::wstring find_tools(const std::wstring& dir) {  // path of the C++ compiler, "" if there is none
    for (std::wstring base : {dir + L"\\toolchain", dir + L"\\..\\Source Code\\toolchain"}) {
        WIN32_FIND_DATAW f;
        HANDLE h = FindFirstFileW((base + L"\\*").c_str(), &f);
        if (h == INVALID_HANDLE_VALUE) continue;
        std::wstring found;
        do {
            std::wstring c = base + L"\\" + f.cFileName + L"\\bin\\x86_64-w64-mingw32-clang++";
            if (f.cFileName[0] == L'.') continue;
            if (on_wine() && exists(c)) found = wide(host_path(c.substr(0, c.find_last_of(L'\\')))) + L"/x86_64-w64-mingw32-clang++";  // it is a link, and its name tells the compiler what to do
            else if (exists(c + L".exe")) found = c + L".exe";
        } while (found.empty() && FindNextFileW(h, &f));
        FindClose(h);
        if (!found.empty()) return found;
    }
    return L"";
}
// Gets a file over HTTPS. The bar shows `before` + this file out of `total` bytes.
static void download(Work& w, const wchar_t* host, const std::wstring& path, u64 size, const std::wstring& to, u64 before, u64 total) {
    struct Net { HINTERNET h; ~Net() { if (h) WinHttpCloseHandle(h); } operator HINTERNET() const { return h; } };
    Net s = {WinHttpOpen(L"launcher", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, 0, 0, 0)}, c = {WinHttpConnect(s, host, INTERNET_DEFAULT_HTTPS_PORT, 0)};
    FILE* f = _wfopen(to.c_str(), L"wb");
    if (!f) throw Fail("cannot write " + narrow(to));
    auto stop = [&](const std::string& why) { fclose(f); DeleteFileW(to.c_str()); if (w.cancel) throw Cancelled(); throw Fail(why); };
    Bytes b(1 << 16);
    u64 done = 0;
    // Now and then the server gives a connection a trickle only. A new one, going on from the same place, is usually fast.
    for (int again = 0; done < size; again++) {
        Net q = {WinHttpOpenRequest(c, L"GET", path.c_str(), 0, 0, 0, WINHTTP_FLAG_SECURE)};
        std::wstring range = L"Range: bytes=" + std::to_wstring(done) + L"-";
        DWORD status = 0, len = sizeof status, n = 0;
        bool ok = WinHttpSendRequest(q, range.c_str(), (DWORD)-1, 0, 0, 0, 0) && WinHttpReceiveResponse(q, 0) && WinHttpQueryHeaders(q, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, 0, &status, &len, 0);
        if (!ok || (status != 206 && (status != 200 || done))) {
            if (w.cancel || again > 20 || (ok && status < 500)) stop("the download failed (code " + std::to_string(status ? status : GetLastError()) + "). Check the internet connection.");
            Sleep(1000);
            continue;
        }
        DWORD since = GetTickCount();
        for (u64 from = done; done < size;) {
            if (w.cancel) stop("");
            if (!WinHttpReadData(q, b.data(), (DWORD)b.size(), &n) || !n) { if (again > 20) stop("the download was interrupted"); Sleep(500); break; }
            if (fwrite(b.data(), 1, n, f) != n) stop("cannot write " + narrow(to) + ". Is the disk full?");
            w.part = (float)(before + (done += n)) / total;
            DWORD t = GetTickCount() - since;
            if (t > 3000) { if ((done - from) / t < 300 && again < 12) break; since += t; from = done; }  // less than 300 KB a second
        }
    }
    if (fclose(f)) { DeleteFileW(to.c_str()); throw Fail("cannot write " + narrow(to) + ". Is the disk full?"); }
}
static void check_file(const std::wstring& p, const char* hash) {
    Bytes b = read_file(p);
    if (sha256(b.data(), b.size()) != hash) throw Fail("the downloaded file does not match its checksum, so it was not used");
}
static int untar(const std::wstring& file, const std::wstring& to, const std::vector<std::wstring>& only, std::string& out, Work& w) {
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    // The archive lies in `to`. Windows' tar only opens names that fit the system's code page, so it gets the bare file name and starts there.
    Args a = {std::wstring(sys) + L"\\tar.exe", L"-xf", file.substr(file.find_last_of(L'\\') + 1)};
    a.insert(a.end(), only.begin(), only.end());
    return run(a, out, w, INFINITE, 0, to);
}
void fetch_tools(const std::wstring& dir, Work& w, const std::wstring& from) {
    const Archive& a = on_wine() ? TAR : ZIP;
    std::wstring base = dir + L"\\toolchain", part = base + L"\\" + a.file;
    make_dirs(base);
    if (!from.empty()) part = from;  // a copy that is already here
    else {
        w.step("Downloading build tools");
        download(w, FROM, where_from(), a.size, part, 0, a.size);
    }
    w.step("Checking and unpacking build tools");
    try { check_file(part, a.hash); } catch (Fail&) { if (from.empty()) DeleteFileW(part.c_str()); throw; }
    std::string out;
    int code = on_wine() ? run({L"/usr/bin/env", L"tar", L"-xf", wide(host_path(part)), L"-C", wide(host_path(base))}, out, w) : untar(part, base, {}, out, w);
    if (from.empty()) DeleteFileW(part.c_str());
    if (code || find_tools(dir).empty()) throw Fail("the build tools cannot be unpacked: " + out);
}

// ---- upscaler libraries ----
// They belong to their makers, so they are neither here nor in the repository: the player gets them from there and accepts the licence.
// Each version is the one the game was written for. The checksums of the archives are the official ones.
#define AMD L"/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/v2.4.0/Kits/FidelityFX/"
const std::vector<Library> LIBRARIES = {
    {"fsr", "AMD FSR 2.4.0", "AMD", "Upscaling (FSR 4 and FSR 3) and generated pictures. Works on most graphics cards.", "github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK",
     L"https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/blob/v2.4.0/Kits/FidelityFX/docs/license.md", L"raw.githubusercontent.com",
     {{AMD L"signedbin/amd_fidelityfx_loader_dx12.dll", 39184, "e2191d3c0828be45eb8affd4e3ec0378f2293adc345b772a7170edcf3b021ecb", {{L"", L"amd_fidelityfx_loader_dx12.dll"}}},
      {AMD L"signedbin/amd_fidelityfx_upscaler_dx12.dll", 57664272, "aad4fccccb29084a655f9a4f9f613bd22c8c03fb4a0f8840148cc6543b4ccace", {{L"", L"amd_fidelityfx_upscaler_dx12.dll"}}},
      {AMD L"signedbin/amd_fidelityfx_framegeneration_dx12.dll", 29679376, "e6843252f58b0341a0d80f6a20bc0d840643ee95bc48c22cac08745344577bb6", {{L"", L"amd_fidelityfx_framegeneration_dx12.dll"}}},
      {AMD L"docs/license.md", 65770, "32357259b965d6a8001e9e508ba60eda6034027c5923a7d226ffbaff813c2bfb", {{L"", L"licenses\\AMD FidelityFX.md"}}}}},
    {"xess", "Intel XeSS 3.0.2", "Intel", "Upscaling and generated pictures (XeSS-FG, with XeLL). Works on most graphics cards.", "github.com/intel/xess",
     L"https://github.com/intel/xess/blob/v3.0.2/LICENSE.txt", L"github.com",
     {{L"/intel/xess/releases/download/v3.0.2/XeSS_SDK_3.0.2.zip", 76839749, "88b8a373f30e33f3558a77a93e634f11b8132fc3047ea1a8edeead32b8471990",
       {{L"bin/libxess.dll", L"libxess.dll"}, {L"bin/libxess_fg.dll", L"libxess_fg.dll"}, {L"bin/libxell.dll", L"libxell.dll"}, {L"LICENSE.txt", L"licenses\\Intel XeSS.txt"}, {L"third-party-programs.txt", L"licenses\\Intel XeSS third party.txt"}}}}},
    {"dlss", "NVIDIA DLSS (Streamline 2.14.16)", "NVIDIA", "Upscaling for GeForce RTX cards, generated pictures for RTX 40 and newer. Not tested with this game yet.", "github.com/NVIDIA-RTX/Streamline",
     L"https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.16/external/ngx-sdk/license.txt", L"github.com",
     {{L"/NVIDIA-RTX/Streamline/releases/download/v2.14.16/streamline-sdk-v2.14.16.zip", 276016170, "32041e51db0cab709a271b72a352281b690c2abbd669a827809401a5dd23956b",
       {{L"bin/x64/sl.interposer.dll", L"sl.interposer.dll"}, {L"bin/x64/sl.common.dll", L"sl.common.dll"}, {L"bin/x64/sl.dlss.dll", L"sl.dlss.dll"}, {L"bin/x64/sl.dlss_g.dll", L"sl.dlss_g.dll"},
        {L"bin/x64/sl.reflex.dll", L"sl.reflex.dll"}, {L"bin/x64/sl.pcl.dll", L"sl.pcl.dll"}, {L"bin/x64/nvngx_dlss.dll", L"nvngx_dlss.dll"}, {L"bin/x64/nvngx_dlssg.dll", L"nvngx_dlssg.dll"},
        {L"bin/x64/nvngx_dlss.license.txt", L"licenses\\NVIDIA DLSS.txt"}, {L"bin/x64/reflex.license.txt", L"licenses\\NVIDIA Reflex.txt"}, {L"license.txt", L"licenses\\NVIDIA Streamline.txt"},
        {L"3rd-party-licenses.md", L"licenses\\NVIDIA Streamline third party.md"}}}}}};
#undef AMD
int library_mb(const Library& l) { u64 n = 0; for (auto& d : l.files) n += d.size; return (int)((n + 500000) / 1000000); }
bool have_library(const std::wstring& dir, const Library& l) {
    for (auto& d : l.files) for (auto& p : d.parts) if (!wcschr(p.to, L'\\') && !exists(dir + L"\\upscalers\\" + p.to)) return false;  // the licences may be missing
    return true;
}
void fetch_library(const std::wstring& dir, const Library& l, Work& w) {
    std::wstring base = dir + L"\\upscalers\\", tmp = base + L"unpacking.tmp";
    struct Tidy { std::wstring at; ~Tidy() { std::error_code e; std::filesystem::remove_all(at, e); } } tidy = {tmp};
    make_dirs(base + L"licenses");
    make_dirs(tmp);
    w.step("Downloading " + std::string(l.name));
    u64 total = 0, before = 0;
    for (auto& d : l.files) total += d.size;
    auto file = [&](size_t i) { return tmp + L"\\" + std::to_wstring(i); };
    for (size_t i = 0; i < l.files.size(); before += l.files[i++].size) download(w, l.host, l.files[i].path, l.files[i].size, file(i), before, total);
    w.step("Checking and unpacking " + std::string(l.name));
    for (size_t i = 0; i < l.files.size(); i++) check_file(file(i), l.files[i].hash);  // everything first, so that no half of a library is put in place
    std::vector<std::pair<std::wstring, std::wstring>> moves;
    for (size_t i = 0; i < l.files.size(); i++) {
        std::vector<std::wstring> only;
        for (auto& p : l.files[i].parts) {
            std::wstring from = p.in[0] ? tmp + L"\\" + p.in : file(i);
            for (wchar_t& c : from) if (c == L'/') c = L'\\';
            moves.push_back({from, base + p.to});
            if (p.in[0]) only.push_back(p.in);
        }
        std::string out;
        if (!only.empty() && untar(file(i), tmp, only, out, w)) throw Fail("the files cannot be unpacked: " + out);
    }
    for (auto& m : moves) if (!MoveFileExW(m.first.c_str(), m.second.c_str(), MOVEFILE_REPLACE_EXISTING)) throw Fail("cannot write " + narrow(m.second) + "; close the game and try again");
}

// ---- the build ----
static std::map<std::string, std::string> own_sources() {  // the runtime's source files, stored inside this program
    std::map<std::string, std::string> all;
    EnumResourceNamesW(0, L"SOURCE", [](HMODULE, LPCWSTR, LPWSTR name, LONG_PTR to) -> BOOL {
        HRSRC r = FindResourceW(0, name, L"SOURCE");
        std::string n = narrow(name);
        for (char& c : n) c = (char)tolower(c);
        (*(std::map<std::string, std::string>*)to)[n] = std::string((const char*)LockResource(LoadResource(0, r)), SizeofResource(0, r));
        return TRUE;
    }, (LONG_PTR)&all);
    return all;
}
static std::string last_lines(const std::string& s, size_t max = 1500) { return s.size() > max ? "...\n" + s.substr(s.size() - max) : s; }

// Compiles everything into `exe`. Objects whose source, headers and flags did not change are used again, so an interrupted build goes on where it was.
static void compile(const std::wstring& work, const std::wstring& cxx, const std::wstring& exe, const std::vector<std::wstring>& generated, Work& w) {
    bool host = cxx[0] == L'/';
    auto name = [&](const std::wstring& p) { return host ? wide(host_path(p)) : p; };
    std::vector<std::wstring> src = generated;
    std::string headers = narrow(cxx), guest_header;  // the game's own files only include guest.h, so changes to the rest leave them alone
    make_dirs(work + L"\\runtime");
    make_dirs(work + L"\\obj");
    size_t guest = src.size();
    for (auto& f : own_sources()) {
        std::wstring p = work + L"\\runtime\\" + wide(f.first);
        write_changed(p, f.second);
        if (f.first.size() > 4 && !f.first.compare(f.first.size() - 4, 4, ".cpp")) src.push_back(p); else headers += f.second;
        if (f.first == "guest.h") guest_header = f.second;
    }
    Bytes funcs = read_file(work + L"\\generated\\funcs.h");
    std::vector<std::wstring> obj(src.size());
    std::vector<size_t> todo, again;
    std::vector<std::string> keys(src.size());
    auto command = [&](size_t i) {
        Args a = {cxx, L"-std=gnu++17", L"-O2", L"-DNDEBUG", L"-mavx2", L"-mfma", L"-mlzcnt", L"-mpopcnt", L"-ffp-contract=off", L"-fno-strict-aliasing", L"-fwrapv", L"-w",
                  L"-D_CRT_SECURE_NO_WARNINGS", L"-DNOMINMAX", L"-I", name(work + L"\\runtime"), L"-c", name(src[i]), L"-o", name(obj[i])};
        return a;
    };
    for (size_t i = 0; i < src.size(); i++) {
        obj[i] = work + L"\\obj\\" + src[i].substr(src[i].find_last_of(L'\\') + 1) + L".o";
        Bytes b = read_file(src[i]);
        std::string k = (i < guest ? guest_header : headers) + (i == guest - 1 ? std::string(funcs.begin(), funcs.end()) : "") + std::string(b.begin(), b.end());
        for (auto& a : command(i)) k += narrow(a);
        keys[i] = sha256((const u8*)k.data(), k.size());
        std::string had;
        if (exists(obj[i]) && exists(obj[i] + L".key")) { Bytes h = read_file(obj[i] + L".key"); had.assign(h.begin(), h.end()); }
        if (had != keys[i]) todo.push_back(i);
    }
    MEMORYSTATUSEX mem = {sizeof mem};
    GlobalMemoryStatusEx(&mem);
    int threads = std::max(1, std::min(cores() - (cores() > 4), (int)(mem.ullTotalPhys >> 30)));  // about 1 GB each at worst; one core stays free for the player
    w.say(std::to_string(todo.size()) + " of " + std::to_string(src.size()) + " files to compile, " + std::to_string(threads) + " at a time");
    std::atomic<size_t> done(0);
    auto one = [&](size_t i, bool last_try) {
        std::string out;
        DeleteFileW((obj[i] + L".key").c_str());
        int code = run(command(i), out, w);
        if (code) {
            if (last_try) throw Fail("compiling failed at " + narrow(src[i].substr(src[i].find_last_of(L'\\') + 1)) + ":\n" + last_lines(out));
            std::lock_guard<std::mutex> l(w.m);
            again.push_back(i);
            return;
        }
        write_changed(obj[i] + L".key", keys[i]);
        w.part = (float)++done / todo.size();
    };
    parallel(todo.size(), threads, [&](size_t k) { one(todo[k], false); });
    for (size_t i : again) { w.say("trying again on its own: " + narrow(src[i].substr(src[i].find_last_of(L'\\') + 1))); one(i, true); }  // out of memory with all of them at once
    w.step("Linking");
    std::string list, out;
    // The game opens files by narrow names. This makes them UTF-8, so that it also runs in folders with letters the system's code page lacks.
    write_changed(work + L"\\game.rc", "1 24 { \"<assembly xmlns='urn:schemas-microsoft-com:asm.v1' manifestVersion='1.0'><application xmlns='urn:schemas-microsoft-com:asm.v3'><windowsSettings>"
        "<activeCodePage xmlns='http://schemas.microsoft.com/SMI/2019/WindowsSettings'>UTF-8</activeCodePage></windowsSettings></application></assembly>\" }\n");
    std::wstring windres = cxx;
    windres.replace(windres.rfind(L"clang++"), 7, L"windres");
    obj.push_back(work + L"\\obj\\game.res.o");
    if (run({windres, L"--no-preprocess", name(work + L"\\game.rc"), L"-O", L"coff", L"-o", name(obj.back())}, out, w)) throw Fail("the resources cannot be compiled:\n" + last_lines(out));
    for (auto& o : obj) { std::string p = narrow(name(o)); for (char& c : p) if (c == '\\') c = '/'; list += "\"" + p + "\"\n"; }
    for (const char* l : {"-ld3d11", "-ldxgi", "-ld3dcompiler", "-lwinmm", "-luser32", "-lgdi32", "-lole32", "-lwindowscodecs"}) list += std::string(l) + "\n";
    write_changed(work + L"\\link.txt", list);
    int code = run({cxx, L"-O2", L"-static", L"-s", L"-o", name(exe), L"@" + name(work + L"\\link.txt")}, out, w);
    if (code || !exists(exe)) throw Fail("the program cannot be linked:\n" + last_lines(out));
}

static std::wstring environment(const std::map<std::wstring, std::wstring>& extra) {
    std::wstring out;
    wchar_t* all = GetEnvironmentStringsW();
    for (wchar_t* p = all; *p; p += wcslen(p) + 1) { std::wstring l = p; if (!extra.count(l.substr(0, l.find(L'=', 1)))) out += l + L'\0'; }
    FreeEnvironmentStringsW(all);
    for (auto& e : extra) out += e.first + L"=" + e.second + L'\0';
    return out + L'\0';
}

void install(const Plan& p, Work& w) {
    std::wstring data = p.dir + L"\\game\\DATA", work = p.dir + L"\\build", fresh = p.dir + L"\\darkside.new.exe", exe = p.dir + L"\\darkside.exe";
    if (p.tools.empty()) throw Fail("the build tools are missing");
    make_dirs(p.dir + L"\\game\\nand");
    if (!p.dump.empty()) {
        w.step("Checking the dump");
        std::unique_ptr<Disc> d = open_disc(p.dump);
        w.say(d->format + ", " + d->id + ", revision " + std::to_string(d->version) + ", " + d->title);
        if (d->id != "SBDE08") throw Fail("this is " + (d->id.compare(0, 3, "SBD") ? "another game (" + d->id + ")" : "version " + d->id) + ". Only the American version, SBDE08, is supported so far.");
        if (d->needs_key && (p.key.empty() || !d->try_keys(read_file(p.key)))) throw Fail(p.key.empty() ? "this dump is encrypted; choose your key file first, or convert it to RVZ with Dolphin" : "no fitting key in that key file");
        u8 b[0x424 + 4], h[0x100];
        d->read(0, b, sizeof b);
        auto be = [](const u8* q) { return (u32)q[0] << 24 | q[1] << 16 | q[2] << 8 | q[3]; };
        u64 at = (u64)be(b + 0x420) * 4, size = 0;
        d->read(at, h, sizeof h);
        for (int i = 0; i < 18; i++) size = std::max<u64>(size, (u64)be(h + i * 4) + be(h + 0x90 + i * 4));
        if (size > 1 << 26) throw Fail("the dump is damaged: impossible program size");
        Bytes dol((size_t)size);
        d->read(at, dol.data(), dol.size());
        if (sha256(dol.data(), dol.size()) != DOL_HASH) throw Fail("the program in this dump differs from the American version, revision 0. The dump is damaged, modified, or another revision.");
        w.step("Extracting game data");
        u64 last = 0, n = extract(*d, data, {[&](u64 done, u64 total, const std::string&) { w.part = (float)done / total; last = total; }, &w.cancel, false});
        w.say(std::to_string(last >> 20) + " MB checked, " + std::to_string(n) + " files written");
    }
    if (!exists(data + L"\\sys\\main.dol")) throw Fail("there is no game data yet; choose a dump first");
    Bytes dol = read_file(data + L"\\sys\\main.dol");
    if (sha256(dol.data(), dol.size()) != DOL_HASH) throw Fail("main.dol in the game folder is not the supported version");
    w.step("Translating game code");
    make_dirs(work + L"\\generated");
    std::vector<std::wstring> gen = translate(dol, own_sources()["hooks.txt"], work + L"\\generated", [&](float f) { w.part = f; });
    w.say(std::to_string(gen.size()) + " C++ files");
    w.step("Compiling");
    DeleteFileW(fresh.c_str());
    compile(work, p.tools, fresh, gen, w);
    w.step("Test run");
    std::wstring ini = work + L"\\test.ini", nand = work + L"\\test-nand";
    make_dirs(nand);
    write_changed(ini, "[game]\nwidth=640\nheight=360\nscale=1\nfps=0\n");
    std::string out;
    int code = run({fresh, data}, out, w, 180000, environment({{L"DC_SMOKE", L"120"}, {L"DC_INI", ini}, {L"DC_NAND", nand}, {L"DC_PCM", L"NUL"}}).c_str(), p.dir);
    if (code || out.find("smoke test passed") == std::string::npos) {
        DeleteFileW(fresh.c_str());
        throw Fail(code == 99 ? "the new build showed no picture within three minutes; the old one stays in place" : "the new build stopped by itself (code " + std::to_string(code) + "); the old one stays in place.\n" + last_lines(out));
    }
    w.step("Installing");
    if (exists(exe) && !MoveFileExW(exe.c_str(), (p.dir + L"\\darkside.old.exe").c_str(), MOVEFILE_REPLACE_EXISTING)) throw Fail("darkside.exe is in use; close the game and try again");
    if (!MoveFileExW(fresh.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING)) throw Fail("darkside.exe cannot be written");
    w.step("Done");
}
