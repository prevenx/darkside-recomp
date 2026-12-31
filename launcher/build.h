// The installation, run on a thread of its own while the window shows how far it is.
#pragma once
#include "launcher.h"

struct Work {
    std::mutex m;
    std::string now;               // step in progress
    std::vector<std::string> log;  // guarded by m, like `now`
    std::atomic<float> part{0};    // of the step
    std::atomic<int> steps{0};
    std::atomic<bool> cancel{false};
    void step(const std::string& s) { { std::lock_guard<std::mutex> l(m); now = s; } part = 0; steps++; say("== " + s); if (cancel) throw Cancelled(); }
    void say(const std::string& s) { std::lock_guard<std::mutex> l(m); log.push_back(s); if (echo) { fprintf(echo, "%s\n", s.c_str()); fflush(echo); } }
    FILE* echo = 0;
};
struct Plan { std::wstring dir, dump, key, tools; };  // no dump: only build again
enum { STEPS_FULL = 8, STEPS_BUILD = 6 };

bool on_wine();
std::string tools_offer();  // what would be downloaded: name, size, source, licence
std::wstring find_tools(const std::wstring& dir);
void fetch_tools(const std::wstring& dir, Work& w, const std::wstring& from);
struct Library {  // an upscaler, from its maker
    struct Part { const wchar_t *in, *to; };  // name inside the archive, "" for a plain file; name in the folder upscalers
    struct File { const wchar_t* path; u64 size; const char* hash; std::vector<Part> parts; };
    const char *id, *name, *maker, *what, *source;
    const wchar_t *licence, *host;
    std::vector<File> files;
};
extern const std::vector<Library> LIBRARIES;
int library_mb(const Library& l);
bool have_library(const std::wstring& dir, const Library& l);
void fetch_library(const std::wstring& dir, const Library& l, Work& w);
void install(const Plan& p, Work& w);  // throws Fail or Cancelled
