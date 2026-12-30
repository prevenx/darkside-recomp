// From the player's dump to a game that runs: check, extract, translate, compile, link, try out, and only then replace the old build.
#include "launcher.h"
#include "build.h"
#include <algorithm>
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
void fetch_tools(const std::wstring& dir, Work& w, const std::wstring& from) {
    const Archive& a = on_wine() ? TAR : ZIP;
    std::wstring base = dir + L"\\toolchain", part = base + L"\\" + a.file;
    make_dirs(base);
    if (!from.empty()) part = from;  // a copy that is already here
    else {
        w.step("Downloading build tools");
        struct Net { HINTERNET h; ~Net() { if (h) WinHttpCloseHandle(h); } operator HINTERNET() const { return h; } };
        Net s = {WinHttpOpen(L"launcher", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, 0, 0, 0)}, c = {WinHttpConnect(s, FROM, INTERNET_DEFAULT_HTTPS_PORT, 0)};
        FILE* f = _wfopen(part.c_str(), L"wb");
        if (!f) throw Fail("cannot write " + narrow(part));
        auto stop = [&](const std::string& why) { fclose(f); DeleteFileW(part.c_str()); if (w.cancel) throw Cancelled(); throw Fail(why); };
        Bytes b(1 << 16);
        u64 done = 0;
        // Now and then the server gives a connection a trickle only. A new one, going on from the same place, is usually fast.
        for (int again = 0; done < a.size; again++) {
            Net q = {WinHttpOpenRequest(c, L"GET", where_from().c_str(), 0, 0, 0, WINHTTP_FLAG_SECURE)};
            std::wstring range = L"Range: bytes=" + std::to_wstring(done) + L"-";
            DWORD status = 0, len = sizeof status, n = 0;
            bool ok = WinHttpSendRequest(q, range.c_str(), (DWORD)-1, 0, 0, 0, 0) && WinHttpReceiveResponse(q, 0) && WinHttpQueryHeaders(q, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, 0, &status, &len, 0);
            if (!ok || (status != 206 && (status != 200 || done))) {
                if (w.cancel || again > 20 || (ok && status < 500)) stop("the download failed (code " + std::to_string(status ? status : GetLastError()) + "). Check the internet connection.");
                Sleep(1000);
                continue;
            }
            DWORD since = GetTickCount();
            for (u64 from = done; done < a.size;) {
                if (w.cancel) stop("");
                if (!WinHttpReadData(q, b.data(), (DWORD)b.size(), &n) || !n) { if (again > 20) stop("the download was interrupted"); Sleep(500); break; }
                if (fwrite(b.data(), 1, n, f) != n) stop("cannot write " + narrow(part) + ". Is the disk full?");
                w.part = (float)(done += n) / a.size;
                DWORD t = GetTickCount() - since;
                if (t > 3000) { if ((done - from) / t < 300 && again < 12) break; since += t; from = done; }  // less than 300 KB a second
            }
        }
        fclose(f);
    }
    w.step("Checking and unpacking build tools");
    { Bytes b = read_file(part); if (sha256(b.data(), b.size()) != a.hash) { if (from.empty()) DeleteFileW(part.c_str()); throw Fail("the downloaded file does not match its official checksum, so it was not used"); } }
    std::string out;
    int code;
    if (on_wine()) code = run({L"/usr/bin/env", L"tar", L"-xf", wide(host_path(part)), L"-C", wide(host_path(base))}, out, w);
    else {
        wchar_t sys[MAX_PATH];
        GetSystemDirectoryW(sys, MAX_PATH);
        code = run({std::wstring(sys) + L"\\tar.exe", L"-xf", part, L"-C", base}, out, w);
    }
    if (from.empty()) DeleteFileW(part.c_str());
    if (code || find_tools(dir).empty()) throw Fail("the build tools cannot be unpacked: " + out);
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
    std::string list;
    for (auto& o : obj) { std::string p = narrow(name(o)); for (char& c : p) if (c == '\\') c = '/'; list += "\"" + p + "\"\n"; }
    for (const char* l : {"-ld3d11", "-ldxgi", "-ld3dcompiler", "-lwinmm", "-luser32", "-lgdi32", "-lole32", "-lwindowscodecs"}) list += std::string(l) + "\n";
    write_changed(work + L"\\link.txt", list);
    std::string out;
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
    int code = run({fresh, data}, out, w, 60000, environment({{L"DC_SMOKE", L"120"}, {L"DC_INI", ini}, {L"DC_NAND", nand}, {L"DC_PCM", L"NUL"}}).c_str(), p.dir);
    if (code || out.find("smoke test passed") == std::string::npos) {
        DeleteFileW(fresh.c_str());
        throw Fail(code == 99 ? "the new build showed no picture within a minute; the old one stays in place" : "the new build stopped by itself (code " + std::to_string(code) + "); the old one stays in place.\n" + last_lines(out));
    }
    w.step("Installing");
    if (exists(exe) && !MoveFileExW(exe.c_str(), (p.dir + L"\\darkside.old.exe").c_str(), MOVEFILE_REPLACE_EXISTING)) throw Fail("darkside.exe is in use; close the game and try again");
    if (!MoveFileExW(fresh.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING)) throw Fail("darkside.exe cannot be written");
    w.step("Done");
}
