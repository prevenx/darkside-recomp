// Interfaces between the parts of the native runtime.
#pragma once
#include "guest.h"
#include <stdio.h>
#include <string>
#include <vector>

extern Ctx* g_cpu;
extern std::string g_data_dir;  // extracted disc (DATA)
extern std::string g_nand_dir;  // host folder standing in for the console's NAND

void logf(const char* fmt, ...);
[[noreturn]] void die(const char* fmt, ...);
void dump_guest(const char* why);

// Physical or virtual guest address -> host pointer (MEM1/MEM2 only).
inline u8* gptr(u32 a) { return MEM + (a & 0x3FFFFFFF); }
bool guest_range_ok(u32 a, u32 len);

double now_seconds();   // guest time
double real_seconds();  // host time
u64 timebase();

// settings.cpp
enum { CROSS_STYLES = 7 };  // 0 is the game's own crosshair
struct Settings {
    int upscale, framegen;  // UP_OFF, UP_FSR, UP_XESS, UP_DLSS, UP_FSR3; need DirectX 12
    int api;     // 0 DirectX 11, 1 DirectX 12, 2 Vulkan (DirectX 11 by DXVK, whose files the launcher puts in place)
    int scale, fullscreen, width, height, vsync, aniso, trilinear, fxaa, sharpen, brightness, contrast, gamma, saturation;
    int aspect;  // 0 16:9, 1 4:3, 2 same as the window, 3 16:10, 4 21:9, 5 32:9, 6 9:16
    int hud;     // how far the interface moves out to the edges of a wider or taller screen, percent
    int hdr, hdr_peak, hdr_white;            // brightness of glare and of plain white in nits
    int ao, rt_shadows, rt_reflect, shafts;  // strength of the added lighting, percent; 0 = off
    int relief, gloss;                       // depth and shine of surfaces, percent
    int fx_res;                              // size of that lighting: 0 rough to 3 as fine as the picture
    int tex_bias;                            // -2 soft to 2 very sharp textures
    int film_fill;                           // films fill a wide or tall screen, cut a little at the edges
    int vignette, grain, warmth;             // dark corners and film grain in percent; -100 cold to 100 warm
    int tex_hd, tex_dump;                    // enlarge textures or take them from textures/hd; write the originals to textures/original
    int fps;     // pictures per second at most; 0 = the game's own 30 or 60
    int pixelated, show_fps, cross_style, cross_color, cross_tint, cross_size, volume;
};
extern Settings g_set;
struct KeyBind { const char* name; int key; u32 bit; };  // bits above 0xFFFF: 1 reload, then stick left, right, up, down
extern KeyBind g_keys[20];
void settings_load();
std::string settings_path();
void patches_load();
void patches_frame();
// Where the picture sits in the window, and how much wider (ex) or taller (ey) it is than the console's 16:9 one.
void picture_rect(float cw, float ch, float& x, float& y, float& w, float& h, float& ex, float& ey);
void crosshair_pixels(int part, u32 size, u32* rgba);  // part: see cross_part() in gx.cpp

// hw.cpp
enum { IRQ_DI = 2, IRQ_SI = 3, IRQ_EXI = 4, IRQ_AI = 5, IRQ_DSP = 6, IRQ_VI = 8, IRQ_PE_TOKEN = 9, IRQ_PE_FINISH = 10, IRQ_CP = 11, IRQ_IPC = 14 };
void hw_tick();
bool irq_pending();
void dsp_set_irq(u32 bit);
void pe_finish();
void pe_token(u32 token, bool irq);

// prompts.cpp
void prompt_text(std::vector<u8>& file);  // turns Wii buttons in the messages into keys

// ios.cpp
void ios_init();
void ios_request(u32 addr);  // returns through ipc_reply, possibly later
void ipc_reply(u32 addr, s32 result);
extern double g_mark[8];  // see DC_MARK in ios.cpp

// dsp.cpp
void dsp_control_start(bool rom);
void dsp_mail_from_cpu(u32 mail);
u32 dsp_mail_peek();
u32 dsp_mail_pop();

// gx.cpp
void gx_burst(const u8* data, u32 len);  // GP FIFO contents, in order
bool gx_idle();  // nothing queued and nothing being drawn
void hw_idle();  // sleeps up to 1 ms, less if the GPU reports something
void gx_dump();
void hw_dump();
bool gx_init();

// audio.cpp / window
void audio_push(const s16* stereo_be, u32 frames, u32 rate);
struct Input { u32 buttons; float x, y, stick_x, stick_y; bool shake; };  // buttons use WPAD bits
Input input_state();
void hd_init(const std::string& dir);
extern std::string g_root;  // folder of the exe
extern float g_aim[4];  // pointer position the game was given last, -1..1 over the picture; then the player's own
void pointer_to_game(float& x, float& y);  // see gx.cpp
bool pointer_now(float& x, float& y);
extern float g_shape[2];  // how much wider and taller the picture is than the console's
bool window_init();
void window_pump();
