// Upscaling and frame generation with DirectX 12: AMD FSR, Intel XeSS and NVIDIA DLSS. Their libraries are not part of this project;
// they are loaded from the folder "upscalers" next to the game, if they are there.
#pragma once
#include "gfx.h"
#include <d3d11on12.h>
#include <dxgi1_5.h>

enum { UP_OFF, UP_FSR, UP_XESS, UP_DLSS, UP_FSR3 };  // UP_FSR: the newest that the card can do

// The DirectX 12 side of the drawing, see open_12() in render.cpp.
struct Twelve {
    ID3D12Device* dev;
    ID3D12CommandQueue* queue;
    ID3D12Fence* fence;
    UINT64 passed;
    ID3D11On12Device* on;
    IDXGISwapChain3* swap;
    ID3D11Resource* tex[3];
    ID3D11RenderTargetView* rtv[3];
    HANDLE idle, turn;  // the graphics card has finished; the window can take another picture
    UINT flags;         // the window's pictures were made with these
};
extern Twelve g_12;
void wait_12();  // until the graphics card has finished everything

// A picture that both sides can use. DirectX 11 draws into it between lend() and give_back().
struct Shared { ID3D12Resource* r; Target t; };
void make_shared(Shared& s, int w, int h, DXGI_FORMAT f, D3D12_RESOURCE_STATES rest);
void lend(Shared& s);
void give_back(Shared& s);

struct Lens {  // the camera of the scene
    float near_, far_, fov, aspect;
    float proj[16], back[16];  // view space -> picture and back, for row vectors
    float pose[3][4];          // view space -> world, for column vectors
};
struct UpWork {
    Shared color, depth, motion, out;  // the scene, how far away, where each point was in the picture before (0..1 of the picture), the result
    Shared bare;                       // what the window shows, without the interface; for frame generation
    float jitter[2];                   // in pixels of the scene
    float ms;                          // since the picture before
    bool reset, scene;                 // nothing to go on from; there is a 3D scene
    Lens lens, before;
};
extern UpWork g_up;
ID3D12CommandQueue* up_queue(const D3D12_COMMAND_QUEUE_DESC& q);  // the queue for all drawing
bool up_open();                                   // after open_12(): loads what the player has chosen
bool up_on();                                     // an upscaler is at work
void up_jitter(int from_w, int to_w, float* xy);  // the next small shift of the camera
bool up_run();                                    // color, depth, motion -> out

// Generated pictures: the window (swap chain) comes from the library, which shows pictures of its own between ours.
bool fg_open(const DXGI_SWAP_CHAIN_DESC& sd, IDXGIFactory* fa, IDXGISwapChain** swap);
bool fg_on();
void fg_begin();                                                                     // before a picture is drawn
void fg_present(IDXGISwapChain* swap, UINT vsync, const float* rect, DXGI_FORMAT f);  // rect: the part of the window with the game's picture
void fg_resize();                                                                    // before the window changes its size
