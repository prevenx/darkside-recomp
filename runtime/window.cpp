// Host window and audio output.
#include "runtime.h"
#include <windows.h>
#include <mmsystem.h>
#include <math.h>

HWND g_window;

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    static WINDOWPLACEMENT saved = {sizeof saved};
    switch (m) {
    case WM_DESTROY: PostQuitMessage(0); return 0;
    case WM_SETCURSOR:  // the game draws its own crosshair
        if (LOWORD(b) != HTCLIENT) break;
        SetCursor(0);
        return TRUE;
    case WM_SYSKEYDOWN:
    case WM_KEYDOWN:
        if (a == VK_F11 || (a == VK_RETURN && m == WM_SYSKEYDOWN)) {  // borderless fullscreen
            DWORD st = GetWindowLongA(w, GWL_STYLE);
            if (st & WS_OVERLAPPEDWINDOW) {
                MONITORINFO mi = {sizeof mi};
                GetMonitorInfoA(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi);
                GetWindowPlacement(w, &saved);
                SetWindowLongA(w, GWL_STYLE, st & ~WS_OVERLAPPEDWINDOW);
                SetWindowPos(w, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                             mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED);
            } else {
                SetWindowLongA(w, GWL_STYLE, st | WS_OVERLAPPEDWINDOW);
                SetWindowPlacement(w, &saved);
                SetWindowPos(w, 0, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
            }
            return 0;
        }
    }
    return DefWindowProcA(w, m, a, b);
}

bool window_init() {
    SetProcessDPIAware();
    WNDCLASSA c = {0, proc, 0, 0, GetModuleHandleA(0), LoadIconA(0, IDI_APPLICATION), LoadCursorA(0, IDC_CROSS), 0, 0, "DarksideNative"};
    RegisterClassA(&c);
    RECT r = {0, 0, g_set.width, g_set.height};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    g_window = CreateWindowA("DarksideNative", "Resident Evil: The Darkside Chronicles", WS_OVERLAPPEDWINDOW | (getenv("DC_SMOKE") ? 0 : WS_VISIBLE),
                             CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, 0, 0, c.hInstance, 0);
    if (g_window && g_set.fullscreen && !getenv("DC_SMOKE")) SendMessageA(g_window, WM_KEYDOWN, VK_F11, 0);
    return g_window != 0;
}

void window_pump() {
    MSG m;
    while (GetMessageA(&m, 0, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
    TerminateProcess(GetCurrentProcess(), 0);  // the guest CPU thread never returns
}

// ---------------------------------------------------------------- audio
static const u32 BUFS = 32, FRAMES = 2048;
static HWAVEOUT g_out;
static WAVEHDR g_hdr[BUFS];
static s16 g_pcm[BUFS][FRAMES * 2];

void audio_push(const s16* be, u32 frames, u32 rate) {
    static u32 cur_rate, next;
    static WAVEHDR quiet;
    static s16 silence[2400 * 2];
    static FILE* dump = getenv("DC_PCM") ? fopen(getenv("DC_PCM"), "wb") : 0;  // tests: raw big-endian right/left samples instead of sound
    if (dump) { fwrite(be, 4, frames, dump); return; }
    if (rate != cur_rate) {
        if (g_out) { waveOutReset(g_out); waveOutClose(g_out); g_out = 0; memset(g_hdr, 0, sizeof g_hdr); quiet = {}; }
        WAVEFORMATEX f = {WAVE_FORMAT_PCM, 2, rate, rate * 4, 4, 16};
        cur_rate = rate;
        if (waveOutOpen(&g_out, WAVE_MAPPER, &f, 0, 0, 0) != MMSYSERR_NOERROR) { g_out = 0; logf("audio: no output device\n"); }
    }
    bool idle = g_out && !(quiet.dwFlags & WHDR_INQUEUE);
    for (auto& h : g_hdr) idle &= !(h.dwFlags & WHDR_INQUEUE);
    if (idle) {  // ran dry: lead with 50 ms of silence so that small delays do not crackle
        if (quiet.dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(g_out, &quiet, sizeof quiet);
        quiet = {(LPSTR)silence, rate / 20 * 4};
        waveOutPrepareHeader(g_out, &quiet, sizeof quiet);
        waveOutWrite(g_out, &quiet, sizeof quiet);
    }
    while (g_out && frames) {
        WAVEHDR& h = g_hdr[next];
        if (h.dwFlags & WHDR_INQUEUE) return;  // output is behind: drop rather than drift
        if (h.dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(g_out, &h, sizeof h);
        u32 n = frames < FRAMES ? frames : FRAMES;
        for (u32 i = 0; i < n; i++) {  // the DAC takes right, left
            g_pcm[next][i * 2] = (s16)((s16)_byteswap_ushort((u16)be[i * 2 + 1]) * g_set.volume / 100);
            g_pcm[next][i * 2 + 1] = (s16)((s16)_byteswap_ushort((u16)be[i * 2]) * g_set.volume / 100);
        }
        h = {(LPSTR)g_pcm[next], n * 4};
        waveOutPrepareHeader(g_out, &h, sizeof h);
        waveOutWrite(g_out, &h, sizeof h);
        next = (next + 1) % BUFS;
        be += n * 2;
        frames -= n;
    }
}

// ---------------------------------------------------------------- mouse and keyboard as Wii Remote + Nunchuk
// Where the mouse points: -1..1 over the console's picture, further out on the parts that a wider or taller screen adds.
bool pointer_now(float& x, float& y) {
    POINT p;
    RECT r;
    if (!GetCursorPos(&p) || !ScreenToClient(g_window, &p) || !GetClientRect(g_window, &r) || r.right <= 0 || r.bottom <= 0) return false;
    float px, py, w, h, ex, ey;
    picture_rect((float)r.right, (float)r.bottom, px, py, w, h, ex, ey);
    x = ((p.x - px) / w * 2 - 1) * ex;
    y = ((p.y - py) / h * 2 - 1) * ey;
    return true;
}
Input input_state() {
    static Input s;
    s.buttons = 0;
    s.stick_x = s.stick_y = 0;
    s.shake = false;
    // DC_AUTO="button:start:period[:x:y[:end]],..." plays by itself in unattended tests: "800:5:3" = A every 3 s from 5 s on; x and y (-1..1) aim for 2 s each period; 10000 = shake, 20000 = sweep the aim
    static const char* script = getenv("DC_AUTO");
    if (script) {
        s.x = s.y = 0;
        double t = now_seconds();
        for (const char* p = script; p && *p; p = strchr(p, ',') ? strchr(p, ',') + 1 : 0) {
            u32 bit;
            double from, period, x, y, end = 1e9;
            int n = sscanf(p, "%x:%lf:%lf:%lf:%lf:%lf", &bit, &from, &period, &x, &y, &end);
            int mark = (int)from / 1000, mark2 = (int)end / 1000;  // 2005 = 5 s after the second file of DC_MARK was opened
            if (n >= 3 && mark) from = g_mark[mark & 7] ? g_mark[mark & 7] + fmod(from, 1000) : 1e9;
            if (n >= 6 && mark2) end = g_mark[mark2 & 7] ? g_mark[mark2 & 7] + fmod(end, 1000) : 1e9;
            if (n < 3 || t < from || t > end) continue;
            if (bit == 0x20000) { s.x = 0.6f * (float)sin(t * 1.7); s.y = 0.45f * (float)sin(t * 1.1); continue; }  // sweep the aim
            if (fmod(t - from, period) < (bit == 0x10000 ? 0.4 : 0.12)) { if (bit == 0x10000) s.shake = true; else s.buttons |= bit; }
            if (n >= 5 && fmod(t - from, period) < 2) { s.x = (float)x; s.y = (float)y; }
        }
        return s;
    }
    if (GetForegroundWindow() != g_window) return s;
    auto down = [](int k) { return (GetAsyncKeyState(k) & 0x8001) != 0; };  // bit 0: pressed since the last call, keeps very short clicks
    u32 held = 0;
    for (auto& k : g_keys) if (k.key && down(k.key)) held |= k.bit;
    s.buttons = held & 0xFFFF;
    s.shake = held >> 16 & 1;
    s.stick_x = (float)(held >> 18 & 1) - (float)(held >> 17 & 1);
    s.stick_y = (float)(held >> 19 & 1) - (float)(held >> 20 & 1);
    pointer_now(s.x, s.y);
    return s;
}
