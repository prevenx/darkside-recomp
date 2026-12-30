// Lighting the console could not do: ambient occlusion, ray traced shadows and reflections, light shafts, all from the recorded scene.
#include "gfx.h"
#include "fx_shaders.h"
#include <d3dcompiler.h>

static ID3D11VertexShader* vs;
static ID3D11PixelShader *ps_light, *ps_reflect, *ps_blur, *ps_compose;
static ID3D11Buffer *cb, *cb_light;
static ID3D11SamplerState *smp, *smp_near;
static ID3D11RasterizerState *rs_plain, *rs_light;
static ID3D11DepthStencilState* ds_light;
static ID3D11Texture2D* light_tex;
static ID3D11DepthStencilView* light_dsv;
static ID3D11ShaderResourceView* light_srv;
static Target part[4], whole;      // occlusion and shafts, reflections, and each blurred; a copy of the picture
int fx_layer;  // for tests: shows one ingredient instead of the picture
static const float PERSON = 17;    // height of a person in the game's units
enum { LIGHT_MAP = 1536 };

struct FxConst {
    float un[4], zz[4], back[3][4], sun[4], up[4], amount[4], lm[3][4];
    u32 tree[4];
    float px[4], more[4], fogc[4];
};

bool fx_wanted() { return g_set.ao || g_set.rt_shadows || g_set.rt_reflect || g_set.shafts; }

static void init() {
    std::string src = HLSL_FX;
    ID3DBlob* b = compile(src, "vs", "vs_5_0");
    HR(dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), 0, &vs));
    b->Release();
    ps_light = make_ps(src, "ps_light");
    ps_reflect = make_ps(src, "ps_reflect");
    ps_blur = make_ps(src, "ps_blur");
    ps_compose = make_ps(src, "ps_compose");
    D3D11_BUFFER_DESC bd = {sizeof(FxConst), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
    HR(dev->CreateBuffer(&bd, 0, &cb));
    bd.ByteWidth = sizeof(View);
    HR(dev->CreateBuffer(&bd, 0, &cb_light));
    D3D11_SAMPLER_DESC s = {D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP};
    HR(dev->CreateSamplerState(&s, &smp));
    s.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    HR(dev->CreateSamplerState(&s, &smp_near));
    D3D11_RASTERIZER_DESC r = {D3D11_FILL_SOLID, D3D11_CULL_NONE};
    r.DepthClipEnable = TRUE;  // or the sky above would be pressed onto the light
    HR(dev->CreateRasterizerState(&r, &rs_plain));
    r.DepthBias = 200;
    r.SlopeScaledDepthBias = 2;
    HR(dev->CreateRasterizerState(&r, &rs_light));
    D3D11_DEPTH_STENCIL_DESC d = {TRUE, D3D11_DEPTH_WRITE_MASK_ALL, D3D11_COMPARISON_LESS};
    HR(dev->CreateDepthStencilState(&d, &ds_light));
    D3D11_TEXTURE2D_DESC td = {LIGHT_MAP, LIGHT_MAP, 1, 1, DXGI_FORMAT_R32_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE};
    HR(dev->CreateTexture2D(&td, 0, &light_tex));
    D3D11_DEPTH_STENCIL_VIEW_DESC dv = {DXGI_FORMAT_D32_FLOAT, D3D11_DSV_DIMENSION_TEXTURE2D};
    HR(dev->CreateDepthStencilView(light_tex, &dv, &light_dsv));
    D3D11_SHADER_RESOURCE_VIEW_DESC sv = {DXGI_FORMAT_R32_FLOAT, D3D11_SRV_DIMENSION_TEXTURE2D};
    sv.Texture2D.MipLevels = 1;
    HR(dev->CreateShaderResourceView(light_tex, &sv, &light_srv));
}

static bool lit(const Frame& f) { return f.sun[0] || f.sun[1] || f.sun[2]; }

// View space -> light map: a square of 50 people's heights around a point ahead of the camera.
static void light_matrix(const Frame& f, float m[3][4]) {
    const float *l = f.sun, wide = PERSON * 50, deep = PERSON * 140;
    float a[3] = {0.37f, 0.81f, 0.45f}, s[3], t[3];
    auto cross = [](const float* x, const float* y, float* o) { o[0] = x[1] * y[2] - x[2] * y[1]; o[1] = x[2] * y[0] - x[0] * y[2]; o[2] = x[0] * y[1] - x[1] * y[0]; };
    cross(l, a, s);
    float n = sqrtf(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
    for (float& v : s) v /= n;
    cross(l, s, t);
    for (int k = 0; k < 3; k++) { m[0][k] = s[k] / wide; m[1][k] = t[k] / wide; m[2][k] = -l[k] / deep; }
    for (int r = 0; r < 3; r++) m[r][3] = 0.5f - m[r][2] * (-wide * 0.4f);
}

static void draw_light(Frame& f) {
    ID3D11ShaderResourceView* none[8] = {};
    ctx->PSSetShaderResources(0, 8, none);
    ctx->OMSetRenderTargets(0, 0, light_dsv);
    ctx->ClearDepthStencilView(light_dsv, D3D11_CLEAR_DEPTH, 1, 0);
    View v = {1};
    v.lit = 1;
    light_matrix(f, v.light);
    ctx->UpdateSubresource(cb_light, 0, 0, &v, 0, 0);
    D3D11_VIEWPORT vp = {0, 0, LIGHT_MAP, LIGHT_MAP, 0, 1};
    ctx->RSSetViewports(1, &vp);
    ctx->RSSetState(rs_light);
    ctx->OMSetDepthStencilState(ds_light, 0);
    ctx->OMSetBlendState(0, 0, 0xFFFFFFFF);
    UINT stride[2] = {sizeof(Vtx), sizeof(Prev)}, off[2] = {0, 0};
    ID3D11Buffer* vbs[2] = {f.vb, f.vb_old};
    ctx->IASetVertexBuffers(0, 2, vbs, stride, off);
    ctx->IASetIndexBuffer(f.ib, DXGI_FORMAT_R32_UINT, 0);
    ctx->IASetInputLayout(layout);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs_gx, 0, 0);
    ctx->VSSetConstantBuffers(1, 1, &cb_light);
    ctx->PSSetConstantBuffers(1, 1, &cb_light);
    for (const Draw& d : f.draws) {
        if (d.kind != K_WORLD || d.flat || d.blended || !d.zwrite || d.topo) continue;
        ctx->VSSetConstantBuffers(0, 1, &f.vcb[d.vblock]);
        ctx->PSSetShader(d.cutout ? d.shader : 0, 0, 0);
        if (d.cutout) {  // leaves and fences let light through
            ctx->PSSetConstantBuffers(0, 1, &f.pcb[d.pblock]);
            ctx->PSSetShaderResources(0, 8, d.srv);
            ctx->PSSetSamplers(0, 8, d.smp);
        }
        ctx->DrawIndexed(d.ni, d.i0, (s32)d.v0);
    }
}

// Once per frame: the triangles go to the graphics card and the light map is drawn.
void fx_prepare(Frame& f) {
    for (auto& s : f.ray) { rel(s); s = 0; }
    for (auto& b : f.ray_b) { rel(b); b = 0; }
    if (!vs) init();
    const std::vector<float>* data[3] = {&f.nodes, &f.tris, &f.prevs};
    for (int i = 0; i < 3; i++) {
        if (data[i]->empty()) continue;
        D3D11_BUFFER_DESC d = {(UINT)data[i]->size() * 4, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE};
        D3D11_SUBRESOURCE_DATA s = {data[i]->data()};
        HR(dev->CreateBuffer(&d, &s, &f.ray_b[i]));
        D3D11_SHADER_RESOURCE_VIEW_DESC v = {DXGI_FORMAT_R32G32B32A32_FLOAT, D3D11_SRV_DIMENSION_BUFFER};
        v.Buffer.NumElements = (UINT)data[i]->size() / 4;
        HR(dev->CreateShaderResourceView(f.ray_b[i], &v, &f.ray[i]));
    }
    if (f.fx_at >= 0 && g_set.shafts && lit(f)) draw_light(f);
}

static void pass(Target& to, ID3D11PixelShader* ps) {
    D3D11_VIEWPORT vp = {0, 0, (float)to.w, (float)to.h, 0, 1};
    ctx->OMSetRenderTargets(1, &to.rtv, 0);
    ctx->RSSetViewports(1, &vp);
    ctx->PSSetShader(ps, 0, 0);
    ctx->Draw(3, 0);
    ctx->OMSetRenderTargets(0, 0, 0);  // the next pass reads it
}

void fx_run(Frame& f, const View& v, Target& efb, ID3D11ShaderResourceView* depth, Target& normals, int divide) {
    int w = efb.w / divide, h = efb.h / divide;
    if (part[0].w != w || part[0].h != h || whole.w != efb.w || whole.h != efb.h) {
        for (Target& t : part) { rel(t.tex); rel(t.rtv); rel(t.srv); t = make_target(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT); }
        rel(whole.tex); rel(whole.rtv); rel(whole.srv);
        whole = make_target(efb.w, efb.h, DXGI_FORMAT_R8G8B8A8_UNORM);
    }
    const VsConst& c = f.vs[f.lens];
    float P[6];
    memcpy(P, c.reg[8], 16);
    memcpy(P + 4, c.reg[9], 8);
    FxConst k = {};
    k.un[0] = 1 / (v.scale[0] * c.vp[0] * P[0]);
    k.un[1] = 1 / (v.scale[1] * c.vp[1] * P[2]);
    k.un[2] = ((-v.offset[0] / v.scale[0] - c.vp[2]) / c.vp[0] + P[1]) / P[0];
    k.un[3] = ((-v.offset[1] / v.scale[1] - c.vp[3]) / c.vp[1] + P[3]) / P[2];
    k.zz[0] = P[5] * c.depth[0];
    k.zz[1] = c.depth[1] - P[4] * c.depth[0];
    k.zz[2] = PERSON * 45;
    k.zz[3] = PERSON;
    // The picture is drawn with matrices between the previous frame's and this one's; undo that mixture.
    float m[3][4], inv[3][4];
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) m[i][j] = f.cam[j][i] * (1 - v.alpha) + (i == j) * v.alpha;
        m[i][3] = -(f.cam[0][i] * f.cam[0][3] + f.cam[1][i] * f.cam[1][3] + f.cam[2][i] * f.cam[2][3]) * (1 - v.alpha);
    }
    if (!invert(m, inv)) return;
    memcpy(k.back, inv, sizeof inv);
    if (lit(f)) { memcpy(k.sun, f.sun, 12); k.sun[3] = 1; light_matrix(f, k.lm); }
    for (int i = 0; i < 3; i++) k.up[i] = f.world ? f.view[i][1] : i == 1;
    k.amount[0] = g_set.ao / 100.0f;
    k.amount[1] = f.ray[0] ? g_set.rt_shadows / 100.0f : 0;
    k.amount[2] = f.ray[0] ? g_set.rt_reflect / 100.0f : 0;
    k.amount[3] = g_set.shafts / 100.0f * 0.8f;
    k.tree[0] = f.leaves[0]; k.tree[1] = f.leaves[1]; k.tree[2] = f.node1; k.tree[3] = f.tri1;
    k.px[0] = 1.0f / w; k.px[1] = 1.0f / h; k.px[2] = 1.0f / efb.w; k.px[3] = 1.0f / efb.h;
    k.more[0] = v.alpha;
    k.more[1] = (float)fx_layer;
    for (int i = 0; i < 3; i++) k.fogc[i] = f.ps[f.draws.empty() ? 0 : f.lens_ps].fogc[i] / 255.0f;
    ctx->UpdateSubresource(cb, 0, 0, &k, 0, 0);

    ID3D11ShaderResourceView* none[9] = {};
    ctx->PSSetShaderResources(0, 9, none);
    ctx->OMSetRenderTargets(0, 0, 0);
    ctx->CopyResource(whole.tex, efb.tex);
    ctx->OMSetBlendState(0, 0, 0xFFFFFFFF);
    ctx->OMSetDepthStencilState(0, 0);
    ctx->RSSetState(rs_plain);
    ctx->IASetInputLayout(0);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs, 0, 0);
    ctx->PSSetConstantBuffers(0, 1, &cb);
    ID3D11SamplerState* ss[2] = {smp, smp_near};
    ctx->PSSetSamplers(0, 2, ss);
    ID3D11ShaderResourceView* in[9] = {depth, normals.srv, whole.srv, 0, 0, light_srv, f.ray[0], f.ray[1], f.ray[2]};
    ctx->PSSetShaderResources(0, 9, in);
    bool mirror = k.amount[2] > 0;
    pass(part[0], ps_light);
    if (mirror) pass(part[1], ps_reflect);
    ctx->PSSetShaderResources(3, 1, &part[0].srv);
    pass(part[2], ps_blur);
    if (mirror) {
        ctx->PSSetShaderResources(3, 1, &part[1].srv);
        pass(part[3], ps_blur);
    }
    ID3D11ShaderResourceView* two[2] = {part[2].srv, part[3].srv};
    ctx->PSSetShaderResources(3, 2, two);
    pass(efb, ps_compose);
    ctx->PSSetShaderResources(0, 9, none);
}
