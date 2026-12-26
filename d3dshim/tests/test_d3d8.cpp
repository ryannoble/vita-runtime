// Tests for the Direct3D 8 shim, rendered by the host reference rasterizer.
// The real target is 64x48 and the application's back buffer is 32x24, so
// every test also checks the 2x coordinate scaling.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <d3d8.h>

extern "C" {
#include "vr/vr_gfx.h"
}

static int g_failures;

#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++;                                                           \
        }                                                                           \
    } while (0)

static const int RW = 64, RH = 48; // real
static uint8_t g_px[RW * RH * 4];

static void read_all()
{
    CHECK(vr_gfx_read_pixels(0, 0, RW, RH, g_px) == VR_OK);
}

// Real-pixel colour check with +-2 tolerance.
static bool px_is(int x, int y, int r, int g, int b)
{
    const uint8_t *p = g_px + ((size_t)y * RW + (size_t)x) * 4;
    return abs(p[0] - r) <= 2 && abs(p[1] - g) <= 2 && abs(p[2] - b) <= 2;
}

struct TLVertex {
    float x, y, z, rhw;
    D3DCOLOR color;
    float u, v;
};
static const DWORD kTLFVF = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;

struct LVertex {
    float x, y, z;
    float nx, ny, nz;
};
static const DWORD kLFVF = D3DFVF_XYZ | D3DFVF_NORMAL;

struct CVertex {
    float x, y, z;
    D3DCOLOR color;
};
static const DWORD kCFVF = D3DFVF_XYZ | D3DFVF_DIFFUSE;

struct UVVertex {
    float x, y, z;
    D3DCOLOR color;
    float u, v;
};
static const DWORD kUVFVF = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1;

static void set_identity(D3DMATRIX *m)
{
    memset(m, 0, sizeof(*m));
    m->_11 = m->_22 = m->_33 = m->_44 = 1.0f;
}

// Quad in D3D pixel convention: (-0.5, -0.5)..(x1 - 0.5, y1 - 0.5) covers
// pixels [x0, x1) x [y0, y1) exactly, with texels centred on pixels.
static void tl_quad(TLVertex v[4], float x0, float y0, float x1, float y1, D3DCOLOR c)
{
    const float o = -0.5f;
    TLVertex q[4] = { { x0 + o, y0 + o, 0.5f, 1, c, 0, 0 }, { x1 + o, y0 + o, 0.5f, 1, c, 1, 0 },
                      { x0 + o, y1 + o, 0.5f, 1, c, 0, 1 }, { x1 + o, y1 + o, 0.5f, 1, c, 1, 1 } };
    memcpy(v, q, sizeof(q));
}

// 2x2 texture with a distinct color in each quadrant: red (top-left), green
// (top-right), blue (bottom-left), white (bottom-right).
static IDirect3DTexture8 *create_quadrant_texture(IDirect3DDevice8 *dev)
{
    IDirect3DTexture8 *tex = NULL;
    D3DLOCKED_RECT lr;

    if (dev->CreateTexture(2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex) != D3D_OK || !tex)
        return NULL;
    if (tex->LockRect(0, &lr, NULL, 0) != D3D_OK) {
        tex->Release();
        return NULL;
    }
    uint32_t *row0 = (uint32_t *)lr.pBits, *row1 = (uint32_t *)((uint8_t *)lr.pBits + lr.Pitch);
    row0[0] = 0xFFFF0000u; // red
    row0[1] = 0xFF00FF00u; // green
    row1[0] = 0xFF0000FFu; // blue
    row1[1] = 0xFFFFFFFFu; // white
    tex->UnlockRect(0);
    return tex;
}

static void test_clear_and_pretransformed(IDirect3DDevice8 *dev)
{
    TLVertex v[4];

    CHECK(dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_XRGB(0, 0, 255), 1.0f, 0) == D3D_OK);
    dev->SetVertexShader(kTLFVF);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    tl_quad(v, 2, 2, 6, 4, D3DCOLOR_XRGB(255, 0, 0));
    CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(TLVertex)) == D3D_OK);
    read_all();
    // Virtual pixels 2..5 x 2..3 = real 4..11 x 4..7.
    CHECK(px_is(4, 4, 255, 0, 0));
    CHECK(px_is(11, 7, 255, 0, 0));
    CHECK(px_is(3, 4, 0, 0, 255));
    CHECK(px_is(12, 4, 0, 0, 255));
    CHECK(px_is(4, 8, 0, 0, 255));
    CHECK(px_is(4, 3, 0, 0, 255));

    // Clear with a rectangle (virtual 0..2 x 0..1 -> real 0..4 x 0..2).
    D3DRECT r = { 0, 0, 2, 1 };
    dev->Clear(1, &r, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 255, 0), 1.0f, 0);
    read_all();
    CHECK(px_is(3, 1, 0, 255, 0));
    CHECK(px_is(4, 1, 0, 0, 255));
    CHECK(px_is(0, 2, 0, 0, 255));
}

static void test_texture(IDirect3DDevice8 *dev)
{
    IDirect3DTexture8 *tex = NULL;
    D3DLOCKED_RECT lr;
    D3DSURFACE_DESC desc;
    TLVertex v[4];

    CHECK(dev->CreateTexture(2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex) == D3D_OK);
    if (!tex)
        return;
    CHECK(tex->GetLevelCount() == 1);
    CHECK(tex->GetLevelDesc(0, &desc) == D3D_OK && desc.Width == 2 && desc.Size == 16);
    CHECK(tex->LockRect(0, &lr, NULL, 0) == D3D_OK && lr.Pitch == 8);
    uint32_t *row0 = (uint32_t *)lr.pBits, *row1 = (uint32_t *)((uint8_t *)lr.pBits + lr.Pitch);
    row0[0] = 0xFFFF0000u; // ARGB red
    row0[1] = 0xFF00FF00u; // green
    row1[0] = 0xFF0000FFu; // blue
    row1[1] = 0xFFFFFFFFu; // white
    CHECK(tex->UnlockRect(0) == D3D_OK);

    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0, 1.0f, 0);
    dev->SetTexture(0, tex);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    dev->SetVertexShader(kTLFVF);
    tl_quad(v, 0, 0, 2, 2, D3DCOLOR_XRGB(255, 255, 255));
    CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(TLVertex)) == D3D_OK);
    read_all();
    // Each texel covers one virtual pixel = 2x2 real pixels.
    CHECK(px_is(0, 0, 255, 0, 0));
    CHECK(px_is(1, 1, 255, 0, 0));
    CHECK(px_is(2, 0, 0, 255, 0));
    CHECK(px_is(0, 2, 0, 0, 255));
    CHECK(px_is(3, 3, 255, 255, 255));
    dev->SetTexture(0, NULL);
    CHECK(tex->Release() == 0);
    dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_CURRENT);
}

static void test_indexed_buffers(IDirect3DDevice8 *dev)
{
    IDirect3DVertexBuffer8 *vb = NULL;
    IDirect3DIndexBuffer8 *ib = NULL;
    BYTE *p;
    // Two dummy vertices, then a full-screen quad in clip space.
    const CVertex verts[6] = { { 9, 9, 9, 0 }, { 9, 9, 9, 0 },
                               { -1, 1, 0.5f, D3DCOLOR_XRGB(255, 255, 0) }, { 1, 1, 0.5f, D3DCOLOR_XRGB(255, 255, 0) },
                               { -1, -1, 0.5f, D3DCOLOR_XRGB(255, 255, 0) }, { 1, -1, 0.5f, D3DCOLOR_XRGB(255, 255, 0) } };
    const uint16_t idx[6] = { 0, 1, 2, 1, 3, 2 };

    CHECK(dev->CreateVertexBuffer(sizeof(verts), D3DUSAGE_WRITEONLY, kCFVF, D3DPOOL_MANAGED, &vb) == D3D_OK);
    CHECK(dev->CreateIndexBuffer(sizeof(idx), D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib) == D3D_OK);
    CHECK(vb->Lock(0, 0, &p, 0) == D3D_OK);
    memcpy(p, verts, sizeof(verts));
    vb->Unlock();
    CHECK(ib->Lock(0, sizeof(idx), &p, 0) == D3D_OK);
    memcpy(p, idx, sizeof(idx));
    ib->Unlock();

    dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    dev->SetVertexShader(kCFVF);
    dev->SetStreamSource(0, vb, sizeof(CVertex));
    dev->SetIndices(ib, 2); // base vertex skips the dummies
    CHECK(dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 4, 0, 2) == D3D_OK);
    read_all();
    CHECK(px_is(0, 0, 255, 255, 0));
    CHECK(px_is(63, 47, 255, 255, 0));
    CHECK(px_is(32, 24, 255, 255, 0));

    // Out-of-range index data is rejected.
    CHECK(dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 4, 3, 2) == D3DERR_INVALIDCALL);

    dev->SetStreamSource(0, NULL, 0);
    dev->SetIndices(NULL, 0);
    CHECK(vb->Release() == 0);
    CHECK(ib->Release() == 0);
}

static void test_lighting(IDirect3DDevice8 *dev)
{
    D3DLIGHT8 light;
    D3DMATERIAL8 mat;
    // Full-screen quad facing -z (towards a light shining along +z).
    const LVertex quad[4] = { { -1, 1, 0.5f, 0, 0, -1 }, { 1, 1, 0.5f, 0, 0, -1 },
                              { -1, -1, 0.5f, 0, 0, -1 }, { 1, -1, 0.5f, 0, 0, -1 } };
    const uint16_t idx[6] = { 0, 1, 2, 1, 3, 2 };

    memset(&light, 0, sizeof(light));
    light.Type = D3DLIGHT_DIRECTIONAL;
    light.Diffuse.r = 1.0f;
    light.Diffuse.g = 0.5f;
    light.Direction.z = 1.0f;
    memset(&mat, 0, sizeof(mat));
    mat.Diffuse.r = mat.Diffuse.g = mat.Diffuse.b = mat.Diffuse.a = 1.0f;
    mat.Ambient.b = 1.0f;

    dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
    dev->SetRenderState(D3DRS_LIGHTING, TRUE);
    dev->SetRenderState(D3DRS_AMBIENT, D3DCOLOR_XRGB(0, 0, 128));
    CHECK(dev->SetLight(0, &light) == D3D_OK);
    CHECK(dev->LightEnable(0, TRUE) == D3D_OK);
    CHECK(dev->SetMaterial(&mat) == D3D_OK);
    dev->SetVertexShader(kLFVF);
    CHECK(dev->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, 4, 2, idx, D3DFMT_INDEX16, quad,
                                      sizeof(LVertex)) == D3D_OK);
    read_all();
    // diffuse (1, 0.5, 0) from the light + ambient 0.5 blue * material ambient
    CHECK(px_is(10, 10, 255, 128, 128));

    // A light from behind contributes nothing; only ambient remains.
    light.Direction.z = -1.0f;
    dev->SetLight(0, &light);
    dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(LVertex));
    read_all();
    CHECK(px_is(10, 10, 0, 0, 128));

    // Lit indexed draw that starts at a non-zero min index.
    const uint16_t idx2[6] = { 1, 2, 3, 1, 3, 2 };
    light.Direction.z = 1.0f;
    dev->SetLight(0, &light);
    dev->SetRenderState(D3DRS_AMBIENT, 0);
    dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
    CHECK(dev->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 1, 3, 1, idx2, D3DFMT_INDEX16, quad,
                                      sizeof(LVertex)) == D3D_OK);
    read_all();
    CHECK(px_is(60, 44, 255, 128, 0)); // bottom-right triangle (1, 2, 3) drawn
    CHECK(px_is(2, 2, 0, 0, 0));       // top-left corner (vertex 0) not drawn
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
}

// XYZB1: one blend weight between position and normal (skipped by the shim).
static void test_blend_weight_fvf(IDirect3DDevice8 *dev)
{
    struct BVertex {
        float x, y, z, w0;
        D3DCOLOR color;
    };
    const DWORD fvf = D3DFVF_XYZB1 | D3DFVF_DIFFUSE;
    const D3DCOLOR c = D3DCOLOR_XRGB(0, 255, 255);
    const BVertex quad[4] = { { -1, 1, 0.5f, 0, c }, { 1, 1, 0.5f, 0, c },
                              { -1, -1, 0.5f, 0, c }, { 1, -1, 0.5f, 0, c } };

    dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    CHECK(dev->SetVertexShader(fvf) == D3D_OK);
    CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(BVertex)) == D3D_OK);
    read_all();
    CHECK(px_is(20, 20, 0, 255, 255));
}

// Normals follow the inverse transpose of the world matrix: under a uniform
// world scale of 2 an unnormalized normal halves in length, as in D3D.
static void test_scaled_world_lighting(IDirect3DDevice8 *dev)
{
    D3DLIGHT8 light;
    D3DMATERIAL8 mat;
    D3DMATRIX world, id;
    const LVertex quad[4] = { { -0.5f, 0.5f, 0.5f, 0, 0, -1 }, { 0.5f, 0.5f, 0.5f, 0, 0, -1 },
                              { -0.5f, -0.5f, 0.5f, 0, 0, -1 }, { 0.5f, -0.5f, 0.5f, 0, 0, -1 } };

    memset(&light, 0, sizeof(light));
    light.Type = D3DLIGHT_DIRECTIONAL;
    light.Diffuse.r = light.Diffuse.g = light.Diffuse.b = 1.0f;
    light.Direction.z = 1.0f;
    memset(&mat, 0, sizeof(mat));
    mat.Diffuse.r = mat.Diffuse.g = mat.Diffuse.b = mat.Diffuse.a = 1.0f;
    memset(&world, 0, sizeof(world));
    world._11 = world._22 = 2.0f;
    world._33 = 2.0f;
    world._44 = 1.0f;
    world._43 = -0.5f; /* keep z = 0.5 after scaling */
    dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
    dev->SetRenderState(D3DRS_LIGHTING, TRUE);
    dev->SetRenderState(D3DRS_AMBIENT, 0);
    dev->SetLight(0, &light);
    dev->LightEnable(0, TRUE);
    dev->SetMaterial(&mat);
    dev->SetTransform(D3DTS_WORLD, &world);
    dev->SetVertexShader(kLFVF);
    CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(LVertex)) == D3D_OK);
    read_all();
    CHECK(px_is(32, 24, 128, 128, 128));
    memset(&id, 0, sizeof(id));
    id._11 = id._22 = id._33 = id._44 = 1.0f;
    dev->SetTransform(D3DTS_WORLD, &id);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);

    // Huge light indices are rejected rather than overflowing.
    CHECK(dev->SetLight(0xFFFFFFFFu, &light) == D3DERR_INVALIDCALL);
    CHECK(dev->LightEnable(0xFFFFFFFFu, TRUE) == D3DERR_INVALIDCALL);
}

// D3DTS_TEXTURE0 translation and scale (D3DTTFF_COUNT2), on both a
// pretransformed (XYZRHW) quad and an unlit (XYZ) quad.
static void test_texture_transform_2d(IDirect3DDevice8 *dev)
{
    IDirect3DTexture8 *tex = create_quadrant_texture(dev);
    D3DMATRIX m;
    const float o = -0.5f;

    if (!tex) {
        CHECK(tex != NULL);
        return;
    }
    dev->SetTexture(0, tex);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);

    // Translation: raw UVs cover only the texture's red (top-left) texel;
    // the matrix shifts U by +0.5 into the green (top-right) texel.
    dev->SetVertexShader(kTLFVF);
    TLVertex tv[4] = { { 0 + o, 0 + o, 0.5f, 1, D3DCOLOR_XRGB(255, 255, 255), 0, 0 },
                       { 32 + o, 0 + o, 0.5f, 1, D3DCOLOR_XRGB(255, 255, 255), 0.5f, 0 },
                       { 0 + o, 24 + o, 0.5f, 1, D3DCOLOR_XRGB(255, 255, 255), 0, 0.5f },
                       { 32 + o, 24 + o, 0.5f, 1, D3DCOLOR_XRGB(255, 255, 255), 0.5f, 0.5f } };
    memset(&m, 0, sizeof(m));
    m._11 = m._22 = m._44 = 1.0f;
    m._31 = 0.5f;
    dev->SetTransform(D3DTS_TEXTURE0, &m);
    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0, 1.0f, 0);
    CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, tv, sizeof(TLVertex)) == D3D_OK);
    read_all();
    CHECK(px_is(32, 12, 0, 255, 0));

    // Scale: raw UVs cover the full 0..1 range; the matrix halves them so
    // the whole quad lands in the red (top-left) texel.
    TLVertex tv2[4] = { { 0 + o, 0 + o, 0.5f, 1, D3DCOLOR_XRGB(255, 255, 255), 0, 0 },
                        { 32 + o, 0 + o, 0.5f, 1, D3DCOLOR_XRGB(255, 255, 255), 1, 0 },
                        { 0 + o, 24 + o, 0.5f, 1, D3DCOLOR_XRGB(255, 255, 255), 0, 1 },
                        { 32 + o, 24 + o, 0.5f, 1, D3DCOLOR_XRGB(255, 255, 255), 1, 1 } };
    memset(&m, 0, sizeof(m));
    m._11 = m._22 = 0.5f;
    m._44 = 1.0f;
    dev->SetTransform(D3DTS_TEXTURE0, &m);
    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0, 1.0f, 0);
    CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, tv2, sizeof(TLVertex)) == D3D_OK);
    read_all();
    CHECK(px_is(32, 12, 255, 0, 0));

    // The same scale on an unlit (non-pretransformed) XYZ quad.
    UVVertex uv[4] = { { -1, 1, 0.5f, D3DCOLOR_XRGB(255, 255, 255), 0, 0 },
                       { 1, 1, 0.5f, D3DCOLOR_XRGB(255, 255, 255), 1, 0 },
                       { -1, -1, 0.5f, D3DCOLOR_XRGB(255, 255, 255), 0, 1 },
                       { 1, -1, 0.5f, D3DCOLOR_XRGB(255, 255, 255), 1, 1 } };
    dev->SetVertexShader(kUVFVF);
    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0, 1.0f, 0);
    CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, uv, sizeof(UVVertex)) == D3D_OK);
    read_all();
    CHECK(px_is(32, 24, 255, 0, 0));

    dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    set_identity(&m);
    dev->SetTransform(D3DTS_TEXTURE0, &m);
    dev->SetTexture(0, NULL);
    CHECK(tex->Release() == 0);
}

// D3DTTFF_COUNT3 | D3DTTFF_PROJECTED: the texture matrix produces a
// constant divisor; dividing (or not) by it selects a different texel, so
// checking the result also checks that the divide actually happened.
static void test_texture_transform_projected(IDirect3DDevice8 *dev)
{
    IDirect3DTexture8 *tex = create_quadrant_texture(dev);
    D3DMATRIX m;
    const float o = -0.5f;

    if (!tex) {
        CHECK(tex != NULL);
        return;
    }
    dev->SetTexture(0, tex);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT3 | D3DTTFF_PROJECTED);
    dev->SetVertexShader(kTLFVF);

    // Raw UV (0.3, 0.3) at every corner: without the transform this alone
    // selects the red texel. The matrix scales u/v by 2 (-> 0.6, 0.6) and
    // sets the divisor (the 3rd, padded component) to 4; dividing gives
    // (0.15, 0.15), back in the red texel. Skipping the divide would leave
    // (0.6, 0.6), in the white texel instead.
    TLVertex tv[4] = { { 0 + o, 0 + o, 0.5f, 1, D3DCOLOR_XRGB(255, 255, 255), 0.3f, 0.3f },
                       { 32 + o, 0 + o, 0.5f, 1, D3DCOLOR_XRGB(255, 255, 255), 0.3f, 0.3f },
                       { 0 + o, 24 + o, 0.5f, 1, D3DCOLOR_XRGB(255, 255, 255), 0.3f, 0.3f },
                       { 32 + o, 24 + o, 0.5f, 1, D3DCOLOR_XRGB(255, 255, 255), 0.3f, 0.3f } };
    memset(&m, 0, sizeof(m));
    m._11 = m._22 = 2.0f;
    m._33 = 4.0f;
    m._44 = 1.0f;
    dev->SetTransform(D3DTS_TEXTURE0, &m);
    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0, 1.0f, 0);
    CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, tv, sizeof(TLVertex)) == D3D_OK);
    read_all();
    CHECK(px_is(32, 12, 255, 0, 0));

    dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    set_identity(&m);
    dev->SetTransform(D3DTS_TEXTURE0, &m);
    dev->SetTexture(0, NULL);
    CHECK(tex->Release() == 0);
}

// D3DTSS_TCI_CAMERASPACENORMAL, D3DTSS_TCI_CAMERASPACEPOSITION and
// D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR, each combined with a bias/scale
// D3DTS_TEXTURE0 matrix. World/view are identity here, so camera space is
// object space. The reflection vector sub-test also runs lit (through
// light_vertices rather than the unlit CPU path) and is followed by a
// state block apply check.
static void test_texgen_camera_space(IDirect3DDevice8 *dev)
{
    IDirect3DTexture8 *tex = create_quadrant_texture(dev);
    D3DMATRIX m;

    if (!tex) {
        CHECK(tex != NULL);
        return;
    }
    dev->SetTexture(0, tex);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
    dev->SetVertexShader(kLFVF);

    // Bias/scale matrix mapping a [-1, 1] component into [0, 1]: u = x*0.5 + 0.5.
    memset(&m, 0, sizeof(m));
    m._11 = m._22 = 0.5f;
    m._41 = m._42 = 0.5f;
    m._44 = 1.0f;
    dev->SetTransform(D3DTS_TEXTURE0, &m);

    // TCI_CAMERASPACENORMAL, unlit: a flat quad with a single normal
    // pointing diagonally (+x, -y) maps to u > 0.5, v < 0.5 -> green.
    {
        const float k = 0.70710678f;
        const LVertex quad[4] = { { -1, 1, 0.5f, k, -k, 0 }, { 1, 1, 0.5f, k, -k, 0 },
                                  { -1, -1, 0.5f, k, -k, 0 }, { 1, -1, 0.5f, k, -k, 0 } };
        dev->SetRenderState(D3DRS_LIGHTING, FALSE);
        dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_CAMERASPACENORMAL);
        dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
        CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(LVertex)) == D3D_OK);
        read_all();
        CHECK(px_is(32, 24, 0, 255, 0));
    }

    // TCI_CAMERASPACEPOSITION, unlit: position varies per corner, so each
    // corner of the screen samples a different quadrant.
    {
        const LVertex quad[4] = { { -1, 1, 0.5f, 0, 0, 1 }, { 1, 1, 0.5f, 0, 0, 1 },
                                  { -1, -1, 0.5f, 0, 0, 1 }, { 1, -1, 0.5f, 0, 0, 1 } };
        memset(&m, 0, sizeof(m));
        m._11 = m._22 = 0.25f;
        m._41 = m._42 = 0.5f;
        m._44 = 1.0f;
        dev->SetTransform(D3DTS_TEXTURE0, &m);
        dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_CAMERASPACEPOSITION);
        dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
        CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(LVertex)) == D3D_OK);
        read_all();
        CHECK(px_is(2, 2, 0, 0, 255));     // top-left: blue
        CHECK(px_is(61, 2, 255, 255, 255)); // top-right: white
        CHECK(px_is(2, 45, 255, 0, 0));     // bottom-left: red
        CHECK(px_is(61, 45, 0, 255, 0));    // bottom-right: green
    }

    // TCI_CAMERASPACEREFLECTIONVECTOR, lit (goes through light_vertices):
    // normal (0, 0, 1) for every corner, position varying per corner. Only
    // the z component of v = normalize(position) is cancelled by the
    // reflection, so r.x/r.y keep position's sign -> the same per-corner
    // quadrant pattern as the position sub-test above.
    {
        const float bias_scale_11 = 0.5f;
        const LVertex quad[4] = { { -1, 1, 0.5f, 0, 0, 1 }, { 1, 1, 0.5f, 0, 0, 1 },
                                  { -1, -1, 0.5f, 0, 0, 1 }, { 1, -1, 0.5f, 0, 0, 1 } };
        memset(&m, 0, sizeof(m));
        m._11 = m._22 = bias_scale_11;
        m._41 = m._42 = 0.5f;
        m._44 = 1.0f;
        dev->SetTransform(D3DTS_TEXTURE0, &m);
        dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR);
        dev->SetRenderState(D3DRS_LIGHTING, TRUE);
        dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
        CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(LVertex)) == D3D_OK);
        read_all();
        CHECK(px_is(2, 2, 0, 0, 255));     // top-left: blue
        CHECK(px_is(61, 2, 255, 255, 255)); // top-right: white
        CHECK(px_is(2, 45, 255, 0, 0));     // bottom-left: red
        CHECK(px_is(61, 45, 0, 255, 0));    // bottom-right: green

        // State block apply check: capture this configuration, disturb it,
        // then restore it and confirm the same pattern reappears.
        DWORD token = 0;
        CHECK(dev->CreateStateBlock(D3DSBT_ALL, &token) == D3D_OK);

        dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_PASSTHRU);
        D3DMATRIX idm;
        set_identity(&idm);
        dev->SetTransform(D3DTS_TEXTURE0, &idm);
        dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);

        CHECK(dev->ApplyStateBlock(token) == D3D_OK);
        dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
        CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(LVertex)) == D3D_OK);
        read_all();
        CHECK(px_is(2, 2, 0, 0, 255));
        CHECK(px_is(61, 2, 255, 255, 255));
        CHECK(px_is(2, 45, 255, 0, 0));
        CHECK(px_is(61, 45, 0, 255, 0));

        CHECK(dev->DeleteStateBlock(token) == D3D_OK);
    }

    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    set_identity(&m);
    dev->SetTransform(D3DTS_TEXTURE0, &m);
    dev->SetTexture(0, NULL);
    CHECK(tex->Release() == 0);
}

static void test_adapter_info(IDirect3D8 *d3d)
{
    D3DADAPTER_IDENTIFIER8 id;
    D3DDISPLAYMODE mode;
    static const struct {
        UINT      width, height;
        D3DFORMAT format;
    } kExpected[8] = {
        { 960, 544, D3DFMT_X8R8G8B8 },   { 960, 544, D3DFMT_R5G6B5 },
        { 640, 480, D3DFMT_X8R8G8B8 },   { 640, 480, D3DFMT_R5G6B5 },
        { 800, 600, D3DFMT_X8R8G8B8 },   { 800, 600, D3DFMT_R5G6B5 },
        { 1024, 768, D3DFMT_X8R8G8B8 },  { 1024, 768, D3DFMT_R5G6B5 },
    };

    CHECK(d3d->GetAdapterIdentifier(D3DADAPTER_DEFAULT, 0, &id) == D3D_OK);
    CHECK(id.Driver[0] != '\0' && id.Description[0] != '\0');
    CHECK(d3d->GetAdapterIdentifier(1, 0, &id) == D3DERR_INVALIDCALL);
    CHECK(d3d->GetAdapterIdentifier(D3DADAPTER_DEFAULT, 0, NULL) == D3DERR_INVALIDCALL);

    CHECK(d3d->GetAdapterModeCount(D3DADAPTER_DEFAULT) == 8);
    CHECK(d3d->GetAdapterModeCount(1) == 0);

    for (UINT i = 0; i < 8; i++) {
        CHECK(d3d->EnumAdapterModes(D3DADAPTER_DEFAULT, i, &mode) == D3D_OK);
        CHECK(mode.Width == kExpected[i].width && mode.Height == kExpected[i].height &&
              mode.Format == kExpected[i].format && mode.RefreshRate == 60);
    }
    CHECK(d3d->EnumAdapterModes(1, 0, &mode) == D3DERR_INVALIDCALL);
    CHECK(d3d->EnumAdapterModes(D3DADAPTER_DEFAULT, 8, &mode) == D3DERR_INVALIDCALL);
    CHECK(d3d->EnumAdapterModes(D3DADAPTER_DEFAULT, 0, NULL) == D3DERR_INVALIDCALL);

    CHECK(d3d->GetAdapterMonitor(D3DADAPTER_DEFAULT) != NULL);
    CHECK(d3d->GetAdapterMonitor(1) == NULL);
}

static void test_device_type_checks(IDirect3D8 *d3d)
{
    CHECK(d3d->CheckDeviceType(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_X8R8G8B8,
                               TRUE) == D3D_OK);
    CHECK(d3d->CheckDeviceType(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, D3DFMT_R5G6B5, D3DFMT_R5G6B5,
                               FALSE) == D3D_OK);
    CHECK(d3d->CheckDeviceType(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_A8R8G8B8,
                               TRUE) == D3DERR_NOTAVAILABLE);
    CHECK(d3d->CheckDeviceType(D3DADAPTER_DEFAULT, D3DDEVTYPE_REF, D3DFMT_X8R8G8B8, D3DFMT_X8R8G8B8,
                               TRUE) == D3DERR_NOTAVAILABLE);
    CHECK(d3d->CheckDeviceType(1, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_X8R8G8B8, TRUE) ==
          D3DERR_INVALIDCALL);

    CHECK(d3d->CheckDepthStencilMatch(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8,
                                      D3DFMT_X8R8G8B8, D3DFMT_D16) == D3D_OK);
    CHECK(d3d->CheckDepthStencilMatch(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8,
                                      D3DFMT_X8R8G8B8, D3DFMT_D24S8) == D3D_OK);
    CHECK(d3d->CheckDepthStencilMatch(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8,
                                      D3DFMT_X8R8G8B8, D3DFMT_D24X8) == D3D_OK);
    CHECK(d3d->CheckDepthStencilMatch(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8,
                                      D3DFMT_X8R8G8B8, D3DFMT_D15S1) == D3DERR_NOTAVAILABLE);
    CHECK(d3d->CheckDepthStencilMatch(1, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_X8R8G8B8,
                                      D3DFMT_D16) == D3DERR_INVALIDCALL);

    CHECK(d3d->CheckDeviceMultiSampleType(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, FALSE,
                                          D3DMULTISAMPLE_NONE) == D3D_OK);
    CHECK(d3d->CheckDeviceMultiSampleType(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, FALSE,
                                          D3DMULTISAMPLE_4_SAMPLES) == D3DERR_NOTAVAILABLE);
    CHECK(d3d->CheckDeviceMultiSampleType(1, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, FALSE,
                                          D3DMULTISAMPLE_NONE) == D3DERR_INVALIDCALL);
}

static void test_device_caps(IDirect3D8 *d3d, IDirect3DDevice8 *dev)
{
    D3DCAPS8 caps_d3d, caps_dev;

    CHECK(d3d->GetDeviceCaps(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, &caps_d3d) == D3D_OK);
    CHECK(dev->GetDeviceCaps(&caps_dev) == D3D_OK);
    CHECK(memcmp(&caps_d3d, &caps_dev, sizeof(caps_d3d)) == 0);

    CHECK(caps_d3d.DeviceType == D3DDEVTYPE_HAL);
    CHECK(caps_d3d.VertexShaderVersion == 0);
    CHECK(caps_d3d.PixelShaderVersion == 0);
    CHECK(caps_d3d.MaxSimultaneousTextures == 2);
    CHECK(caps_d3d.MaxTextureBlendStages == 2);
    CHECK(caps_d3d.MaxStreams == 1);
    CHECK(caps_d3d.StencilCaps == 0);
    CHECK(caps_d3d.MaxVertexBlendMatrices == 0);
    CHECK(caps_d3d.MaxActiveLights == 8);
    CHECK(!(caps_d3d.DevCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT));

    CHECK(d3d->GetDeviceCaps(1, D3DDEVTYPE_HAL, &caps_d3d) == D3DERR_INVALIDCALL);
    CHECK(d3d->GetDeviceCaps(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, NULL) == D3DERR_INVALIDCALL);
    CHECK(d3d->GetDeviceCaps(D3DADAPTER_DEFAULT, D3DDEVTYPE_REF, &caps_d3d) == D3DERR_NOTAVAILABLE);
    CHECK(dev->GetDeviceCaps(NULL) == D3DERR_INVALIDCALL);
}

static void test_display_and_validate(IDirect3DDevice8 *dev)
{
    D3DDISPLAYMODE mode;
    DWORD          passes = 0;

    CHECK(dev->GetDisplayMode(&mode) == D3D_OK);
    CHECK(mode.Width == 960 && mode.Height == 544 && mode.RefreshRate == 60 &&
          mode.Format == D3DFMT_X8R8G8B8);
    CHECK(dev->GetDisplayMode(NULL) == D3DERR_INVALIDCALL);

    CHECK(dev->GetAvailableTextureMem() > 0);

    CHECK(dev->ValidateDevice(NULL) == D3DERR_INVALIDCALL);
    CHECK(dev->ValidateDevice(&passes) == D3D_OK && passes == 1);
}

static unsigned long refcount(IUnknown *o)
{
    o->AddRef();
    return o->Release();
}

// Reference counting as in Direct3D 8 (and Wine's conformance tests):
// resources hold a device reference, binding does not change public counts,
// and a resource released while bound stays usable until unbound.
static void test_refcounts(IDirect3DDevice8 *dev)
{
    IDirect3DVertexBuffer8 *vb = NULL;
    IDirect3DTexture8 *tex = NULL;
    IDirect3DDevice8 *got = NULL;
    IDirect3DBaseTexture8 *bound = NULL;
    D3DLOCKED_RECT lr;
    TLVertex v[4];
    unsigned long base = refcount(dev);

    CHECK(dev->CreateVertexBuffer(64, 0, kCFVF, D3DPOOL_MANAGED, &vb) == D3D_OK);
    CHECK(refcount(dev) == base + 1);
    CHECK(dev->CreateTexture(1, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex) == D3D_OK);
    CHECK(refcount(dev) == base + 2);
    CHECK(refcount(vb) == 1 && refcount(tex) == 1);

    CHECK(dev->SetStreamSource(0, vb, sizeof(CVertex)) == D3D_OK);
    CHECK(refcount(vb) == 1);
    CHECK(dev->SetTexture(0, tex) == D3D_OK);
    CHECK(refcount(tex) == 1);
    CHECK(dev->GetTexture(0, &bound) == D3D_OK && bound == tex && refcount(tex) == 2);
    bound->Release();
    CHECK(tex->GetDevice(&got) == D3D_OK && got == dev && refcount(dev) == base + 3);
    got->Release();

    // Release the bound texture: it must keep working until unbound.
    tex->LockRect(0, &lr, NULL, 0);
    *(uint32_t *)lr.pBits = 0xFF00FF00u;
    tex->UnlockRect(0);
    CHECK(tex->Release() == 0);
    CHECK(refcount(dev) == base + 1);
    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0, 1.0f, 0);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetVertexShader(kTLFVF);
    tl_quad(v, 0, 0, 4, 4, 0xFFFFFFFFu);
    CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(TLVertex)) == D3D_OK);
    read_all();
    CHECK(px_is(2, 2, 0, 255, 0));
    // Getting it back from the binding revives a public reference.
    CHECK(dev->GetTexture(0, &bound) == D3D_OK && bound && refcount(bound) == 1);
    CHECK(refcount(dev) == base + 2);
    CHECK(bound->Release() == 0);
    dev->SetTexture(0, NULL); /* now actually freed (LeakSanitizer checks) */
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);

    dev->SetStreamSource(0, NULL, 0);
    CHECK(refcount(vb) == 1);
    CHECK(vb->Release() == 0);
    CHECK(refcount(dev) == base);
}

// Texture::GetSurfaceLevel: descriptor, pixel upload through LockRect/
// UnlockRect, and reading the rendered result back.
static void test_surface_texture_level(IDirect3DDevice8 *dev)
{
    IDirect3DTexture8 *tex = NULL;
    IDirect3DSurface8 *surf = NULL, *bad = NULL;
    D3DSURFACE_DESC desc;
    D3DLOCKED_RECT lr;
    TLVertex v[4];

    CHECK(dev->CreateTexture(4, 4, 2, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex) == D3D_OK);
    if (!tex)
        return;

    CHECK(tex->GetSurfaceLevel(2, &bad) == D3DERR_INVALIDCALL); // only levels 0, 1 exist
    CHECK(tex->GetSurfaceLevel(0, NULL) == D3DERR_INVALIDCALL);

    CHECK(tex->GetSurfaceLevel(0, &surf) == D3D_OK);
    CHECK(surf != NULL);
    CHECK(surf->GetDesc(&desc) == D3D_OK);
    CHECK(desc.Width == 4 && desc.Height == 4 && desc.Format == D3DFMT_A8R8G8B8 &&
          desc.Type == D3DRTYPE_SURFACE && desc.Pool == D3DPOOL_MANAGED && desc.Size == 64);

    CHECK(surf->LockRect(&lr, NULL, 0) == D3D_OK && lr.Pitch == 16);
    for (int y = 0; y < 4; y++) {
        uint32_t *row = (uint32_t *)((uint8_t *)lr.pBits + (size_t)y * lr.Pitch);
        for (int x = 0; x < 4; x++)
            row[x] = 0xFF00FF00u; // ARGB green
    }
    CHECK(surf->UnlockRect() == D3D_OK);

    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0, 1.0f, 0);
    dev->SetTexture(0, tex);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetVertexShader(kTLFVF);
    tl_quad(v, 0, 0, 4, 4, D3DCOLOR_XRGB(255, 255, 255));
    CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(TLVertex)) == D3D_OK);
    read_all();
    CHECK(px_is(2, 2, 0, 255, 0));
    CHECK(px_is(6, 6, 0, 255, 0));
    dev->SetTexture(0, NULL);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);

    // Releasing the owning texture keeps the surface usable until it, too,
    // is released (checked for leaks under LeakSanitizer/ASan).
    CHECK(tex->Release() == 1); // still held by the surface
    CHECK(surf->GetDesc(&desc) == D3D_OK && desc.Width == 4);
    CHECK(surf->LockRect(&lr, NULL, 0) == D3D_OK);
    *(uint32_t *)lr.pBits = 0xFFFF0000u;
    CHECK(surf->UnlockRect() == D3D_OK);
    CHECK(surf->Release() == 0); // frees the surface, the texture and the device ref
}

// Surface reference counting mirrors Direct3D 8: a texture-level surface
// holds a reference on its owning texture (not the device directly), so the
// device stays alive through that chain even after the texture itself is
// released.
static void test_surface_refcounts(IDirect3DDevice8 *dev)
{
    IDirect3DTexture8 *tex = NULL;
    IDirect3DSurface8 *surf = NULL;
    IDirect3DDevice8 *got = NULL;
    D3DSURFACE_DESC desc;
    D3DLOCKED_RECT lr;
    unsigned long base = refcount(dev);

    CHECK(dev->CreateTexture(2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex) == D3D_OK);
    CHECK(refcount(dev) == base + 1);
    CHECK(tex->GetSurfaceLevel(0, &surf) == D3D_OK);
    CHECK(refcount(tex) == 2); // the surface holds a reference on the texture
    CHECK(refcount(surf) == 1);
    CHECK(refcount(dev) == base + 1); // unaffected: the surface goes through the texture

    CHECK(surf->GetDevice(&got) == D3D_OK && got == dev);
    CHECK(refcount(dev) == base + 2);
    got->Release();

    CHECK(tex->Release() == 1); // still held by the surface
    CHECK(refcount(dev) == base + 1);

    CHECK(surf->GetDesc(&desc) == D3D_OK && desc.Width == 2);
    CHECK(surf->LockRect(&lr, NULL, 0) == D3D_OK);
    *(uint32_t *)lr.pBits = 0xFFFFFFFFu;
    CHECK(surf->UnlockRect() == D3D_OK);

    CHECK(surf->Release() == 0); // frees the surface, the texture and the device ref
    CHECK(refcount(dev) == base);
}

// CreateImageSurface (a CPU-only D3DPOOL_SYSTEMMEM surface) and CopyRects,
// copying both a full surface and a sub-rect with an explicit destination
// point into a texture mip level, verified by rendering it.
static void test_image_surface_and_copyrects(IDirect3DDevice8 *dev)
{
    IDirect3DTexture8 *tex = NULL;
    IDirect3DSurface8 *img = NULL, *mismatch = NULL, *level0 = NULL;
    D3DSURFACE_DESC desc;
    D3DLOCKED_RECT lr;
    TLVertex v[4];
    RECT src_rect, bad_rect;
    POINT dst_pt;

    CHECK(dev->CreateImageSurface(0, 4, D3DFMT_A8R8G8B8, &img) == D3DERR_INVALIDCALL);
    CHECK(dev->CreateImageSurface(4, 4, D3DFMT_A8R8G8B8, NULL) == D3DERR_INVALIDCALL);
    CHECK(dev->CreateImageSurface(4, 4, D3DFMT_P8, &img) == D3DERR_INVALIDCALL); // not mappable

    CHECK(dev->CreateImageSurface(4, 4, D3DFMT_A8R8G8B8, &img) == D3D_OK);
    CHECK(img != NULL);
    CHECK(img->GetDesc(&desc) == D3D_OK);
    CHECK(desc.Width == 4 && desc.Height == 4 && desc.Format == D3DFMT_A8R8G8B8 &&
          desc.Pool == D3DPOOL_SYSTEMMEM && desc.Type == D3DRTYPE_SURFACE && desc.Usage == 0 &&
          desc.Size == 64);

    // Top-left 2x2 red, the rest blue.
    CHECK(img->LockRect(&lr, NULL, 0) == D3D_OK);
    for (int y = 0; y < 4; y++) {
        uint32_t *row = (uint32_t *)((uint8_t *)lr.pBits + (size_t)y * lr.Pitch);
        for (int x = 0; x < 4; x++)
            row[x] = (x < 2 && y < 2) ? 0xFFFF0000u : 0xFF0000FFu;
    }
    CHECK(img->UnlockRect() == D3D_OK);

    CHECK(dev->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex) == D3D_OK);
    CHECK(tex->GetSurfaceLevel(0, &level0) == D3D_OK);

    // Full-surface copy (pSourceRectsArray == NULL).
    CHECK(dev->CopyRects(img, NULL, 0, level0, NULL) == D3D_OK);

    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0, 1.0f, 0);
    dev->SetTexture(0, tex);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetVertexShader(kTLFVF);
    tl_quad(v, 0, 0, 4, 4, D3DCOLOR_XRGB(255, 255, 255));
    CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(TLVertex)) == D3D_OK);
    read_all();
    CHECK(px_is(0, 0, 255, 0, 0));  // texel (0,0): red
    CHECK(px_is(7, 7, 0, 0, 255));  // texel (3,3): blue

    // Sub-rect copy with an explicit destination point: move the 2x2 red
    // block to (2,2).
    src_rect.left = 0;
    src_rect.top = 0;
    src_rect.right = 2;
    src_rect.bottom = 2;
    dst_pt.x = 2;
    dst_pt.y = 2;
    CHECK(dev->CopyRects(img, &src_rect, 1, level0, &dst_pt) == D3D_OK);
    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0, 1.0f, 0);
    CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(TLVertex)) == D3D_OK);
    read_all();
    CHECK(px_is(5, 5, 255, 0, 0)); // texel (2,2): now red too
    CHECK(px_is(0, 0, 255, 0, 0)); // texel (0,0): still red
    CHECK(px_is(7, 0, 0, 0, 255)); // texel (3,0): still blue
    dev->SetTexture(0, NULL);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);

    // Error paths.
    CHECK(dev->CopyRects(NULL, NULL, 0, level0, NULL) == D3DERR_INVALIDCALL);
    CHECK(dev->CopyRects(img, NULL, 0, NULL, NULL) == D3DERR_INVALIDCALL);
    CHECK(dev->CopyRects(img, NULL, 1, level0, NULL) == D3DERR_INVALIDCALL); // cRects > 0, no rects

    bad_rect.left = 0;
    bad_rect.top = 0;
    bad_rect.right = 5; // out of bounds: the source surface is 4x4
    bad_rect.bottom = 5;
    CHECK(dev->CopyRects(img, &bad_rect, 1, level0, NULL) == D3DERR_INVALIDCALL);

    CHECK(dev->CreateImageSurface(4, 4, D3DFMT_R5G6B5, &mismatch) == D3D_OK);
    CHECK(dev->CopyRects(mismatch, NULL, 0, level0, NULL) == D3DERR_INVALIDCALL); // format mismatch
    CHECK(mismatch->Release() == 0);

    CHECK(level0->Release() == 0);
    CHECK(img->Release() == 0);
    CHECK(tex->Release() == 0);
}

// AddDirtyRect does not need to track anything (UnlockRect already uploaded
// the level), but it still validates the rectangle against the texture's
// level-0 size.
static void test_add_dirty_rect(IDirect3DDevice8 *dev)
{
    IDirect3DTexture8 *tex = NULL;
    RECT r;

    CHECK(dev->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex) == D3D_OK);
    CHECK(tex != NULL);

    CHECK(tex->AddDirtyRect(NULL) == D3D_OK); // whole texture

    r.left = 1;
    r.top = 1;
    r.right = 3;
    r.bottom = 3;
    CHECK(tex->AddDirtyRect(&r) == D3D_OK); // valid sub-rect

    r.left = 3;
    r.top = 3;
    r.right = 1;
    r.bottom = 1;
    CHECK(tex->AddDirtyRect(&r) == D3DERR_INVALIDCALL); // inverted

    r.left = 0;
    r.top = 0;
    r.right = 5;
    r.bottom = 5;
    CHECK(tex->AddDirtyRect(&r) == D3DERR_INVALIDCALL); // out of bounds (texture is 4x4)

    CHECK(tex->Release() == 0);
}

// UpdateTexture: source must be D3DPOOL_SYSTEMMEM, destination D3DPOOL_DEFAULT.
// It finds the source mip level whose size matches destination level 0 and
// copies that level and as many of the following ones as both chains have.
static void test_update_texture(IDirect3DDevice8 *dev)
{
    IDirect3DTexture8 *src = NULL, *dst = NULL;
    D3DLOCKED_RECT lr;
    TLVertex v[4];

    // Same-size multi-mip copy: both chains are 4x4/2x2/1x1. Mip 1 is
    // checked directly; mip 0 is checked by rendering through the
    // destination texture.
    CHECK(dev->CreateTexture(4, 4, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &src) == D3D_OK);
    CHECK(dev->CreateTexture(4, 4, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &dst) == D3D_OK);
    CHECK(src->GetLevelCount() == 3 && dst->GetLevelCount() == 3);

    CHECK(src->LockRect(0, &lr, NULL, 0) == D3D_OK);
    for (int y = 0; y < 4; y++) {
        uint32_t *row = (uint32_t *)((uint8_t *)lr.pBits + (size_t)y * lr.Pitch);
        for (int x = 0; x < 4; x++)
            row[x] = 0xFFFF0000u; // red
    }
    CHECK(src->UnlockRect(0) == D3D_OK);
    CHECK(src->LockRect(1, &lr, NULL, 0) == D3D_OK);
    uint32_t *r0 = (uint32_t *)lr.pBits, *r1 = (uint32_t *)((uint8_t *)lr.pBits + lr.Pitch);
    r0[0] = 0xFF00FF00u; // green
    r0[1] = 0xFF0000FFu; // blue
    r1[0] = 0xFFFFFFFFu; // white
    r1[1] = 0xFF000000u; // black
    CHECK(src->UnlockRect(1) == D3D_OK);

    CHECK(dev->UpdateTexture(src, dst) == D3D_OK);

    CHECK(dst->LockRect(1, &lr, NULL, 0) == D3D_OK);
    r0 = (uint32_t *)lr.pBits;
    r1 = (uint32_t *)((uint8_t *)lr.pBits + lr.Pitch);
    CHECK(r0[0] == 0xFF00FF00u && r0[1] == 0xFF0000FFu && r1[0] == 0xFFFFFFFFu && r1[1] == 0xFF000000u);
    CHECK(dst->UnlockRect(1) == D3D_OK);

    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0, 1.0f, 0);
    dev->SetTexture(0, dst);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetVertexShader(kTLFVF);
    tl_quad(v, 0, 0, 4, 4, D3DCOLOR_XRGB(255, 255, 255));
    CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(TLVertex)) == D3D_OK);
    read_all();
    CHECK(px_is(0, 0, 255, 0, 0));
    CHECK(px_is(7, 7, 255, 0, 0));
    dev->SetTexture(0, NULL);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);

    CHECK(src->Release() == 0);
    CHECK(dst->Release() == 0);
    src = dst = NULL;

    // Larger source to smaller destination: an 8x8 mip chain (8/4/2/1) onto a
    // 4x4 destination (4/2/1) copies starting at source mip 1.
    CHECK(dev->CreateTexture(8, 8, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &src) == D3D_OK);
    CHECK(dev->CreateTexture(4, 4, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &dst) == D3D_OK);
    CHECK(src->GetLevelCount() == 4 && dst->GetLevelCount() == 3);

    static const uint32_t kFill[3] = { 0xFF00FFFFu, 0xFFFF00FFu, 0xFFFFFF00u }; // cyan, magenta, yellow
    for (UINT lvl = 1; lvl <= 3; lvl++) {
        D3DSURFACE_DESC d;
        CHECK(src->GetLevelDesc(lvl, &d) == D3D_OK);
        CHECK(src->LockRect(lvl, &lr, NULL, 0) == D3D_OK);
        for (UINT y = 0; y < d.Height; y++) {
            uint32_t *row = (uint32_t *)((uint8_t *)lr.pBits + (size_t)y * lr.Pitch);
            for (UINT x = 0; x < d.Width; x++)
                row[x] = kFill[lvl - 1];
        }
        CHECK(src->UnlockRect(lvl) == D3D_OK);
    }

    CHECK(dev->UpdateTexture(src, dst) == D3D_OK);

    for (UINT lvl = 0; lvl < 3; lvl++) {
        D3DSURFACE_DESC d;
        CHECK(dst->GetLevelDesc(lvl, &d) == D3D_OK);
        CHECK(dst->LockRect(lvl, &lr, NULL, 0) == D3D_OK);
        bool ok = true;
        for (UINT y = 0; y < d.Height; y++) {
            uint32_t *row = (uint32_t *)((uint8_t *)lr.pBits + (size_t)y * lr.Pitch);
            for (UINT x = 0; x < d.Width; x++)
                ok = ok && row[x] == kFill[lvl];
        }
        CHECK(ok);
        CHECK(dst->UnlockRect(lvl) == D3D_OK);
    }

    CHECK(src->Release() == 0);
    CHECK(dst->Release() == 0);
    src = dst = NULL;

    // DXT1 format copy: a single compressed block round-trips byte for byte.
    CHECK(dev->CreateTexture(4, 4, 1, 0, D3DFMT_DXT1, D3DPOOL_SYSTEMMEM, &src) == D3D_OK);
    CHECK(dev->CreateTexture(4, 4, 1, 0, D3DFMT_DXT1, D3DPOOL_DEFAULT, &dst) == D3D_OK);
    static const uint8_t kBlock[8] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07 };
    CHECK(src->LockRect(0, &lr, NULL, 0) == D3D_OK);
    memcpy(lr.pBits, kBlock, sizeof(kBlock));
    CHECK(src->UnlockRect(0) == D3D_OK);

    CHECK(dev->UpdateTexture(src, dst) == D3D_OK);

    CHECK(dst->LockRect(0, &lr, NULL, 0) == D3D_OK);
    CHECK(memcmp(lr.pBits, kBlock, sizeof(kBlock)) == 0);
    CHECK(dst->UnlockRect(0) == D3D_OK);
    CHECK(src->Release() == 0);
    CHECK(dst->Release() == 0);
    src = dst = NULL;

    // Error paths.
    IDirect3DTexture8 *esrc = NULL, *edst = NULL, *edst_fmt = NULL, *esrc_small = NULL,
                       *esrc_nomatch = NULL;
    CHECK(dev->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &esrc) == D3D_OK);
    CHECK(dev->CreateTexture(4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &edst) == D3D_OK);

    CHECK(dev->UpdateTexture(NULL, edst) == D3DERR_INVALIDCALL);
    CHECK(dev->UpdateTexture(esrc, NULL) == D3DERR_INVALIDCALL);

    CHECK(dev->CreateTexture(4, 4, 1, 0, D3DFMT_R5G6B5, D3DPOOL_DEFAULT, &edst_fmt) == D3D_OK);
    CHECK(dev->UpdateTexture(esrc, edst_fmt) == D3DERR_INVALIDCALL); // format mismatch

    CHECK(dev->CreateTexture(2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &esrc_small) == D3D_OK);
    CHECK(dev->UpdateTexture(esrc_small, edst) == D3DERR_INVALIDCALL); // source smaller than destination

    CHECK(dev->CreateTexture(6, 6, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &esrc_nomatch) == D3D_OK);
    CHECK(dev->UpdateTexture(esrc_nomatch, edst) == D3DERR_INVALIDCALL); // no matching mip dimension

    CHECK(esrc->Release() == 0);
    CHECK(edst->Release() == 0);
    CHECK(edst_fmt->Release() == 0);
    CHECK(esrc_small->Release() == 0);
    CHECK(esrc_nomatch->Release() == 0);
}

// ---- State blocks -----------------------------------------------------------------------

// BeginStateBlock/EndStateBlock record without touching live state;
// ApplyStateBlock pushes the recorded values to live state, which switches
// the rendered pixel output; DeleteStateBlock invalidates the token.
static void test_state_block_record_and_apply(IDirect3DDevice8 *dev)
{
    DWORD token = 0, v = 0;
    TLVertex quad[4];

    dev->SetVertexShader(kTLFVF);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
    dev->SetRenderState(D3DRS_TEXTUREFACTOR, D3DCOLOR_XRGB(255, 0, 0));
    tl_quad(quad, 0, 0, 4, 4, D3DCOLOR_XRGB(0, 0, 0));
    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0, 1.0f, 0);
    CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(TLVertex)) == D3D_OK);
    read_all();
    CHECK(px_is(2, 2, 255, 0, 0)); // baseline: red

    CHECK(dev->BeginStateBlock() == D3D_OK);
    CHECK(dev->SetRenderState(D3DRS_TEXTUREFACTOR, D3DCOLOR_XRGB(0, 255, 0)) == D3D_OK);
    CHECK(dev->EndStateBlock(&token) == D3D_OK);

    // Recording did not touch live state.
    CHECK(dev->GetRenderState(D3DRS_TEXTUREFACTOR, &v) == D3D_OK && v == (DWORD)D3DCOLOR_XRGB(255, 0, 0));
    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0, 1.0f, 0);
    CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(TLVertex)) == D3D_OK);
    read_all();
    CHECK(px_is(2, 2, 255, 0, 0)); // still red

    CHECK(dev->ApplyStateBlock(token) == D3D_OK);
    CHECK(dev->GetRenderState(D3DRS_TEXTUREFACTOR, &v) == D3D_OK && v == (DWORD)D3DCOLOR_XRGB(0, 255, 0));
    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0, 1.0f, 0);
    CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(TLVertex)) == D3D_OK);
    read_all();
    CHECK(px_is(2, 2, 0, 255, 0)); // now green

    CHECK(dev->DeleteStateBlock(token) == D3D_OK);
    CHECK(dev->ApplyStateBlock(token) == D3DERR_INVALIDCALL); // token invalidated

    dev->SetRenderState(D3DRS_TEXTUREFACTOR, 0xFFFFFFFFu);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
}

// CaptureStateBlock refreshes only the slots the block already holds; a
// render state never touched by the block is left alone by both Capture and
// Apply.
static void test_state_block_capture(IDirect3DDevice8 *dev)
{
    DWORD token = 0, v = 0;

    dev->SetRenderState(D3DRS_TEXTUREFACTOR, D3DCOLOR_XRGB(10, 10, 10));
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);

    CHECK(dev->BeginStateBlock() == D3D_OK);
    CHECK(dev->SetRenderState(D3DRS_TEXTUREFACTOR, D3DCOLOR_XRGB(20, 20, 20)) == D3D_OK);
    CHECK(dev->EndStateBlock(&token) == D3D_OK); // block holds TEXTUREFACTOR only

    dev->SetRenderState(D3DRS_TEXTUREFACTOR, D3DCOLOR_XRGB(30, 30, 30));
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_CW); // never part of the block

    CHECK(dev->CaptureStateBlock(token) == D3D_OK); // block's TEXTUREFACTOR becomes (30,30,30)

    dev->SetRenderState(D3DRS_TEXTUREFACTOR, D3DCOLOR_XRGB(40, 40, 40));
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);

    CHECK(dev->ApplyStateBlock(token) == D3D_OK);
    CHECK(dev->GetRenderState(D3DRS_TEXTUREFACTOR, &v) == D3D_OK && v == (DWORD)D3DCOLOR_XRGB(30, 30, 30));
    CHECK(dev->GetRenderState(D3DRS_CULLMODE, &v) == D3D_OK && v == (DWORD)D3DCULL_CCW); // untouched by Apply

    CHECK(dev->DeleteStateBlock(token) == D3D_OK);
    dev->SetRenderState(D3DRS_TEXTUREFACTOR, 0xFFFFFFFFu);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW);
}

// CreateStateBlock(D3DSBT_PIXELSTATE/VERTEXSTATE/ALL) snapshot disjoint
// subsets of live state (see d3dshim/README.md); each ApplyStateBlock only
// ever touches its own subset.
static void test_state_block_create_types(IDirect3DDevice8 *dev)
{
    DWORD pixel_tok = 0, vertex_tok = 0, all_tok = 0, v = 0;
    DWORD base_tf = 0, base_colorop = 0, base_lighting = 0;
    D3DMATRIX base_world, mutated, got;

    CHECK(dev->GetRenderState(D3DRS_TEXTUREFACTOR, &base_tf) == D3D_OK);
    CHECK(dev->GetTextureStageState(0, D3DTSS_COLOROP, &base_colorop) == D3D_OK);
    CHECK(dev->GetRenderState(D3DRS_LIGHTING, &base_lighting) == D3D_OK);
    CHECK(dev->GetTransform(D3DTS_WORLD, &base_world) == D3D_OK);

    CHECK(dev->CreateStateBlock(D3DSBT_PIXELSTATE, &pixel_tok) == D3D_OK);
    CHECK(dev->CreateStateBlock(D3DSBT_VERTEXSTATE, &vertex_tok) == D3D_OK);
    CHECK(dev->CreateStateBlock(D3DSBT_ALL, &all_tok) == D3D_OK);

    memset(&mutated, 0, sizeof(mutated));
    mutated._11 = mutated._22 = mutated._33 = mutated._44 = 3.0f;

    dev->SetRenderState(D3DRS_TEXTUREFACTOR, ~base_tf);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_ADD);
    dev->SetRenderState(D3DRS_LIGHTING, !base_lighting);
    dev->SetTransform(D3DTS_WORLD, &mutated);

    // A PIXELSTATE block restores pixel fields only.
    CHECK(dev->ApplyStateBlock(pixel_tok) == D3D_OK);
    CHECK(dev->GetRenderState(D3DRS_TEXTUREFACTOR, &v) == D3D_OK && v == base_tf);
    CHECK(dev->GetTextureStageState(0, D3DTSS_COLOROP, &v) == D3D_OK && v == base_colorop);
    CHECK(dev->GetRenderState(D3DRS_LIGHTING, &v) == D3D_OK && v == (DWORD)!base_lighting); // untouched
    CHECK(dev->GetTransform(D3DTS_WORLD, &got) == D3D_OK && got._11 == 3.0f);               // untouched

    dev->SetRenderState(D3DRS_TEXTUREFACTOR, ~base_tf);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_ADD);

    // A VERTEXSTATE block restores vertex fields only.
    CHECK(dev->ApplyStateBlock(vertex_tok) == D3D_OK);
    CHECK(dev->GetRenderState(D3DRS_LIGHTING, &v) == D3D_OK && v == base_lighting);
    CHECK(dev->GetTransform(D3DTS_WORLD, &got) == D3D_OK && got._11 == base_world._11);
    CHECK(dev->GetRenderState(D3DRS_TEXTUREFACTOR, &v) == D3D_OK && v == ~base_tf);               // untouched
    CHECK(dev->GetTextureStageState(0, D3DTSS_COLOROP, &v) == D3D_OK && v == (DWORD)D3DTOP_ADD);  // untouched

    dev->SetRenderState(D3DRS_TEXTUREFACTOR, ~base_tf);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_ADD);
    dev->SetRenderState(D3DRS_LIGHTING, !base_lighting);
    dev->SetTransform(D3DTS_WORLD, &mutated);

    // An ALL block restores everything.
    CHECK(dev->ApplyStateBlock(all_tok) == D3D_OK);
    CHECK(dev->GetRenderState(D3DRS_TEXTUREFACTOR, &v) == D3D_OK && v == base_tf);
    CHECK(dev->GetTextureStageState(0, D3DTSS_COLOROP, &v) == D3D_OK && v == base_colorop);
    CHECK(dev->GetRenderState(D3DRS_LIGHTING, &v) == D3D_OK && v == base_lighting);
    CHECK(dev->GetTransform(D3DTS_WORLD, &got) == D3D_OK && got._11 == base_world._11);

    CHECK(dev->DeleteStateBlock(pixel_tok) == D3D_OK);
    CHECK(dev->DeleteStateBlock(vertex_tok) == D3D_OK);
    CHECK(dev->DeleteStateBlock(all_tok) == D3D_OK);
    CHECK(dev->ApplyStateBlock(pixel_tok) == D3DERR_INVALIDCALL); // deleted
}

// A texture captured by a state block stays alive and renders correctly
// after its public reference is released and the live binding is cleared;
// DeleteStateBlock then frees the shim's own binding (checked under
// ASan/LeakSanitizer: see the build-san instructions in the top-level
// README).
static void test_state_block_texture_lifetime(IDirect3DDevice8 *dev)
{
    IDirect3DTexture8 *tex = NULL;
    D3DLOCKED_RECT lr;
    DWORD token = 0;
    TLVertex v[4];

    CHECK(dev->CreateTexture(2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex) == D3D_OK);
    if (!tex)
        return;
    CHECK(tex->LockRect(0, &lr, NULL, 0) == D3D_OK);
    for (int i = 0; i < 4; i++)
        ((uint32_t *)lr.pBits)[i] = 0xFF00FF00u; // ARGB green
    CHECK(tex->UnlockRect(0) == D3D_OK);

    dev->SetVertexShader(kTLFVF);
    dev->SetTexture(0, tex);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);

    CHECK(dev->CreateStateBlock(D3DSBT_PIXELSTATE, &token) == D3D_OK);

    CHECK(tex->Release() == 0); // public ref gone; still bound live and by the block
    dev->SetTexture(0, NULL);   // drop the live binding too

    dev->Clear(0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 0, 255), 1.0f, 0);
    tl_quad(v, 0, 0, 4, 4, D3DCOLOR_XRGB(255, 255, 255));
    CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(TLVertex)) == D3D_OK);
    read_all();
    CHECK(px_is(2, 2, 255, 255, 255)); // no texture bound live: the diffuse colour shows

    CHECK(dev->ApplyStateBlock(token) == D3D_OK); // rebinds the texture the block held
    dev->Clear(0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 0, 255), 1.0f, 0);
    CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(TLVertex)) == D3D_OK);
    read_all();
    CHECK(px_is(2, 2, 0, 255, 0)); // the texture renders again

    dev->SetTexture(0, NULL);                      // drop Apply's live binding
    CHECK(dev->DeleteStateBlock(token) == D3D_OK); // frees the block's own binding
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
}

static void test_state_block_errors(IDirect3DDevice8 *dev)
{
    DWORD token = 0, discard = 0;

    CHECK(dev->CreateStateBlock((D3DSTATEBLOCKTYPE)0, &token) == D3DERR_INVALIDCALL);
    CHECK(dev->CreateStateBlock(D3DSBT_ALL, NULL) == D3DERR_INVALIDCALL);

    // Nested BeginStateBlock fails without aborting the original recording,
    // and every other state-block call fails while recording too.
    CHECK(dev->BeginStateBlock() == D3D_OK);
    CHECK(dev->BeginStateBlock() == D3DERR_INVALIDCALL);
    CHECK(dev->EndStateBlock(NULL) == D3DERR_INVALIDCALL);
    CHECK(dev->CreateStateBlock(D3DSBT_ALL, &token) == D3DERR_INVALIDCALL);
    CHECK(dev->ApplyStateBlock(1) == D3DERR_INVALIDCALL);
    CHECK(dev->CaptureStateBlock(1) == D3DERR_INVALIDCALL);
    CHECK(dev->DeleteStateBlock(1) == D3DERR_INVALIDCALL);
    CHECK(dev->EndStateBlock(&discard) == D3D_OK); // still recording: the bad calls above did not abort it
    CHECK(dev->DeleteStateBlock(discard) == D3D_OK);

    CHECK(dev->EndStateBlock(&discard) == D3DERR_INVALIDCALL); // not recording

    CHECK(dev->ApplyStateBlock(0) == D3DERR_INVALIDCALL); // token 0 is never issued
    CHECK(dev->CaptureStateBlock(0) == D3DERR_INVALIDCALL);
    CHECK(dev->DeleteStateBlock(0) == D3DERR_INVALIDCALL);
    CHECK(dev->ApplyStateBlock(0xDEADBEEFu) == D3DERR_INVALIDCALL); // never issued
}

// ---- Declaration-only vertex shaders -----------------------------------------------------

// A declaration-only vertex shader built from a stream-0 declaration decodes
// to the same FVF a hand-written SetVertexShader(kTLFVF) would use;
// GetVertexShader returns the declaration handle, not the FVF it decoded to.
static void test_vertex_declaration_shader(IDirect3DDevice8 *dev)
{
    IDirect3DTexture8 *tex = NULL;
    D3DLOCKED_RECT lr;
    DWORD handle = 0, got = 0;
    TLVertex v[4];
    const DWORD decl[] = {
        D3DVSD_STREAM(0),
        D3DVSD_REG(D3DVSDE_POSITION, D3DVSDT_FLOAT4),
        D3DVSD_REG(D3DVSDE_DIFFUSE, D3DVSDT_D3DCOLOR),
        D3DVSD_REG(D3DVSDE_TEXCOORD0, D3DVSDT_FLOAT2),
        D3DVSD_END(),
    };

    CHECK(dev->CreateVertexShader(decl, NULL, &handle, 0) == D3D_OK);
    CHECK((handle & 1) == 1);

    CHECK(dev->CreateTexture(2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex) == D3D_OK);
    if (!tex)
        return;
    CHECK(tex->LockRect(0, &lr, NULL, 0) == D3D_OK);
    for (int i = 0; i < 4; i++)
        ((uint32_t *)lr.pBits)[i] = 0xFFFF0000u; // ARGB red
    CHECK(tex->UnlockRect(0) == D3D_OK);

    CHECK(dev->SetVertexShader(handle) == D3D_OK);
    CHECK(dev->GetVertexShader(&got) == D3D_OK && got == handle);

    dev->Clear(0, NULL, D3DCLEAR_TARGET, 0, 1.0f, 0);
    dev->SetTexture(0, tex);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    tl_quad(v, 0, 0, 4, 4, D3DCOLOR_XRGB(255, 255, 255));
    CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(TLVertex)) == D3D_OK);
    read_all();
    CHECK(px_is(2, 2, 255, 0, 0)); // red texture rendered through the declaration shader

    dev->SetTexture(0, NULL);
    CHECK(tex->Release() == 0);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    dev->SetVertexShader(kTLFVF);

    CHECK(dev->DeleteVertexShader(handle) == D3D_OK);
    CHECK(dev->SetVertexShader(handle) == D3DERR_INVALIDCALL); // deleted
}

static void test_vertex_declaration_errors(IDirect3DDevice8 *dev)
{
    DWORD handle = 0;
    const DWORD bytecode[] = { 0x12345678u }; // dummy non-null pFunction
    const DWORD bad_stream[] = {
        D3DVSD_STREAM(1),
        D3DVSD_REG(D3DVSDE_POSITION, D3DVSDT_FLOAT3),
        D3DVSD_END(),
    };
    const DWORD bad_register[] = {
        D3DVSD_STREAM(0),
        D3DVSD_REG(2 /* unsupported register */, D3DVSDT_FLOAT4),
        D3DVSD_END(),
    };
    // SKIP and CONST tokens are parsed (and the embedded CONST data safely
    // skipped) without affecting the resulting FVF.
    const DWORD skip_and_const[] = {
        D3DVSD_STREAM(0),
        D3DVSD_REG(D3DVSDE_POSITION, D3DVSDT_FLOAT3),
        D3DVSD_SKIP(4),
        D3DVSD_CONST(0, 1), 0, 0, 0, 0, // one embedded float4 constant
        D3DVSD_REG(D3DVSDE_DIFFUSE, D3DVSDT_D3DCOLOR),
        D3DVSD_END(),
    };

    CHECK(dev->CreateVertexShader(NULL, NULL, &handle, 0) == D3DERR_INVALIDCALL);
    CHECK(dev->CreateVertexShader(bad_stream, NULL, NULL, 0) == D3DERR_INVALIDCALL);
    CHECK(dev->CreateVertexShader(bad_stream, (const DWORD *)bytecode, &handle, 0) ==
          D3DERR_INVALIDCALL);
    CHECK(dev->CreateVertexShader(bad_stream, NULL, &handle, 0) == D3DERR_INVALIDCALL); // stream != 0
    CHECK(dev->CreateVertexShader(bad_register, NULL, &handle, 0) == D3DERR_INVALIDCALL);

    handle = 0;
    CHECK(dev->CreateVertexShader(skip_and_const, NULL, &handle, 0) == D3D_OK);
    CHECK((handle & 1) == 1);
    CHECK(dev->DeleteVertexShader(handle) == D3D_OK);

    CHECK(dev->DeleteVertexShader(kTLFVF) == D3DERR_INVALIDCALL);     // an FVF, not a declaration handle
    CHECK(dev->DeleteVertexShader(handle) == D3DERR_INVALIDCALL);     // already deleted
    CHECK(dev->DeleteVertexShader(0xFFFFFFFFu) == D3DERR_INVALIDCALL); // never allocated
}

// SetVertexShaderConstant/GetVertexShaderConstant: round trip, the 96
// register bound (with overflow-safe checking), and recording leaving live
// constants untouched.
static void test_vertex_shader_constants(IDirect3DDevice8 *dev)
{
    const float data[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    const float other[4] = { 9, 9, 9, 9 };
    float out[8] = {};
    DWORD token = 0;

    CHECK(dev->SetVertexShaderConstant(10, data, 2) == D3D_OK);
    CHECK(dev->GetVertexShaderConstant(10, out, 2) == D3D_OK);
    CHECK(memcmp(out, data, sizeof(data)) == 0);

    CHECK(dev->SetVertexShaderConstant(95, data, 1) == D3D_OK);             // last register: fits exactly
    CHECK(dev->SetVertexShaderConstant(96, data, 1) == D3DERR_INVALIDCALL); // one past the end
    CHECK(dev->SetVertexShaderConstant(96, data, 0) == D3D_OK);             // empty range at the boundary
    CHECK(dev->SetVertexShaderConstant(0xFFFFFFFFu, data, 1) == D3DERR_INVALIDCALL); // no overflow
    CHECK(dev->SetVertexShaderConstant(50, NULL, 1) == D3DERR_INVALIDCALL);
    CHECK(dev->GetVertexShaderConstant(0xFFFFFFFFu, out, 1) == D3DERR_INVALIDCALL);
    CHECK(dev->GetVertexShaderConstant(50, NULL, 1) == D3DERR_INVALIDCALL);

    // Recording does not mutate live constants.
    CHECK(dev->BeginStateBlock() == D3D_OK);
    CHECK(dev->SetVertexShaderConstant(10, other, 1) == D3D_OK);
    CHECK(dev->EndStateBlock(&token) == D3D_OK);
    memset(out, 0, sizeof(out));
    CHECK(dev->GetVertexShaderConstant(10, out, 2) == D3D_OK);
    CHECK(memcmp(out, data, sizeof(data)) == 0); // unchanged
    CHECK(dev->DeleteStateBlock(token) == D3D_OK);
}

// With no texture bound, a colour or alpha op that reads D3DTA_TEXTURE passes
// CURRENT (the diffuse colour in stage 0) through, as Direct3D does. Starts
// from a fresh device so the default stage states are the real ones.
static void test_untextured_stages(IDirect3D8 *d3d)
{
    D3DPRESENT_PARAMETERS pp;
    IDirect3DDevice8 *dev = NULL;
    TLVertex v[4];

    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = 32;
    pp.BackBufferHeight = 24;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.Windowed = TRUE;
    CHECK(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, NULL,
                            D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev) == D3D_OK);
    if (!dev)
        return;
    dev->BeginScene();
    dev->SetVertexShader(kTLFVF);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);

    auto draw = [&](D3DCOLOR diffuse) {
        dev->Clear(0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 0, 255), 1.0f, 0);
        tl_quad(v, 0, 0, 4, 4, diffuse);
        CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(TLVertex)) == D3D_OK);
        read_all();
    };

    // Default stage states (alpha is SELECTARG1 of the texture): a translucent
    // untextured quad keeps its diffuse alpha.
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    draw(D3DCOLOR_ARGB(128, 255, 0, 0));
    CHECK(px_is(2, 2, 128, 0, 127));
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);

    dev->SetRenderState(D3DRS_TEXTUREFACTOR, D3DCOLOR_XRGB(255, 255, 0));

    // SELECTARG1 of the texture, even complemented, gives the diffuse colour.
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    draw(D3DCOLOR_XRGB(0, 255, 0));
    CHECK(px_is(2, 2, 0, 255, 0));
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE | D3DTA_COMPLEMENT);
    draw(D3DCOLOR_XRGB(0, 255, 0));
    CHECK(px_is(2, 2, 0, 255, 0));

    // The whole op is replaced, so the other argument is not applied.
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_TFACTOR);
    draw(D3DCOLOR_XRGB(0, 255, 0));
    CHECK(px_is(2, 2, 0, 255, 0));

    // An op that never reads its texture argument is left alone.
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
    draw(D3DCOLOR_XRGB(0, 255, 0));
    CHECK(px_is(2, 2, 255, 255, 0));

    // The second argument counts too.
    dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_TEXTURE);
    draw(D3DCOLOR_XRGB(0, 255, 0));
    CHECK(px_is(2, 2, 0, 255, 0));

    // In stage 1, CURRENT is the result of stage 0.
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_ADD);
    dev->SetTextureStageState(1, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(1, D3DTSS_COLORARG2, D3DTA_CURRENT);
    draw(D3DCOLOR_XRGB(0, 255, 0));
    CHECK(px_is(2, 2, 255, 255, 0));

    // The substitution is per draw: stored stage states are untouched and a
    // texture bound later is sampled again.
    DWORD value = 0;
    CHECK(dev->GetTextureStageState(1, D3DTSS_COLOROP, &value) == D3D_OK && value == D3DTOP_ADD);
    IDirect3DTexture8 *tex = create_quadrant_texture(dev);
    CHECK(tex != NULL);
    if (tex) {
        dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        dev->SetTexture(1, tex);
        draw(D3DCOLOR_XRGB(255, 255, 255));
        CHECK(px_is(0, 0, 255, 0, 0));
        dev->SetTexture(1, NULL);
        CHECK(tex->Release() == 0);
    }

    dev->EndScene();
    CHECK(dev->Release() == 0);
}

// Never calling SetMaterial leaves an all-zero material, as in Direct3D:
// lit geometry without vertex colours is black, while vertex colours still
// drive diffuse through the default D3DRS_DIFFUSEMATERIALSOURCE = COLOR1.
static void test_default_material(IDirect3D8 *d3d)
{
    D3DPRESENT_PARAMETERS pp;
    IDirect3DDevice8 *dev = NULL;
    D3DMATERIAL8 mat;
    D3DLIGHT8 light;
    const LVertex plain[4] = { { -1, 1, 0.5f, 0, 0, -1 }, { 1, 1, 0.5f, 0, 0, -1 },
                               { -1, -1, 0.5f, 0, 0, -1 }, { 1, -1, 0.5f, 0, 0, -1 } };
    struct NCVertex {
        float x, y, z, nx, ny, nz;
        D3DCOLOR c;
    };
    const D3DCOLOR red = D3DCOLOR_XRGB(255, 0, 0);
    const NCVertex colored[4] = { { -1, 1, 0.5f, 0, 0, -1, red }, { 1, 1, 0.5f, 0, 0, -1, red },
                                  { -1, -1, 0.5f, 0, 0, -1, red }, { 1, -1, 0.5f, 0, 0, -1, red } };

    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = 32;
    pp.BackBufferHeight = 24;
    pp.EnableAutoDepthStencil = TRUE;
    CHECK(d3d->CreateDevice(0, D3DDEVTYPE_HAL, NULL, 0, &pp, &dev) == D3D_OK);
    if (!dev)
        return;
    CHECK(dev->GetMaterial(&mat) == D3D_OK);
    CHECK(mat.Diffuse.r == 0 && mat.Diffuse.a == 0 && mat.Ambient.g == 0 && mat.Power == 0);

    memset(&light, 0, sizeof(light));
    light.Type = D3DLIGHT_DIRECTIONAL;
    light.Diffuse.r = light.Diffuse.g = light.Diffuse.b = 1.0f;
    light.Direction.z = 1.0f;
    dev->SetLight(0, &light);
    dev->LightEnable(0, TRUE);
    dev->SetVertexShader(kLFVF);
    dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, D3DCOLOR_XRGB(0, 0, 255), 1.0f, 0);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, plain, sizeof(LVertex));
    read_all();
    CHECK(px_is(20, 20, 0, 0, 0));
    dev->SetVertexShader(D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE);
    dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, colored, sizeof(NCVertex));
    read_all();
    CHECK(px_is(20, 20, 255, 0, 0));
    CHECK(dev->Release() == 0);
}

// Releasing the device first is legal: it lives until its last resource goes.
static void test_device_outlived(IDirect3D8 *d3d)
{
    D3DPRESENT_PARAMETERS pp;
    IDirect3DDevice8 *dev = NULL, *got = NULL;
    IDirect3DIndexBuffer8 *ib = NULL;

    memset(&pp, 0, sizeof(pp));
    CHECK(d3d->CreateDevice(0, D3DDEVTYPE_HAL, NULL, 0, &pp, &dev) == D3D_OK);
    if (!dev)
        return;
    CHECK(dev->CreateIndexBuffer(12, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib) == D3D_OK);
    CHECK(dev->SetIndices(ib, 0) == D3D_OK);
    CHECK(dev->Release() == 1); /* still held by the index buffer */
    CHECK(ib->GetDevice(&got) == D3D_OK && got == dev);
    CHECK(got->Release() == 1);
    CHECK(ib->Release() == 0); /* frees the device, which drops its binding */
}

// GetBackBuffer, GetRenderTarget and GetDepthStencilSurface return
// descriptor-only surfaces: not lockable, and matching the device's virtual
// back-buffer size and formats (see "Resolution scaling" in the README).
static void test_backbuffer_and_depth_stencil(IDirect3D8 *d3d)
{
    D3DPRESENT_PARAMETERS pp;
    IDirect3DDevice8 *dev = NULL;
    IDirect3DSurface8 *bb = NULL, *rt = NULL, *ds = NULL;
    D3DSURFACE_DESC desc;
    D3DLOCKED_RECT lr;

    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = 16;
    pp.BackBufferHeight = 8;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D16;
    CHECK(d3d->CreateDevice(0, D3DDEVTYPE_HAL, NULL, 0, &pp, &dev) == D3D_OK);
    if (!dev)
        return;

    CHECK(dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &bb) == D3D_OK);
    CHECK(bb != NULL);
    CHECK(bb->GetDesc(&desc) == D3D_OK);
    CHECK(desc.Width == 16 && desc.Height == 8 && desc.Format == D3DFMT_X8R8G8B8 &&
          desc.Usage == D3DUSAGE_RENDERTARGET && desc.Pool == D3DPOOL_DEFAULT &&
          desc.Type == D3DRTYPE_SURFACE);
    CHECK(bb->LockRect(&lr, NULL, 0) == D3DERR_INVALIDCALL);
    CHECK(bb->UnlockRect() == D3DERR_INVALIDCALL);
    CHECK(bb->Release() == 0);

    CHECK(dev->GetRenderTarget(&rt) == D3D_OK);
    CHECK(rt != NULL);
    CHECK(rt->GetDesc(&desc) == D3D_OK && desc.Width == 16 && desc.Height == 8 &&
          desc.Usage == D3DUSAGE_RENDERTARGET);
    CHECK(rt->Release() == 0);

    CHECK(dev->GetDepthStencilSurface(&ds) == D3D_OK);
    CHECK(ds != NULL);
    CHECK(ds->GetDesc(&desc) == D3D_OK && desc.Width == 16 && desc.Height == 8 &&
          desc.Format == D3DFMT_D16 && desc.Usage == D3DUSAGE_DEPTHSTENCIL &&
          desc.Pool == D3DPOOL_DEFAULT);
    CHECK(ds->LockRect(&lr, NULL, 0) == D3DERR_INVALIDCALL);
    CHECK(ds->Release() == 0);

    // Invalid index/type/null-pointer error paths.
    CHECK(dev->GetBackBuffer(1, D3DBACKBUFFER_TYPE_MONO, &bb) == D3DERR_INVALIDCALL);
    CHECK(dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_LEFT, &bb) == D3DERR_INVALIDCALL);
    CHECK(dev->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, NULL) == D3DERR_INVALIDCALL);
    CHECK(dev->GetRenderTarget(NULL) == D3DERR_INVALIDCALL);
    CHECK(dev->GetDepthStencilSurface(NULL) == D3DERR_INVALIDCALL);

    // Resetting without a depth-stencil buffer makes it unavailable.
    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = 16;
    pp.BackBufferHeight = 8;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.EnableAutoDepthStencil = FALSE;
    CHECK(dev->Reset(&pp) == D3D_OK);
    CHECK(dev->GetDepthStencilSurface(&ds) == D3DERR_NOTFOUND);
    CHECK(ds == NULL);

    CHECK(dev->Release() == 0);
}

static void test_state_and_transform(IDirect3DDevice8 *dev)
{
    DWORD v = 0;
    D3DMATRIX m, out;
    D3DVIEWPORT8 vp;

    CHECK(dev->GetRenderState(D3DRS_ZFUNC, &v) == D3D_OK && v == D3DCMP_LESSEQUAL);
    CHECK(dev->GetTextureStageState(1, D3DTSS_COLOROP, &v) == D3D_OK && v == D3DTOP_DISABLE);
    CHECK(dev->GetViewport(&vp) == D3D_OK && vp.Width == 32 && vp.Height == 24);
    memset(&m, 0, sizeof(m));
    m._11 = m._22 = m._33 = m._44 = 2.0f;
    dev->SetTransform(D3DTS_WORLD, &m);
    dev->MultiplyTransform(D3DTS_WORLD, &m);
    CHECK(dev->GetTransform(D3DTS_WORLD, &out) == D3D_OK && out._11 == 4.0f && out._44 == 4.0f);
    m._11 = m._22 = m._33 = m._44 = 1.0f;
    dev->SetTransform(D3DTS_WORLD, &m);
    CHECK(dev->SetPixelShader(1) == D3DERR_INVALIDCALL);
    CHECK(dev->SetVertexShader(0x12345) == D3DERR_INVALIDCALL);
}

// Cursor, gamma ramp and resource manager: there is no real hardware cursor
// or gamma ramp on this target, so these are stored/no-op stubs (see
// d3dshim/README.md). Must run before anything else touches the gamma ramp,
// since it checks the identity default set at device creation.
static void test_cursor_gamma_resource_manager(IDirect3DDevice8 *dev)
{
    IDirect3DSurface8 *cursor = NULL;
    D3DGAMMARAMP ramp, custom;

    CHECK(dev->SetCursorProperties(0, 0, NULL) == D3DERR_INVALIDCALL);
    CHECK(dev->CreateImageSurface(8, 8, D3DFMT_A8R8G8B8, &cursor) == D3D_OK);
    CHECK(dev->SetCursorProperties(0, 0, cursor) == D3D_OK);
    dev->SetCursorPosition(10, 20, 0); // no-op; just must be callable
    CHECK(cursor->Release() == 0);

    CHECK(dev->ShowCursor(TRUE) == FALSE);  // starts hidden
    CHECK(dev->ShowCursor(FALSE) == TRUE);  // returns the previous state
    CHECK(dev->ShowCursor(FALSE) == FALSE);

    memset(&ramp, 0xAA, sizeof(ramp));
    dev->GetGammaRamp(&ramp);
    CHECK(ramp.red[0] == 0 && ramp.red[255] == 65535);
    CHECK(ramp.green[128] == 128 * 257 && ramp.blue[1] == 257);

    memset(&custom, 0, sizeof(custom));
    for (int i = 0; i < 256; i++) {
        custom.red[i] = (WORD)(255 - i);
        custom.green[i] = (WORD)i;
        custom.blue[i] = 1234;
    }
    dev->SetGammaRamp(D3DSGR_NO_CALIBRATION, &custom);
    memset(&ramp, 0, sizeof(ramp));
    dev->GetGammaRamp(&ramp);
    CHECK(ramp.red[10] == 245 && ramp.green[10] == 10 && ramp.blue[200] == 1234);

    dev->SetGammaRamp(D3DSGR_NO_CALIBRATION, NULL); // null-safe, no change
    dev->GetGammaRamp(NULL);                        // null-safe, no crash
    memset(&ramp, 0, sizeof(ramp));
    dev->GetGammaRamp(&ramp);
    CHECK(ramp.red[10] == 245); // unaffected by the null Set

    CHECK(dev->ResourceManagerDiscardBytes(1024) == D3D_OK);
    CHECK(dev->ResourceManagerDiscardBytes(0) == D3D_OK);
}

int main()
{
    vr_gfx_desc gd = { RW, RH, 0 };
    D3DPRESENT_PARAMETERS pp;
    IDirect3DDevice8 *dev = NULL;
    D3DDISPLAYMODE mode;

    CHECK(vr_gfx_init(&gd) == VR_OK);
    IDirect3D8 *d3d = Direct3DCreate8(D3D_SDK_VERSION);
    CHECK(d3d != NULL);
    CHECK(d3d->GetAdapterDisplayMode(D3DADAPTER_DEFAULT, &mode) == D3D_OK);
    CHECK(d3d->CheckDeviceFormat(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, D3DFMT_DXT5) == D3D_OK);
    CHECK(d3d->CheckDeviceFormat(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, D3DFMT_P8) ==
          D3DERR_NOTAVAILABLE);
    test_adapter_info(d3d);
    test_device_type_checks(d3d);
    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = 32;
    pp.BackBufferHeight = 24;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D16;
    pp.Windowed = TRUE;
    CHECK(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, NULL, D3DCREATE_HARDWARE_VERTEXPROCESSING,
                            &pp, &dev) == D3D_OK);
    if (!dev)
        return 1;

    test_device_caps(d3d, dev);
    test_display_and_validate(dev);

    dev->BeginScene();
    test_state_and_transform(dev);
    test_clear_and_pretransformed(dev);
    test_texture(dev);
    test_indexed_buffers(dev);
    test_lighting(dev);
    test_blend_weight_fvf(dev);
    test_scaled_world_lighting(dev);
    test_texture_transform_2d(dev);
    test_texture_transform_projected(dev);
    test_texgen_camera_space(dev);
    test_surface_texture_level(dev);
    test_image_surface_and_copyrects(dev);
    test_add_dirty_rect(dev);
    test_update_texture(dev);
    test_state_block_record_and_apply(dev);
    test_state_block_capture(dev);
    test_state_block_create_types(dev);
    test_state_block_texture_lifetime(dev);
    test_state_block_errors(dev);
    test_vertex_declaration_shader(dev);
    test_vertex_declaration_errors(dev);
    test_vertex_shader_constants(dev);
    dev->EndScene();
    CHECK(dev->Present(NULL, NULL, NULL, NULL) == D3D_OK);

    test_cursor_gamma_resource_manager(dev);
    test_refcounts(dev);
    test_surface_refcounts(dev);
    CHECK(dev->Release() == 0);
    test_untextured_stages(d3d);
    test_default_material(d3d);
    test_device_outlived(d3d);
    test_backbuffer_and_depth_stencil(d3d);
    CHECK(d3d->Release() == 0);
    vr_gfx_shutdown();
    if (g_failures) {
        fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    printf("all d3d8 tests passed\n");
    return 0;
}
