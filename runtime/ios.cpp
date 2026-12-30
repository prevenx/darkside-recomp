// The Wii's IOS services the game talks to: disc, NAND file system, title info, system events.
#include "runtime.h"
#include <windows.h>
#include <algorithm>
#include <map>
#include <vector>

enum { FS_EINVAL = -101, FS_EACCES = -102, FS_EEXIST = -105, FS_ENOENT = -106, IPC_ENOENT = -6 };

// ---------------------------------------------------------------- disc image rebuilt from extracted files
struct DiscFile { u64 off; u32 size; std::string path; };
double g_mark[8];
static std::vector<DiscFile> g_disc;
static HANDLE g_open = INVALID_HANDLE_VALUE;
static size_t g_open_idx = (size_t)-1;

static void disc_init() {
    auto sys = [](u64 off, const char* name) {
        std::string p = g_data_dir + "/sys/" + name;
        WIN32_FILE_ATTRIBUTE_DATA a;
        if (!GetFileAttributesExA(p.c_str(), GetFileExInfoStandard, &a)) die("missing %s", p.c_str());
        g_disc.push_back({off, a.nFileSizeLow, p});
    };
    FILE* f = fopen((g_data_dir + "/sys/boot.bin").c_str(), "rb");
    u8 b[0x440];
    if (!f || fread(b, 1, sizeof b, f) != sizeof b) die("cannot read boot.bin");
    fclose(f);
    auto be = [&](u32 o) { return _byteswap_ulong(*(u32*)(b + o)); };
    sys(0, "boot.bin");
    sys(0x440, "bi2.bin");
    sys(0x2440, "apploader.img");
    sys((u64)be(0x420) << 2, "main.dol");
    sys((u64)be(0x424) << 2, "fst.bin");
    u32 fst = lwn(0x80000038), count = lwn(fst + 8), names = fst + count * 12;
    std::vector<std::pair<u32, std::string>> dirs = {{count, g_data_dir + "/files"}};
    for (u32 i = 1; i < count; i++) {
        while (i >= dirs.back().first) dirs.pop_back();
        u32 e = fst + i * 12, kind = lwn(e);
        std::string path = dirs.back().second + "/" + (const char*)(MEM + names + (kind & 0xFFFFFF));
        if (kind >> 24) dirs.push_back({lwn(e + 8), path});
        else if (lwn(e + 8)) g_disc.push_back({(u64)lwn(e + 4) << 2, lwn(e + 8), path});
    }
    std::sort(g_disc.begin(), g_disc.end(), [](auto& x, auto& y) { return x.off < y.off; });
}

static bool disc_read(u64 off, u32 len, u8* out) {
    memset(out, 0, len);
    size_t i = std::upper_bound(g_disc.begin(), g_disc.end(), off, [](u64 o, const DiscFile& f) { return o < f.off; }) - g_disc.begin();
    for (i = i ? i - 1 : 0; i < g_disc.size() && g_disc[i].off < off + len; i++) {
        DiscFile& f = g_disc[i];
        u64 from = off > f.off ? off : f.off, to = off + len < f.off + f.size ? off + len : f.off + f.size;
        if (from >= to) continue;
        if (g_open_idx != i) {
            if (g_open != INVALID_HANDLE_VALUE) CloseHandle(g_open);
            g_open = CreateFileA(f.path.c_str(), GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
            g_open_idx = i;
            if (g_open == INVALID_HANDLE_VALUE) die("cannot open disc file %s", f.path.c_str());
            logf("disc %.2f: %s\n", now_seconds(), f.path.c_str() + g_data_dir.size() + 1);
            static const char* marks = getenv("DC_MARK");  // DC_MARK=name,name,...: when each of these files was first opened, for DC_AUTO
            int n = 1;
            for (const char* m = marks; m && n < 8; m = strchr(m, ',') ? strchr(m, ',') + 1 : 0, n++)
                if (!g_mark[n] && f.path.find(std::string(m, strcspn(m, ","))) != std::string::npos) g_mark[n] = now_seconds();
        }
        if (f.path.size() > 7 && !f.path.compare(f.path.size() - 7, 7, ".txtres")) {  // the messages, with keys in place of Wii buttons
            static std::vector<u8> text;
            static size_t whose = (size_t)-1;
            if (whose != i) {
                DWORD got = 0;
                text.resize(f.size);
                SetFilePointer(g_open, 0, 0, FILE_BEGIN);
                if (!ReadFile(g_open, text.data(), f.size, &got, 0) || got != f.size) return false;
                prompt_text(text);
                whose = i;
            }
            memcpy(out + (from - off), text.data() + (from - f.off), to - from);
            continue;
        }
        LARGE_INTEGER at;
        at.QuadPart = (s64)(from - f.off);
        DWORD got = 0;
        SetFilePointerEx(g_open, at, 0, FILE_BEGIN);
        if (!ReadFile(g_open, out + (from - off), (DWORD)(to - from), &got, 0) || got != to - from) return false;
    }
    return true;
}

// Results: 1 = done, 2 = the drive reported an error, whose code is then asked for with E0.
static const u64 DISC_END = 0x118240000ull;  // single layer Wii disc
static u32 g_di_error;
static s32 di_ioctl(u32 cmd, u32 in, u32 out, u32 outlen) {
    if (cmd != 0xE0) g_di_error = 0;
    switch (cmd) {
    case 0x12: memset(gptr(out), 0, outlen); swn((u32)(gptr(out) - MEM) + 4, 0x20061008); return 1;
    case 0x70: return disc_read(0, outlen < 0x20 ? outlen : 0x20, gptr(out)) ? 1 : 2;
    case 0x71: {
        u32 len = lwn(in + 4), off = lwn(in + 8);
        if (len > outlen) len = outlen;
        if (((u64)off << 2) + len > DISC_END) { g_di_error = 0x052100; return 2; }  // block out of range
        if (disc_read((u64)off << 2, len, gptr(out))) return 1;
        g_di_error = 0x031100;  // unrecoverable read error
        return 2;
    }
    case 0x8D:  // unencrypted read: only the area outside the game partition, which the extracted files do not contain
        if (((u64)lwn(in + 8) << 2) + lwn(in + 4) > DISC_END) { g_di_error = 0x052100; return 2; }
        logf("ios: raw disc read at %08X answered with zeros\n", lwn(in + 8));
        memset(gptr(out), 0, outlen);
        return 1;
    case 0x88: swn((u32)(gptr(out) - MEM), 2); return 1;  // disc inserted
    case 0xE0: if (outlen >= 4) swn((u32)(gptr(out) - MEM), g_di_error); return 1;
    case 0xA4: g_di_error = 0x052000; return 2;  // ReportKey: retail drives reject it
    case 0x7A: case 0x95: if (outlen >= 4) swn((u32)(gptr(out) - MEM), 0); return 1;
    case 0x79: case 0x86: case 0x8A: case 0x8C: case 0xAB: case 0xE3: case 0xE4: return 1;
    }
    logf("ios: /dev/di ioctl %02X not implemented\n", cmd);
    return 1;
}

// ---------------------------------------------------------------- NAND as a host folder
static bool nand_path(const char* guest, std::string& host) {
    if (guest[0] != '/' || strlen(guest) >= 64 || strstr(guest, "..") || strpbrk(guest, ":\\*?\"<>|")) return false;
    host = g_nand_dir + guest;
    return true;
}
static void make_dirs(const std::string& path) {
    for (size_t i = g_nand_dir.size(); i != std::string::npos; i = path.find('/', i + 1))
        CreateDirectoryA(path.substr(0, i).c_str(), 0);
    CreateDirectoryA(path.c_str(), 0);
}
static s32 fs_ioctl(u32 cmd, u32 in, u32 out, u32 outlen) {
    const char* s = (const char*)gptr(in);
    std::string a, b;
    switch (cmd) {
    case 2: memset(gptr(out), 0, outlen); {
        static const u32 st[] = {0x4000, 0x7000, 0x1000, 0, 0x300, 0x1700, 0x100};  // plenty of free space
        for (u32 i = 0; i < 7 && i * 4 < outlen; i++) swn((u32)(gptr(out) - MEM) + i * 4, st[i]);
        return 0;
    }
    case 3: case 9: {
        if (!nand_path(s + 6, a)) return FS_EINVAL;
        if (GetFileAttributesA(a.c_str()) != INVALID_FILE_ATTRIBUTES) return FS_EEXIST;
        if (cmd == 3) return CreateDirectoryA(a.c_str(), 0) ? 0 : FS_ENOENT;
        HANDLE h = CreateFileA(a.c_str(), GENERIC_WRITE, 0, 0, CREATE_NEW, 0, 0);
        if (h == INVALID_HANDLE_VALUE) return FS_ENOENT;
        CloseHandle(h);
        return 0;
    }
    case 5: return 0;  // permissions are not kept
    case 6: {
        if (!nand_path(s, a)) return FS_EINVAL;
        if (GetFileAttributesA(a.c_str()) == INVALID_FILE_ATTRIBUTES) return FS_ENOENT;
        u8* o = gptr(out);
        memset(o, 0, outlen);
        if (outlen >= 0x4A) { strcpy((char*)o + 6, s); o[0x46] = o[0x47] = o[0x48] = 3; }
        return 0;
    }
    case 7: {
        if (!nand_path(s, a)) return FS_EINVAL;
        DWORD at = GetFileAttributesA(a.c_str());
        if (at == INVALID_FILE_ATTRIBUTES) return FS_ENOENT;
        return (at & FILE_ATTRIBUTE_DIRECTORY ? RemoveDirectoryA(a.c_str()) : DeleteFileA(a.c_str())) ? 0 : FS_EACCES;
    }
    case 8:
        if (!nand_path(s, a) || !nand_path(s + 64, b)) return FS_EINVAL;
        if (GetFileAttributesA(a.c_str()) == INVALID_FILE_ATTRIBUTES) return FS_ENOENT;
        return MoveFileExA(a.c_str(), b.c_str(), MOVEFILE_REPLACE_EXISTING) ? 0 : FS_EACCES;
    }
    logf("ios: /dev/fs ioctl %X not implemented\n", cmd);
    return 0;
}
static s32 fs_ioctlv(u32 cmd, u32 nin, u32 nout, u32 vec) {
    auto addr = [&](u32 i) { return lwn(vec + i * 8); };
    auto len = [&](u32 i) { return lwn(vec + i * 8 + 4); };
    std::string dir;
    if ((cmd != 4 && cmd != 0xC) || !nin || !nand_path((const char*)gptr(addr(0)), dir)) return FS_EINVAL;
    if (GetFileAttributesA(dir.c_str()) == INVALID_FILE_ATTRIBUTES) return FS_ENOENT;
    u32 count = 0, bytes = 0;
    bool names = cmd == 4 && nin == 2 && nout == 2;
    u32 max = names ? lwn(addr(1)) : 0;
    u8 *p = names ? gptr(addr(2)) : 0, *end = names ? p + len(2) : 0;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "/*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
            size_t n = strlen(fd.cFileName) + 1;
            if (names && count < max && p + n <= end) { memcpy(p, fd.cFileName, n); p += n; }
            count++;
            bytes += (fd.nFileSizeLow + 0x3FFF) & ~0x3FFFu;
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    if (cmd == 4) swn(addr(names ? 3 : 1), count);
    else { swn(addr(1), bytes >> 14); swn(addr(2), count + 1); }
    return 0;
}

// ---------------------------------------------------------------- title services
static const u64 TITLE = 0x0001000053424445ull;  // disc title "SBDE"
static s32 es_ioctlv(u32 cmd, u32 nin, u32 nout, u32 vec) {
    auto out = [&](u32 i) { return lwn(vec + (nin + i) * 8); };
    switch (cmd) {
    case 0x20: sdn(out(0), TITLE); return 0;
    case 0x1D: sprintf((char*)gptr(out(0)), "/title/%08x/%08x/data", (u32)(TITLE >> 32), (u32)TITLE); return 0;
    case 0x12: case 0x14: case 0x0E: swn(out(0), 0); return 0;
    }
    logf("ios: /dev/es ioctlv %02X (%u in, %u out) not implemented\n", cmd, nin, nout);
    for (u32 i = 0; i < nout; i++) memset(gptr(out(i)), 0, lwn(vec + (nin + i) * 8 + 4));
    return 0;
}

// ---------------------------------------------------------------- request dispatch
struct Handle { std::string dev; FILE* file = 0; };
static std::map<u32, Handle> g_handles;
static u32 g_next_fd = 1, g_event_hook;

void ios_init() {
    disc_init();
    char dir[64];
    sprintf(dir, "/title/%08x/%08x/data", (u32)(TITLE >> 32), (u32)TITLE);
    make_dirs(g_nand_dir + dir);
    make_dirs(g_nand_dir + "/shared2/sys");
    make_dirs(g_nand_dir + "/tmp");
}

static s32 ios_open(const char* path, u32 mode) {
    static const char* devs[] = {"/dev/di", "/dev/es", "/dev/fs", "/dev/stm/immediate", "/dev/stm/eventhook"};
    for (auto d : devs)
        if (!strcmp(path, d)) { g_handles[g_next_fd] = {d}; return (s32)g_next_fd++; }
    if (!strncmp(path, "/dev/", 5)) { logf("ios: no device %s\n", path); return IPC_ENOENT; }
    std::string host;
    if (!nand_path(path, host)) return FS_EINVAL;
    DWORD at = GetFileAttributesA(host.c_str());
    FILE* f = at == INVALID_FILE_ATTRIBUTES || at & FILE_ATTRIBUTE_DIRECTORY ? 0 : fopen(host.c_str(), mode & 2 ? "r+b" : "rb");
    logf("nand: open %s mode %u: %s\n", path, mode, f ? "ok" : "not found");
    if (!f) return FS_ENOENT;
    g_handles[g_next_fd] = {"file", f};
    return (s32)g_next_fd++;
}

void ios_request(u32 req) {
    u32 r = req & 0x3FFFFFFF;
    if (!guest_range_ok(r, 0x20)) die("IOS request at bad address %08X", req);
    auto arg = [&](u32 i) { return lwn(r + 0xC + i * 4); };
    u32 cmd = lwn(r), fd = lwn(r + 8);
    if (cmd == 1) { ipc_reply(req, ios_open((const char*)gptr(arg(0)), arg(1))); return; }
    auto it = g_handles.find(fd);
    if (it == g_handles.end()) { ipc_reply(req, FS_EINVAL); return; }
    Handle& h = it->second;
    s32 res = FS_EINVAL;
    const std::string dev = h.dev;
    const u32 in = cmd == 6 && guest_range_ok(arg(1), 12) ? arg(1) & 0x3FFFFFFF : 0;
    switch (cmd) {
    case 2:
        if (h.file) fclose(h.file);
        g_handles.erase(it);
        res = 0;
        break;
    case 3: case 4:
        if (!h.file || !guest_range_ok(arg(0), arg(1))) break;
        fseek(h.file, 0, SEEK_CUR);  // stdio needs this between reads and writes
        res = (s32)(cmd == 3 ? fread(gptr(arg(0)), 1, arg(1), h.file) : fwrite(gptr(arg(0)), 1, arg(1), h.file));
        if (cmd == 4 && (fflush(h.file) || res != (s32)arg(1))) res = FS_EACCES;
        break;
    case 5:
        if (!h.file || arg(1) > 2) break;
        res = fseek(h.file, (s32)arg(0), (int)arg(1)) ? FS_EINVAL : ftell(h.file);
        break;
    case 6:
        if (h.file && arg(0) == 11) {  // GetFileStats
            long pos = ftell(h.file);
            fseek(h.file, 0, SEEK_END);
            u32 o = arg(3) & 0x3FFFFFFF;
            swn(o, (u32)ftell(h.file));
            swn(o + 4, (u32)pos);
            fseek(h.file, pos, SEEK_SET);
            res = 0;
        } else if (h.dev == "/dev/di") res = di_ioctl(arg(0), arg(1) & 0x3FFFFFFF, arg(3), arg(4));
        else if (h.dev == "/dev/fs") res = fs_ioctl(arg(0), arg(1), arg(3), arg(4));
        else if (h.dev == "/dev/stm/eventhook") { g_event_hook = req; return; }  // answered only on power/reset
        else if (h.dev == "/dev/stm/immediate") {
            if (arg(0) == 0x3002 && g_event_hook) { ipc_reply(g_event_hook, 0); g_event_hook = 0; }
            res = 0;
        } else logf("ios: ioctl %X on %s\n", arg(0), h.dev.c_str());
        break;
    case 7: {
        u32 vec = arg(3) & 0x3FFFFFFF;
        if (h.dev == "/dev/es") res = es_ioctlv(arg(0), arg(1), arg(2), vec);
        else if (h.dev == "/dev/fs") res = fs_ioctlv(arg(0), arg(1), arg(2), vec);
        else if (h.dev == "/dev/di") res = 1;  // OpenPartition: only one partition exists here
        else logf("ios: ioctlv %X on %s\n", arg(0), h.dev.c_str());
        break;
    }
    default: logf("ios: unknown command %u\n", cmd);
    }
    static const bool trace = getenv("DC_IOS") != 0;
    if (trace) logf("ios: cmd %u %s args %X %X %X %X %X = %d (in %08X %08X %08X)\n", cmd, dev.c_str(), arg(0), arg(1), arg(2), arg(3), arg(4), res,
                    in ? lwn(in) : 0, in ? lwn(in + 4) : 0, in ? lwn(in + 8) : 0);
    ipc_reply(req, res);
}
