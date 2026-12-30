// Patches written by the player: patches\NAME.ini next to the exe, switched on with NAME=1 under [patches] in settings.ini (the
// launcher does that). A file looks like this; numbers are hexadecimal, as many bytes as given are written:
//   [patch]            name=..., info=... and author=... are only shown in the launcher
//   [start]            80512340=3F800000     once, before the game starts
//   [always]           80512344=0000270F     again on every frame
// Only data can be changed this way. The game's code is compiled, so a change to that belongs in tools/hooks.txt and a new build.
#include "runtime.h"
#include <stdlib.h>
#include <vector>
#include <windows.h>

struct Write { u32 addr; std::vector<u8> bytes; };
static std::vector<Write> g_always;

static std::vector<Write> writes(const std::string& file, const char* section) {
    std::vector<Write> out;
    std::vector<char> text(65536);
    GetPrivateProfileSectionA(section, text.data(), (DWORD)text.size(), file.c_str());
    for (const char* p = text.data(); *p; p += strlen(p) + 1) {
        char* q;
        Write w = {(u32)strtoul(p, &q, 16), {}};
        bool ok = q != p && *q == '=';
        for (q++; ok && *q && *q != ';'; ) {
            if (*q == ' ') { q++; continue; }
            char two[3] = {q[0], q[1], 0}, *e;
            w.bytes.push_back((u8)strtoul(two, &e, 16));
            ok = e == two + 2;
            q += 2;
        }
        bool code = false;
        for (u32 i = 0; i < g_func_count; i++) code |= w.addr < g_funcs[i].end && w.addr + w.bytes.size() > g_funcs[i].start;
        if (ok && !w.bytes.empty() && !code && guest_range_ok(w.addr, (u32)w.bytes.size())) out.push_back(w);
        else logf("patch: %s: skipped \"%s\"%s\n", file.c_str(), p, code ? " (this is code, not data)" : "");
    }
    return out;
}
static void apply(const std::vector<Write>& w) { for (auto& x : w) memcpy(gptr(x.addr), x.bytes.data(), x.bytes.size()); }

void patches_load() {
    std::vector<char> text(65536);
    GetPrivateProfileSectionA("patches", text.data(), (DWORD)text.size(), settings_path().c_str());
    for (const char* p = text.data(); *p; p += strlen(p) + 1) {
        const char* e = strrchr(p, '=');
        if (!e || atoi(e + 1) != 1) continue;
        std::string name(p, e);
        if (name.find_first_of("\\/:") != std::string::npos) continue;
        std::string file = g_root + "\\patches\\" + name + ".ini";
        std::vector<Write> once = writes(file, "start"), keep = writes(file, "always");
        apply(once);
        g_always.insert(g_always.end(), keep.begin(), keep.end());
        logf("patch: %s, %zu + %zu writes\n", name.c_str(), once.size(), keep.size());
    }
}
void patches_frame() { apply(g_always); }
