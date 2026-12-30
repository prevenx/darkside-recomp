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
void install(const Plan& p, Work& w);  // throws Fail or Cancelled
