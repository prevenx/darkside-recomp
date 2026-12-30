// Shared by the parts of the launcher.
#pragma once
#ifndef UNICODE
#define UNICODE
#define _UNICODE
#endif
#define NOMINMAX
#include <windows.h>
#include <atomic>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;
typedef std::vector<u8> Bytes;
struct Fail { std::string what; explicit Fail(std::string s) : what(std::move(s)) {} };  // message for the player, UTF-8
struct Cancelled {};

// files.cpp
int cores();
void parallel(size_t n, int threads, const std::function<void(size_t)>& f);  // rethrows the first error
std::wstring wide(const std::string& utf8);
std::string narrow(const std::wstring& s);
bool exists(const std::wstring& p);
Bytes read_file(const std::wstring& p);
void write_changed(const std::wstring& p, const std::string& text);  // leaves the file alone when it already says this
void make_dirs(const std::wstring& p);
std::string sha256(const u8* p, size_t n);
void sha1(const u8* p, size_t n, u8 out[20]);

// recomp.cpp
std::vector<std::wstring> translate(const Bytes& dol, const std::string& hooks, const std::wstring& out, const std::function<void(float)>& progress);

// disc.cpp
struct Disc {
    std::string id, title, format;
    int version = 0;
    bool needs_key = false;  // encrypted, and no fitting key given yet
    virtual ~Disc() {}
    virtual bool try_keys(const Bytes& file) { (void)file; return true; }  // looks for the key anywhere in a file the player picked
    virtual void read(u64 off, u8* to, size_t n) = 0;                      // decoded data of the game partition
};
std::unique_ptr<Disc> open_disc(const std::wstring& path);
struct Extract { std::function<void(u64 done, u64 total, const std::string& name)> progress; std::atomic<bool>* cancel; bool only_compare; };
u64 extract(Disc& d, const std::wstring& data_dir, const Extract& how);  // returns how many files were new or different
Bytes unzstd(const u8* p, size_t n, size_t limit);
