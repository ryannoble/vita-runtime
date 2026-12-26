// Direct3D 8 fixed-function subset on top of vr_gfx. See d3dshim/README.md
// for what is and is not covered.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <map>
#include <new>
#include <unordered_map>
#include <utility>
#include <vector>

#include "vr_d3d8.h"

extern "C" {
#include "vr/vr_gfx.h"
#include "vr/vr_platform.h"
}

namespace {

const int kStages = 8;
const DWORD kMaxLights = 1024; /* D3D8 allows any index; cap to bound memory */
const int kMaxActiveLights = 8; /* matches D3DCAPS8::MaxActiveLights below */

const D3DDISPLAYMODE kAdapterModes[] = {
    { 960, 544, 60, D3DFMT_X8R8G8B8 },
    { 960, 544, 60, D3DFMT_R5G6B5 },
    { 640, 480, 60, D3DFMT_X8R8G8B8 },
    { 640, 480, 60, D3DFMT_R5G6B5 },
    { 800, 600, 60, D3DFMT_X8R8G8B8 },
    { 800, 600, 60, D3DFMT_R5G6B5 },
    { 1024, 768, 60, D3DFMT_X8R8G8B8 },
    { 1024, 768, 60, D3DFMT_R5G6B5 },
};
const UINT kAdapterModeCount = sizeof(kAdapterModes) / sizeof(kAdapterModes[0]);

void fill_device_caps(D3DCAPS8 *caps)
{
    memset(caps, 0, sizeof(*caps));
    caps->DeviceType = D3DDEVTYPE_HAL;
    caps->AdapterOrdinal = 0;

    caps->PresentationIntervals = D3DPRESENT_INTERVAL_DEFAULT | D3DPRESENT_INTERVAL_ONE |
                                  D3DPRESENT_INTERVAL_IMMEDIATE;

    // Vertex and pixel processing both run on the CPU in system memory;
    // there is no hardware T&L (D3DDEVCAPS_HWTRANSFORMANDLIGHT is not set).
    caps->DevCaps = D3DDEVCAPS_EXECUTESYSTEMMEMORY | D3DDEVCAPS_TLVERTEXSYSTEMMEMORY |
                    D3DDEVCAPS_TEXTUREVIDEOMEMORY | D3DDEVCAPS_DRAWPRIMTLVERTEX |
                    D3DDEVCAPS_DRAWPRIMITIVES2;

    caps->PrimitiveMiscCaps = D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW |
                              D3DPMISCCAPS_CULLCCW | D3DPMISCCAPS_COLORWRITEENABLE |
                              D3DPMISCCAPS_BLENDOP;
    caps->RasterCaps = D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_FOGTABLE | D3DPRASTERCAPS_ZBIAS;
    caps->ZCmpCaps = D3DPCMPCAPS_NEVER | D3DPCMPCAPS_LESS | D3DPCMPCAPS_EQUAL | D3DPCMPCAPS_LESSEQUAL |
                     D3DPCMPCAPS_GREATER | D3DPCMPCAPS_NOTEQUAL | D3DPCMPCAPS_GREATEREQUAL |
                     D3DPCMPCAPS_ALWAYS;
    caps->AlphaCmpCaps = caps->ZCmpCaps;
    caps->SrcBlendCaps = D3DPBLENDCAPS_ZERO | D3DPBLENDCAPS_ONE | D3DPBLENDCAPS_SRCCOLOR |
                         D3DPBLENDCAPS_INVSRCCOLOR | D3DPBLENDCAPS_SRCALPHA |
                         D3DPBLENDCAPS_INVSRCALPHA | D3DPBLENDCAPS_DESTALPHA |
                         D3DPBLENDCAPS_INVDESTALPHA | D3DPBLENDCAPS_DESTCOLOR |
                         D3DPBLENDCAPS_INVDESTCOLOR | D3DPBLENDCAPS_SRCALPHASAT |
                         D3DPBLENDCAPS_BOTHSRCALPHA | D3DPBLENDCAPS_BOTHINVSRCALPHA;
    caps->DestBlendCaps = D3DPBLENDCAPS_ZERO | D3DPBLENDCAPS_ONE | D3DPBLENDCAPS_SRCCOLOR |
                          D3DPBLENDCAPS_INVSRCCOLOR | D3DPBLENDCAPS_SRCALPHA |
                          D3DPBLENDCAPS_INVSRCALPHA | D3DPBLENDCAPS_DESTALPHA |
                          D3DPBLENDCAPS_INVDESTALPHA | D3DPBLENDCAPS_DESTCOLOR |
                          D3DPBLENDCAPS_INVDESTCOLOR | D3DPBLENDCAPS_SRCALPHASAT;

    caps->TextureCaps = D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA | D3DPTEXTURECAPS_MIPMAP;
    caps->TextureFilterCaps = D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR |
                              D3DPTFILTERCAPS_MIPFPOINT | D3DPTFILTERCAPS_MIPFLINEAR |
                              D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR;
    caps->TextureAddressCaps = D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_MIRROR |
                               D3DPTADDRESSCAPS_CLAMP | D3DPTADDRESSCAPS_INDEPENDENTUV;

    caps->MaxTextureWidth = 2048;
    caps->MaxTextureHeight = 2048;
    caps->MaxAnisotropy = 1;
    caps->MaxVertexW = 1.0e10f;
    caps->MaxPointSize = 1.0f;

    caps->StencilCaps = 0; /* stencil is not implemented */

    caps->FVFCaps = 2; /* two simultaneous texture coordinate sets are passed through */
    caps->TextureOpCaps = D3DTEXOPCAPS_DISABLE | D3DTEXOPCAPS_SELECTARG1 | D3DTEXOPCAPS_SELECTARG2 |
                          D3DTEXOPCAPS_MODULATE | D3DTEXOPCAPS_MODULATE2X |
                          D3DTEXOPCAPS_MODULATE4X | D3DTEXOPCAPS_ADD | D3DTEXOPCAPS_ADDSIGNED |
                          D3DTEXOPCAPS_ADDSIGNED2X | D3DTEXOPCAPS_SUBTRACT |
                          D3DTEXOPCAPS_ADDSMOOTH | D3DTEXOPCAPS_BLENDDIFFUSEALPHA |
                          D3DTEXOPCAPS_BLENDTEXTUREALPHA | D3DTEXOPCAPS_BLENDFACTORALPHA |
                          D3DTEXOPCAPS_BLENDCURRENTALPHA | D3DTEXOPCAPS_DOTPRODUCT3;
    caps->MaxTextureBlendStages = 2;
    caps->MaxSimultaneousTextures = 2;

    caps->VertexProcessingCaps = D3DVTXPCAPS_DIRECTIONALLIGHTS | D3DVTXPCAPS_POSITIONALLIGHTS |
                                 D3DVTXPCAPS_LOCALVIEWER | D3DVTXPCAPS_MATERIALSOURCE7;
    caps->MaxActiveLights = (DWORD)kMaxActiveLights;
    caps->MaxVertexBlendMatrices = 0; /* vertex blend weights are parsed but not applied */

    caps->MaxPrimitiveCount = 0xFFFFFu;
    caps->MaxVertexIndex = 0xFFFFFu;
    caps->MaxStreams = 1; /* stream 0 only */
    caps->MaxStreamStride = 0xFFFFu;

    caps->VertexShaderVersion = 0; /* no programmable vertex shaders */
    caps->PixelShaderVersion = 0;  /* no programmable pixel shaders */
    caps->MaxPixelShaderValue = 1.0f;
}

float dw2f(DWORD v)
{
    float f;
    memcpy(&f, &v, 4);
    return f;
}

DWORD f2dw(float f)
{
    DWORD v;
    memcpy(&v, &f, 4);
    return v;
}

void argb_to_rgba(D3DCOLOR c, float out[4])
{
    out[0] = ((c >> 16) & 0xff) / 255.0f;
    out[1] = ((c >> 8) & 0xff) / 255.0f;
    out[2] = (c & 0xff) / 255.0f;
    out[3] = ((c >> 24) & 0xff) / 255.0f;
}

void warn_once(bool &flag, const char *what)
{
    if (!flag) {
        vr_log(VR_LOG_WARN, "d3d8 shim: %s is not supported", what);
        flag = true;
    }
}

void identity(D3DMATRIX *m)
{
    memset(m, 0, sizeof(*m));
    m->_11 = m->_22 = m->_33 = m->_44 = 1.0f;
}

D3DGAMMARAMP identity_gamma_ramp()
{
    D3DGAMMARAMP r;
    for (int i = 0; i < 256; i++)
        r.red[i] = r.green[i] = r.blue[i] = (WORD)(i * 257);
    return r;
}

void multiply(const D3DMATRIX &a, const D3DMATRIX &b, D3DMATRIX *out)
{
    D3DMATRIX r;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] +
                        a.m[i][3] * b.m[3][j];
    *out = r;
}

bool map_format(D3DFORMAT f, vr_format *out)
{
    switch (f) {
    case D3DFMT_A8R8G8B8: *out = VR_FMT_BGRA8; return true;
    case D3DFMT_X8R8G8B8: *out = VR_FMT_BGRX8; return true;
    case D3DFMT_R5G6B5: *out = VR_FMT_R5G6B5; return true;
    case D3DFMT_A1R5G5B5: *out = VR_FMT_A1R5G5B5; return true;
    case D3DFMT_X1R5G5B5: *out = VR_FMT_X1R5G5B5; return true;
    case D3DFMT_A4R4G4B4: *out = VR_FMT_A4R4G4B4; return true;
    case D3DFMT_L8: *out = VR_FMT_L8; return true;
    case D3DFMT_A8: *out = VR_FMT_A8; return true;
    case D3DFMT_A8L8: *out = VR_FMT_A8L8; return true;
    case D3DFMT_DXT1: *out = VR_FMT_DXT1; return true;
    case D3DFMT_DXT2: /* premultiplied variants decode the same way */
    case D3DFMT_DXT3: *out = VR_FMT_DXT3; return true;
    case D3DFMT_DXT4:
    case D3DFMT_DXT5: *out = VR_FMT_DXT5; return true;
    default: return false;
    }
}

class Device;
void device_ref(Device *dev, bool add); /* AddRef/Release; defined after Device */

// ---- Resources -----------------------------------------------------------------------

template <class Base>
class Resource : public Base {
public:
    // Reference counting follows Direct3D 8: every public reference to a
    // resource keeps one reference on its device, so the device lives until
    // its last resource is released. Device bindings (SetTexture and so on)
    // are counted separately in binds_ and do not change the public count; a
    // resource released while bound is freed when it is unbound.
    explicit Resource(Device *dev) : refs_(1), device_(dev) { device_ref(dev, true); }
    HRESULT QueryInterface(REFIID, void **ppv) override
    {
        if (ppv)
            *ppv = nullptr;
        return E_NOINTERFACE;
    }
    unsigned long AddRef() override
    {
        if (refs_++ == 0)
            device_ref(device_, true); /* revived through a device binding */
        return refs_;
    }
    unsigned long Release() override
    {
        if (!refs_)
            return 0;
        unsigned long r = --refs_;
        if (!r) {
            // Dropping the device reference may destroy the device, which
            // unbinds this resource; hold a temporary binding meanwhile.
            binds_++;
            device_ref(device_, false);
            unbind();
        }
        return r;
    }
    void bind() { binds_++; }
    void unbind()
    {
        if (--binds_ == 0 && refs_ == 0)
            delete this;
    }
    HRESULT GetDevice(IDirect3DDevice8 **ppDevice) override;
    DWORD SetPriority(DWORD p) override
    {
        DWORD old = priority_;
        priority_ = p;
        return old;
    }
    DWORD GetPriority() override { return priority_; }
    void PreLoad() override {}

protected:
    unsigned long refs_;
    unsigned long binds_ = 0;
    Device *device_;
    DWORD priority_ = 0;
};

class Texture final : public Resource<IDirect3DTexture8> {
public:
    Texture(Device *dev) : Resource(dev) {}
    ~Texture() override { vr_texture_destroy(tex_); }

    HRESULT init(UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool)
    {
        vr_texture_desc d;
        if (!map_format(fmt, &vfmt_) || (usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)))
            return D3DERR_INVALIDCALL;
        d.width = (int)w;
        d.height = (int)h;
        d.levels = (int)levels;
        d.format = vfmt_;
        if (vr_texture_create(&d, &tex_) != VR_OK)
            return D3DERR_INVALIDCALL;
        width_ = w;
        height_ = h;
        format_ = fmt;
        usage_ = usage;
        pool_ = pool;
        UINT full = 1;
        for (UINT x = w, y = h; x > 1 || y > 1; x = x > 1 ? x / 2 : 1, y = y > 1 ? y / 2 : 1)
            full++;
        levels_ = levels ? levels : full;
        shadow_.resize(levels_);
        return D3D_OK;
    }

    D3DRESOURCETYPE GetType() override { return D3DRTYPE_TEXTURE; }
    DWORD SetLOD(DWORD) override { return 0; }
    DWORD GetLOD() override { return 0; }
    DWORD GetLevelCount() override { return levels_; }

    HRESULT GetLevelDesc(UINT level, D3DSURFACE_DESC *d) override
    {
        if (!d || level >= levels_)
            return D3DERR_INVALIDCALL;
        d->Format = format_;
        d->Type = D3DRTYPE_SURFACE;
        d->Usage = usage_;
        d->Pool = pool_;
        d->Width = dim(width_, level);
        d->Height = dim(height_, level);
        d->Size = (UINT)vr_format_level_bytes(vfmt_, (int)d->Width, (int)d->Height);
        d->MultiSampleType = D3DMULTISAMPLE_NONE;
        return D3D_OK;
    }

    HRESULT LockRect(UINT level, D3DLOCKED_RECT *lr, const RECT *rect, DWORD) override
    {
        if (!lr || level >= levels_)
            return D3DERR_INVALIDCALL;
        int w = (int)dim(width_, level), h = (int)dim(height_, level);
        size_t pitch = vr_format_row_bytes(vfmt_, w);
        uint8_t *p = level_data(level);
        if (rect) {
            if (rect->left < 0 || rect->top < 0 || rect->right > w || rect->bottom > h)
                return D3DERR_INVALIDCALL;
            if (vr_format_is_compressed(vfmt_)) {
                if ((rect->left & 3) || (rect->top & 3))
                    return D3DERR_INVALIDCALL;
                p += (size_t)(rect->top / 4) * pitch + vr_format_row_bytes(vfmt_, rect->left);
            } else {
                p += (size_t)rect->top * pitch + vr_format_row_bytes(vfmt_, (int)rect->left);
            }
        }
        lr->Pitch = (INT)pitch;
        lr->pBits = p;
        return D3D_OK;
    }

    HRESULT UnlockRect(UINT level) override
    {
        if (level >= levels_ || shadow_[level].empty())
            return D3DERR_INVALIDCALL;
        return vr_texture_update(tex_, (int)level, shadow_[level].data()) == VR_OK
                   ? D3D_OK : D3DERR_INVALIDCALL;
    }

    HRESULT GetSurfaceLevel(UINT Level, IDirect3DSurface8 **ppSurfaceLevel) override;

    HRESULT AddDirtyRect(const RECT *pDirtyRect) override
    {
        // UnlockRect already uploaded the modified level, so there is nothing
        // left to do; just validate the rectangle, as Direct3D 8 does.
        if (!pDirtyRect)
            return D3D_OK;
        if (pDirtyRect->left < 0 || pDirtyRect->top < 0 || pDirtyRect->left > pDirtyRect->right ||
            pDirtyRect->top > pDirtyRect->bottom || pDirtyRect->right > (LONG)width_ ||
            pDirtyRect->bottom > (LONG)height_)
            return D3DERR_INVALIDCALL;
        return D3D_OK;
    }

    vr_texture *handle() const { return tex_; }

    // Internal accessors used by surfaces (TextureLevelSurface, CopyRects)
    // and by Device::UpdateTexture.
    vr_format format() const { return vfmt_; }
    D3DPOOL pool() const { return pool_; }
    Device *owner() const { return device_; }
    UINT level_width(UINT level) const { return dim(width_, level); }
    UINT level_height(UINT level) const { return dim(height_, level); }
    // Ensures the level's shadow buffer is allocated and returns it; this is
    // the same buffer LockRect/UnlockRect operate on, so writes made here
    // (e.g. by CopyRects) are visible to a later LockRect and are pushed to
    // vr_texture by level_upload.
    uint8_t *level_data(UINT level)
    {
        std::vector<uint8_t> &s = shadow_[level];
        if (s.empty())
            s.resize(vr_format_level_bytes(vfmt_, (int)dim(width_, level), (int)dim(height_, level)));
        return s.data();
    }
    void level_upload(UINT level) { vr_texture_update(tex_, (int)level, shadow_[level].data()); }

private:
    static UINT dim(UINT v, UINT level)
    {
        v >>= level;
        return v ? v : 1;
    }

    vr_texture *tex_ = nullptr;
    vr_format vfmt_ = VR_FMT_RGBA8;
    UINT width_ = 0, height_ = 0, levels_ = 0;
    D3DFORMAT format_ = D3DFMT_UNKNOWN;
    DWORD usage_ = 0;
    D3DPOOL pool_ = D3DPOOL_DEFAULT;
    std::vector<std::vector<uint8_t>> shadow_;
};

// ---- Surfaces --------------------------------------------------------------------------

// Surfaces are not resources (IDirect3DSurface8 derives directly from
// IUnknown in Direct3D 8), so they get their own small refcount base rather
// than Resource<Base>, which assumes an IDirect3DResource8-shaped interface.
class SurfaceImpl : public IDirect3DSurface8 {
public:
    SurfaceImpl() : refs_(1) {}
    HRESULT QueryInterface(REFIID, void **ppv) override
    {
        if (ppv)
            *ppv = nullptr;
        return E_NOINTERFACE;
    }
    unsigned long AddRef() override { return ++refs_; }
    unsigned long Release() override
    {
        unsigned long r = --refs_;
        if (!r)
            delete this;
        return r;
    }

    // Internal: exposes the CPU-side pixel buffer backing this surface, for
    // CopyRects. Returns false for surfaces with no CPU storage (the
    // back-buffer and depth-stencil descriptors returned by GetBackBuffer,
    // GetRenderTarget and GetDepthStencilSurface).
    virtual bool cpu_info(vr_format *fmt, UINT *w, UINT *h, uint8_t **data, size_t *pitch) = 0;
    // Pushes a CPU-side modification made by CopyRects to the GPU texture.
    // A no-op unless overridden (texture-level surfaces only).
    virtual void cpu_commit() {}

protected:
    unsigned long refs_;
};

// Returned by Texture::GetSurfaceLevel: a view onto one mip level that
// delegates to its owning texture, which it keeps alive.
class TextureLevelSurface final : public SurfaceImpl {
public:
    TextureLevelSurface(Texture *owner, UINT level) : owner_(owner), level_(level) { owner_->AddRef(); }
    ~TextureLevelSurface() override { owner_->Release(); }

    HRESULT GetDevice(IDirect3DDevice8 **ppDevice) override { return owner_->GetDevice(ppDevice); }
    HRESULT GetDesc(D3DSURFACE_DESC *pDesc) override { return owner_->GetLevelDesc(level_, pDesc); }
    HRESULT LockRect(D3DLOCKED_RECT *pLockedRect, const RECT *pRect, DWORD Flags) override
    {
        return owner_->LockRect(level_, pLockedRect, pRect, Flags);
    }
    HRESULT UnlockRect() override { return owner_->UnlockRect(level_); }

    bool cpu_info(vr_format *fmt, UINT *w, UINT *h, uint8_t **data, size_t *pitch) override
    {
        *fmt = owner_->format();
        *w = owner_->level_width(level_);
        *h = owner_->level_height(level_);
        *data = owner_->level_data(level_);
        *pitch = vr_format_row_bytes(*fmt, (int)*w);
        return true;
    }
    void cpu_commit() override { owner_->level_upload(level_); }

private:
    Texture *owner_;
    UINT level_;
};

HRESULT Texture::GetSurfaceLevel(UINT Level, IDirect3DSurface8 **ppSurfaceLevel)
{
    if (!ppSurfaceLevel || Level >= levels_)
        return D3DERR_INVALIDCALL;
    TextureLevelSurface *s = new (std::nothrow) TextureLevelSurface(this, Level);
    if (!s)
        return E_OUTOFMEMORY;
    *ppSurfaceLevel = s;
    return D3D_OK;
}

// Vertex and index buffers keep a CPU copy: Lock hands it out, Unlock
// uploads the locked range, and CPU lighting reads it.
template <class Base, D3DRESOURCETYPE kType>
class Buffer : public Resource<Base> {
public:
    Buffer(Device *dev) : Resource<Base>(dev) {}
    ~Buffer() override { vr_buffer_destroy(buf_); }

    HRESULT init(UINT length, DWORD usage, DWORD fvf_or_format, D3DPOOL pool)
    {
        if (!length)
            return D3DERR_INVALIDCALL;
        data_.assign(length, 0);
        if (vr_buffer_create(kType == D3DRTYPE_INDEXBUFFER ? VR_BUFFER_INDEX : VR_BUFFER_VERTEX,
                             length, nullptr, &buf_) != VR_OK)
            return D3DERR_OUTOFVIDEOMEMORY;
        usage_ = usage;
        extra_ = fvf_or_format;
        pool_ = pool;
        return D3D_OK;
    }

    D3DRESOURCETYPE GetType() override { return kType; }

    HRESULT Lock(UINT offset, UINT size, BYTE **out, DWORD flags) override
    {
        if (!out || offset > data_.size())
            return D3DERR_INVALIDCALL;
        if (!size)
            size = (UINT)data_.size() - offset;
        if (size > data_.size() - offset)
            return D3DERR_INVALIDCALL;
        *out = data_.data() + offset;
        if (!(flags & D3DLOCK_READONLY)) {
            lo_ = lo_ < offset ? lo_ : offset;
            hi_ = hi_ > offset + size ? hi_ : offset + size;
        }
        return D3D_OK;
    }

    HRESULT Unlock() override
    {
        if (hi_ > lo_)
            vr_buffer_update(buf_, lo_, data_.data() + lo_, hi_ - lo_);
        lo_ = (UINT)-1;
        hi_ = 0;
        return D3D_OK;
    }

    void fill_desc(D3DFORMAT fmt, D3DVERTEXBUFFER_DESC *d) const
    {
        d->Format = fmt;
        d->Type = kType;
        d->Usage = usage_;
        d->Pool = pool_;
        d->Size = (UINT)data_.size();
        d->FVF = extra_;
    }

    const uint8_t *data() const { return data_.data(); }
    size_t size() const { return data_.size(); }
    vr_buffer *handle() const { return buf_; }
    DWORD extra() const { return extra_; }

private:
    std::vector<uint8_t> data_;
    vr_buffer *buf_ = nullptr;
    DWORD usage_ = 0, extra_ = 0;
    D3DPOOL pool_ = D3DPOOL_DEFAULT;
    UINT lo_ = (UINT)-1, hi_ = 0;
};

class VertexBuffer final : public Buffer<IDirect3DVertexBuffer8, D3DRTYPE_VERTEXBUFFER> {
public:
    explicit VertexBuffer(Device *dev) : Buffer(dev) {}
    HRESULT GetDesc(D3DVERTEXBUFFER_DESC *d) override
    {
        if (!d)
            return D3DERR_INVALIDCALL;
        fill_desc(D3DFMT_VERTEXDATA, d);
        return D3D_OK;
    }
};

class IndexBuffer final : public Buffer<IDirect3DIndexBuffer8, D3DRTYPE_INDEXBUFFER> {
public:
    explicit IndexBuffer(Device *dev) : Buffer(dev) {}
    HRESULT GetDesc(D3DINDEXBUFFER_DESC *d) override
    {
        if (!d)
            return D3DERR_INVALIDCALL;
        D3DVERTEXBUFFER_DESC v;
        fill_desc((D3DFORMAT)extra(), &v);
        d->Format = v.Format;
        d->Type = v.Type;
        d->Usage = v.Usage;
        d->Pool = v.Pool;
        d->Size = v.Size;
        return D3D_OK;
    }
};

// CPU-backed D3DPOOL_SYSTEMMEM surface returned by Device::CreateImageSurface.
// GetDevice AddRefs the device, which needs Device to be complete, so it is
// defined out of line below (alongside Resource<Base>::GetDevice).
class ImageSurface final : public SurfaceImpl {
public:
    explicit ImageSurface(Device *dev) : device_(dev) { device_ref(dev, true); }
    ~ImageSurface() override { device_ref(device_, false); }

    void init(UINT w, UINT h, D3DFORMAT fmt, vr_format vfmt)
    {
        width_ = w;
        height_ = h;
        format_ = fmt;
        vfmt_ = vfmt;
        data_.assign(vr_format_level_bytes(vfmt_, (int)w, (int)h), 0);
    }

    HRESULT GetDevice(IDirect3DDevice8 **ppDevice) override;

    HRESULT GetDesc(D3DSURFACE_DESC *d) override
    {
        if (!d)
            return D3DERR_INVALIDCALL;
        d->Format = format_;
        d->Type = D3DRTYPE_SURFACE;
        d->Usage = 0;
        d->Pool = D3DPOOL_SYSTEMMEM;
        d->Size = (UINT)data_.size();
        d->MultiSampleType = D3DMULTISAMPLE_NONE;
        d->Width = width_;
        d->Height = height_;
        return D3D_OK;
    }

    HRESULT LockRect(D3DLOCKED_RECT *lr, const RECT *rect, DWORD) override
    {
        if (!lr)
            return D3DERR_INVALIDCALL;
        size_t pitch = vr_format_row_bytes(vfmt_, (int)width_);
        uint8_t *p = data_.data();
        if (rect) {
            if (rect->left < 0 || rect->top < 0 || rect->right > (LONG)width_ ||
                rect->bottom > (LONG)height_)
                return D3DERR_INVALIDCALL;
            if (vr_format_is_compressed(vfmt_)) {
                if ((rect->left & 3) || (rect->top & 3))
                    return D3DERR_INVALIDCALL;
                p += (size_t)(rect->top / 4) * pitch + vr_format_row_bytes(vfmt_, rect->left);
            } else {
                p += (size_t)rect->top * pitch + vr_format_row_bytes(vfmt_, (int)rect->left);
            }
        }
        lr->Pitch = (INT)pitch;
        lr->pBits = p;
        return D3D_OK;
    }
    HRESULT UnlockRect() override { return D3D_OK; }

    bool cpu_info(vr_format *fmt, UINT *w, UINT *h, uint8_t **data, size_t *pitch) override
    {
        *fmt = vfmt_;
        *w = width_;
        *h = height_;
        *data = data_.data();
        *pitch = vr_format_row_bytes(vfmt_, (int)width_);
        return true;
    }

private:
    Device *device_;
    D3DFORMAT format_ = D3DFMT_UNKNOWN;
    vr_format vfmt_ = VR_FMT_RGBA8;
    UINT width_ = 0, height_ = 0;
    std::vector<uint8_t> data_;
};

// Descriptor-only surface returned by GetBackBuffer, GetRenderTarget and
// GetDepthStencilSurface: there is no real render target or depth buffer to
// read back in this shim, so it reports a D3DSURFACE_DESC but is not
// lockable.
class DescriptorSurface final : public SurfaceImpl {
public:
    DescriptorSurface(Device *dev, D3DFORMAT fmt, DWORD usage, UINT w, UINT h)
        : device_(dev), format_(fmt), usage_(usage), width_(w), height_(h)
    {
        device_ref(dev, true);
    }
    ~DescriptorSurface() override { device_ref(device_, false); }

    HRESULT GetDevice(IDirect3DDevice8 **ppDevice) override;

    HRESULT GetDesc(D3DSURFACE_DESC *d) override
    {
        if (!d)
            return D3DERR_INVALIDCALL;
        vr_format vfmt;
        d->Format = format_;
        d->Type = D3DRTYPE_SURFACE;
        d->Usage = usage_;
        d->Pool = D3DPOOL_DEFAULT;
        d->Size = map_format(format_, &vfmt) ? (UINT)vr_format_level_bytes(vfmt, (int)width_, (int)height_)
                                             : width_ * height_ * 4u;
        d->MultiSampleType = D3DMULTISAMPLE_NONE;
        d->Width = width_;
        d->Height = height_;
        return D3D_OK;
    }
    HRESULT LockRect(D3DLOCKED_RECT *, const RECT *, DWORD) override { return D3DERR_INVALIDCALL; }
    HRESULT UnlockRect() override { return D3DERR_INVALIDCALL; }

    bool cpu_info(vr_format *, UINT *, UINT *, uint8_t **, size_t *) override { return false; }

private:
    Device *device_;
    D3DFORMAT format_;
    DWORD usage_;
    UINT width_, height_;
};

// Copies one rectangle for CopyRects. sdata/ddata point at the start of the
// source/destination surfaces' pixel buffers (not already offset into rect),
// whose dimensions are sw/sh and dw/dh with row pitches spitch/dpitch.
HRESULT copy_rect(vr_format fmt, const uint8_t *sdata, size_t spitch, UINT sw, UINT sh, uint8_t *ddata,
                  size_t dpitch, UINT dw, UINT dh, const RECT &r, const POINT &p)
{
    LONG rw = r.right - r.left, rh = r.bottom - r.top;
    if (rw <= 0 || rh <= 0 || r.left < 0 || r.top < 0 || r.right > (LONG)sw || r.bottom > (LONG)sh)
        return D3DERR_INVALIDCALL;
    if (p.x < 0 || p.y < 0 || p.x + rw > (LONG)dw || p.y + rh > (LONG)dh)
        return D3DERR_INVALIDCALL;

    if (vr_format_is_compressed(fmt)) {
        if ((r.left & 3) || (r.top & 3) || (rw & 3) || (rh & 3) || (p.x & 3) || (p.y & 3))
            return D3DERR_INVALIDCALL;
        size_t block = fmt == VR_FMT_DXT1 ? 8 : 16;
        size_t row_bytes = (size_t)(rw / 4) * block;
        size_t soff = (size_t)(r.top / 4) * spitch + (size_t)(r.left / 4) * block;
        size_t doff = (size_t)(p.y / 4) * dpitch + (size_t)(p.x / 4) * block;
        int rows = rh / 4;
        const uint8_t *s = sdata + soff;
        uint8_t *d = ddata + doff;
        bool backward = sdata == ddata && doff > soff;
        for (int i = 0; i < rows; i++) {
            int row = backward ? rows - 1 - i : i;
            memmove(d + (size_t)row * dpitch, s + (size_t)row * spitch, row_bytes);
        }
    } else {
        size_t row_bytes = vr_format_row_bytes(fmt, (int)rw);
        size_t soff = (size_t)r.top * spitch + vr_format_row_bytes(fmt, r.left);
        size_t doff = (size_t)p.y * dpitch + vr_format_row_bytes(fmt, p.x);
        const uint8_t *s = sdata + soff;
        uint8_t *d = ddata + doff;
        bool backward = sdata == ddata && doff > soff;
        for (LONG i = 0; i < rh; i++) {
            LONG row = backward ? rh - 1 - i : i;
            memmove(d + (size_t)row * dpitch, s + (size_t)row * spitch, row_bytes);
        }
    }
    return D3D_OK;
}

// ---- FVF decoding --------------------------------------------------------------------

struct FvfInfo {
    bool     rhw = false, has_normal = false, has_diffuse = false, has_specular = false;
    uint32_t pos = 0, normal = 0, diffuse = 0, specular = 0, stride = 0;
    int      tex_count = 0;
    uint32_t tex[8] = {};
    int      tex_size[8] = {};
};

bool decode_fvf(DWORD fvf, FvfInfo *f)
{
    DWORD pos = fvf & D3DFVF_POSITION_MASK;
    uint32_t off = 0;

    *f = FvfInfo();
    if (pos == D3DFVF_XYZRHW) {
        f->rhw = true;
        off = 16;
    } else if (pos == D3DFVF_XYZ) {
        off = 12;
    } else if (pos >= D3DFVF_XYZB1 && pos <= D3DFVF_XYZB5) {
        off = 12 + 4 * ((pos - D3DFVF_XYZRHW) / 2); /* 1..5 blend weights, skipped */
    } else {
        return false;
    }
    if (fvf & D3DFVF_NORMAL) {
        f->has_normal = true;
        f->normal = off;
        off += 12;
    }
    if (fvf & D3DFVF_PSIZE)
        off += 4;
    if (fvf & D3DFVF_DIFFUSE) {
        f->has_diffuse = true;
        f->diffuse = off;
        off += 4;
    }
    if (fvf & D3DFVF_SPECULAR) {
        f->has_specular = true;
        f->specular = off;
        off += 4;
    }
    f->tex_count = (int)((fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT);
    if (f->tex_count > 8)
        return false;
    for (int i = 0; i < f->tex_count; i++) {
        static const int sizes[4] = { 2, 3, 4, 1 };
        f->tex_size[i] = sizes[(fvf >> (16 + 2 * i)) & 3];
        f->tex[i] = off;
        off += 4 * (uint32_t)f->tex_size[i];
    }
    f->stride = off;
    return true;
}

// Decodes a stream-0, declaration-only vertex format (see CreateVertexShader
// in d3dshim/README.md) into an FVF code. Returns D3DERR_INVALIDCALL for a
// non-zero stream, D3DVSD_TOKEN_EXT (which implies bytecode), a missing
// D3DVSD_END(), or any register/type combination this shim does not support.
HRESULT decode_vertex_declaration(const DWORD *decl, DWORD *out_fvf)
{
    const size_t kMaxTokens = 4096; // bound the scan; a missing D3DVSD_END() is a caller bug
    DWORD fvf = 0;
    int tex_count = 0;
    bool seen_tex[8] = {};
    bool ended = false;

    for (size_t i = 0; i < kMaxTokens; i++) {
        DWORD tok = decl[i];
        if (tok == D3DVSD_END()) {
            ended = true;
            break;
        }
        DWORD type = (tok & D3DVSD_TOKENTYPEMASK) >> D3DVSD_TOKENTYPESHIFT;
        switch (type) {
        case D3DVSD_TOKEN_STREAM:
            if ((tok & D3DVSD_STREAMNUMBERMASK) != 0)
                return D3DERR_INVALIDCALL; // only stream 0 is supported
            break;
        case D3DVSD_TOKEN_STREAMDATA: {
            DWORD reg = tok & D3DVSD_VERTEXREGMASK;
            DWORD dtype = (tok & D3DVSD_DATATYPEMASK) >> D3DVSD_DATATYPESHIFT;
            switch (reg) {
            case D3DVSDE_POSITION:
                if (dtype == D3DVSDT_FLOAT3)
                    fvf = (fvf & ~(DWORD)D3DFVF_POSITION_MASK) | D3DFVF_XYZ;
                else if (dtype == D3DVSDT_FLOAT4)
                    fvf = (fvf & ~(DWORD)D3DFVF_POSITION_MASK) | D3DFVF_XYZRHW;
                else
                    return D3DERR_INVALIDCALL;
                break;
            case D3DVSDE_BLENDWEIGHT: {
                static const DWORD kBlend[4] = { D3DFVF_XYZB1, D3DFVF_XYZB2, D3DFVF_XYZB3,
                                                 D3DFVF_XYZB4 };
                if (dtype > D3DVSDT_FLOAT4)
                    return D3DERR_INVALIDCALL;
                fvf = (fvf & ~(DWORD)D3DFVF_POSITION_MASK) | kBlend[dtype];
                break;
            }
            case D3DVSDE_NORMAL:
                if (dtype != D3DVSDT_FLOAT3)
                    return D3DERR_INVALIDCALL;
                fvf |= D3DFVF_NORMAL;
                break;
            case D3DVSDE_PSIZE:
                if (dtype != D3DVSDT_FLOAT1)
                    return D3DERR_INVALIDCALL;
                fvf |= D3DFVF_PSIZE;
                break;
            case D3DVSDE_DIFFUSE:
                if (dtype != D3DVSDT_D3DCOLOR)
                    return D3DERR_INVALIDCALL;
                fvf |= D3DFVF_DIFFUSE;
                break;
            case D3DVSDE_SPECULAR:
                if (dtype != D3DVSDT_D3DCOLOR)
                    return D3DERR_INVALIDCALL;
                fvf |= D3DFVF_SPECULAR;
                break;
            default:
                if (reg >= D3DVSDE_TEXCOORD0 && reg <= D3DVSDE_TEXCOORD7) {
                    int idx = (int)(reg - D3DVSDE_TEXCOORD0);
                    DWORD fmt;
                    switch (dtype) {
                    case D3DVSDT_FLOAT1: fmt = D3DFVF_TEXTUREFORMAT1; break;
                    case D3DVSDT_FLOAT2: fmt = D3DFVF_TEXTUREFORMAT2; break;
                    case D3DVSDT_FLOAT3: fmt = D3DFVF_TEXTUREFORMAT3; break;
                    case D3DVSDT_FLOAT4: fmt = D3DFVF_TEXTUREFORMAT4; break;
                    default: return D3DERR_INVALIDCALL;
                    }
                    if (!seen_tex[idx]) {
                        seen_tex[idx] = true;
                        tex_count++;
                    }
                    fvf |= fmt << (idx * 2 + 16);
                } else {
                    return D3DERR_INVALIDCALL;
                }
            }
            break;
        }
        case D3DVSD_TOKEN_SKIP:
            break; // affects only the destination vertex layout, not the FVF
        case D3DVSD_TOKEN_CONSTMEM:
            // Count float4 constants are embedded inline in the token stream.
            i += (size_t)((tok & D3DVSD_CONSTCOUNTMASK) >> D3DVSD_CONSTCOUNTSHIFT) * 4;
            break;
        default:
            return D3DERR_INVALIDCALL; // D3DVSD_TOKEN_EXT and anything else need bytecode
        }
    }
    if (!ended)
        return D3DERR_INVALIDCALL;
    for (int t = 0; t < tex_count; t++)
        if (!seen_tex[t])
            return D3DERR_INVALIDCALL; // texcoord sets must be contiguous from 0
    if (!(fvf & D3DFVF_POSITION_MASK))
        return D3DERR_INVALIDCALL; // POSITION is required
    fvf |= ((DWORD)tex_count << D3DFVF_TEXCOUNT_SHIFT) & D3DFVF_TEXCOUNT_MASK;
    FvfInfo check;
    if (!decode_fvf(fvf, &check))
        return D3DERR_INVALIDCALL;
    *out_fvf = fvf;
    return D3D_OK;
}

vr_attr_type float_type(int n)
{
    return n == 1 ? VR_ATTR_FLOAT1 : n == 2 ? VR_ATTR_FLOAT2 : n == 3 ? VR_ATTR_FLOAT3 : VR_ATTR_FLOAT4;
}

// ---- Device --------------------------------------------------------------------------

struct Light {
    D3DLIGHT8 desc;
    bool      enabled;
};

// Vertex produced by CPU lighting.
struct LitVertex {
    float   x, y, z;
    uint8_t c0[4], c1[4]; /* RGBA */
    float   t0[2], t1[2];
};

// Vertex produced by CPU texture coordinate generation/transform when
// lighting is off (so colors pass through unchanged). w holds rhw for
// pretransformed (XYZRHW) vertices and is unused otherwise.
struct TexCpuVertex {
    float   x, y, z, w;
    uint8_t c0[4], c1[4]; /* BGRA, as stored in the application's vertex */
    float   t0[2], t1[2];
};

class Texture;
class VertexBuffer;
class IndexBuffer;

// ---- State blocks ---------------------------------------------------------------------
//
// A state block records a subset of device state, either explicitly (the
// slots touched between BeginStateBlock/EndStateBlock) or by snapshotting
// CreateStateBlock's chosen subset of live state. Every "has_*"/presence
// marker (a bool flag, or simply being present as a key in a map) says
// whether that slot is part of the block; ApplyStateBlock/CaptureStateBlock
// only ever touch slots that are part of the block. Bound resources
// (textures, the stream 0 vertex buffer, the index buffer) are bind()ed for
// as long as the block holds them, independently of the device's own live
// binding, and are unbind()ed by DeleteStateBlock or ~Device.
struct StateBlockData {
    std::unordered_map<DWORD, DWORD>                rs;   // D3DRENDERSTATETYPE -> value
    std::map<std::pair<DWORD, DWORD>, DWORD>         tss;  // (stage, type) -> value
    std::unordered_map<DWORD, D3DMATRIX>             transforms; // D3DTRANSFORMSTATETYPE -> matrix
    std::unordered_map<DWORD, D3DLIGHT8>             lights;       // index -> light
    std::unordered_map<DWORD, bool>                  light_enable; // index -> enabled

    bool         has_viewport = false;
    D3DVIEWPORT8 viewport = {};
    bool         has_material = false;
    D3DMATERIAL8 material = {};
    bool         has_vertex_shader = false;
    DWORD        vertex_shader = 0;
    bool         has_pixel_shader = false;
    DWORD        pixel_shader = 0;

    bool    has_texture[kStages] = {};
    Texture *textures[kStages] = {};

    bool          has_stream0 = false;
    VertexBuffer *stream0 = nullptr;
    UINT          stream0_stride = 0;

    bool         has_indices = false;
    IndexBuffer *indices = nullptr;
    UINT         base_vertex_index = 0;
};

// Render states captured by D3DSBT_PIXELSTATE: everything affecting the
// fragment/blend stage. See d3dshim/README.md for the full partition.
const D3DRENDERSTATETYPE kPixelRenderStates[] = {
    D3DRS_ZENABLE, D3DRS_FILLMODE, D3DRS_SHADEMODE, D3DRS_ZWRITEENABLE, D3DRS_ALPHATESTENABLE,
    D3DRS_LASTPIXEL, D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_CULLMODE, D3DRS_ZFUNC, D3DRS_ZBIAS,
    D3DRS_ALPHAREF, D3DRS_ALPHAFUNC, D3DRS_DITHERENABLE, D3DRS_ALPHABLENDENABLE, D3DRS_FOGENABLE,
    D3DRS_SPECULARENABLE, D3DRS_FOGCOLOR, D3DRS_FOGTABLEMODE, D3DRS_FOGSTART, D3DRS_FOGEND,
    D3DRS_FOGDENSITY, D3DRS_STENCILENABLE, D3DRS_STENCILFAIL, D3DRS_STENCILZFAIL, D3DRS_STENCILPASS,
    D3DRS_STENCILFUNC, D3DRS_STENCILREF, D3DRS_STENCILMASK, D3DRS_STENCILWRITEMASK,
    D3DRS_TEXTUREFACTOR, D3DRS_WRAP0, D3DRS_WRAP1, D3DRS_WRAP2, D3DRS_WRAP3, D3DRS_WRAP4,
    D3DRS_WRAP5, D3DRS_WRAP6, D3DRS_WRAP7, D3DRS_COLORWRITEENABLE, D3DRS_BLENDOP,
};

// Render states captured by D3DSBT_VERTEXSTATE: everything affecting the
// vertex pipeline (transforms, lighting, material sourcing, point/vertex
// blending). See d3dshim/README.md for the full partition.
const D3DRENDERSTATETYPE kVertexRenderStates[] = {
    D3DRS_LIGHTING, D3DRS_COLORVERTEX, D3DRS_LOCALVIEWER, D3DRS_NORMALIZENORMALS,
    D3DRS_DIFFUSEMATERIALSOURCE, D3DRS_SPECULARMATERIALSOURCE, D3DRS_AMBIENTMATERIALSOURCE,
    D3DRS_EMISSIVEMATERIALSOURCE, D3DRS_CLIPPING, D3DRS_CLIPPLANEENABLE, D3DRS_AMBIENT,
    D3DRS_FOGVERTEXMODE, D3DRS_RANGEFOGENABLE, D3DRS_VERTEXBLEND, D3DRS_SOFTWAREVERTEXPROCESSING,
    D3DRS_INDEXEDVERTEXBLENDENABLE, D3DRS_POINTSIZE, D3DRS_POINTSIZE_MIN, D3DRS_POINTSIZE_MAX,
    D3DRS_POINTSCALEENABLE, D3DRS_POINTSCALE_A, D3DRS_POINTSCALE_B, D3DRS_POINTSCALE_C,
    D3DRS_POINTSPRITEENABLE, D3DRS_MULTISAMPLEANTIALIAS, D3DRS_MULTISAMPLEMASK,
    D3DRS_PATCHEDGESTYLE, D3DRS_PATCHSEGMENTS, D3DRS_TWEENFACTOR, D3DRS_POSITIONORDER,
    D3DRS_NORMALORDER,
};

class Direct3D;

class Device final : public IDirect3DDevice8 {
public:
    Device(Direct3D *d3d, const D3DPRESENT_PARAMETERS &pp);
    ~Device() override;

    HRESULT QueryInterface(REFIID, void **ppv) override
    {
        if (ppv)
            *ppv = nullptr;
        return E_NOINTERFACE;
    }
    unsigned long AddRef() override { return ++refs_; }
    unsigned long Release() override
    {
        unsigned long r = --refs_;
        if (!r)
            delete this;
        return r;
    }

    HRESULT GetDirect3D(IDirect3D8 **out) override;
    HRESULT TestCooperativeLevel() override { return D3D_OK; }
    HRESULT Reset(D3DPRESENT_PARAMETERS *pp) override
    {
        if (!pp)
            return D3DERR_INVALIDCALL;
        set_virtual_size(pp->BackBufferWidth, pp->BackBufferHeight);
        has_depth_stencil_ = pp->EnableAutoDepthStencil != 0;
        backbuffer_fmt_ = pp->BackBufferFormat;
        depth_stencil_fmt_ = pp->AutoDepthStencilFormat;
        reset_state(pp->EnableAutoDepthStencil != 0);
        return D3D_OK;
    }
    HRESULT Present(const RECT *, const RECT *, HWND, const RGNDATA *) override
    {
        vr_gfx_end_frame();
        return D3D_OK;
    }

    HRESULT CreateTexture(UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool,
                          IDirect3DTexture8 **out) override
    {
        if (!out)
            return D3DERR_INVALIDCALL;
        Texture *t = new (std::nothrow) Texture(this);
        if (!t)
            return E_OUTOFMEMORY;
        HRESULT hr = t->init(w, h, levels, usage, fmt, pool);
        if (FAILED(hr)) {
            t->Release();
            return hr;
        }
        *out = t;
        return D3D_OK;
    }

    HRESULT CreateVertexBuffer(UINT len, DWORD usage, DWORD fvf, D3DPOOL pool,
                               IDirect3DVertexBuffer8 **out) override
    {
        if (!out)
            return D3DERR_INVALIDCALL;
        VertexBuffer *b = new (std::nothrow) VertexBuffer(this);
        if (!b)
            return E_OUTOFMEMORY;
        HRESULT hr = b->init(len, usage, fvf, pool);
        if (FAILED(hr)) {
            b->Release();
            return hr;
        }
        *out = b;
        return D3D_OK;
    }

    HRESULT CreateIndexBuffer(UINT len, DWORD usage, D3DFORMAT fmt, D3DPOOL pool,
                              IDirect3DIndexBuffer8 **out) override
    {
        if (!out || (fmt != D3DFMT_INDEX16 && fmt != D3DFMT_INDEX32))
            return D3DERR_INVALIDCALL;
        IndexBuffer *b = new (std::nothrow) IndexBuffer(this);
        if (!b)
            return E_OUTOFMEMORY;
        HRESULT hr = b->init(len, usage, (DWORD)fmt, pool);
        if (FAILED(hr)) {
            b->Release();
            return hr;
        }
        *out = b;
        return D3D_OK;
    }

    HRESULT CreateImageSurface(UINT w, UINT h, D3DFORMAT fmt, IDirect3DSurface8 **out) override
    {
        vr_format vfmt;
        if (!out || !w || !h || !map_format(fmt, &vfmt))
            return D3DERR_INVALIDCALL;
        ImageSurface *s = new (std::nothrow) ImageSurface(this);
        if (!s)
            return E_OUTOFMEMORY;
        s->init(w, h, fmt, vfmt);
        *out = s;
        return D3D_OK;
    }

    HRESULT GetBackBuffer(UINT back_buffer, D3DBACKBUFFER_TYPE type, IDirect3DSurface8 **out) override
    {
        if (back_buffer != 0 || type != D3DBACKBUFFER_TYPE_MONO || !out)
            return D3DERR_INVALIDCALL;
        D3DFORMAT fmt = backbuffer_fmt_ == D3DFMT_UNKNOWN ? D3DFMT_X8R8G8B8 : backbuffer_fmt_;
        DescriptorSurface *s =
            new (std::nothrow) DescriptorSurface(this, fmt, D3DUSAGE_RENDERTARGET, virt_w_, virt_h_);
        if (!s)
            return E_OUTOFMEMORY;
        *out = s;
        return D3D_OK;
    }

    HRESULT GetRenderTarget(IDirect3DSurface8 **out) override
    {
        return GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, out);
    }

    HRESULT GetDepthStencilSurface(IDirect3DSurface8 **out) override
    {
        if (!out)
            return D3DERR_INVALIDCALL;
        if (!has_depth_stencil_) {
            *out = nullptr;
            return D3DERR_NOTFOUND;
        }
        DescriptorSurface *s = new (std::nothrow)
            DescriptorSurface(this, depth_stencil_fmt_, D3DUSAGE_DEPTHSTENCIL, virt_w_, virt_h_);
        if (!s)
            return E_OUTOFMEMORY;
        *out = s;
        return D3D_OK;
    }

    HRESULT CopyRects(IDirect3DSurface8 *src_surf, const RECT *src_rects, UINT n_rects,
                      IDirect3DSurface8 *dst_surf, const POINT *dst_points) override
    {
        if (!src_surf || !dst_surf || (n_rects && !src_rects))
            return D3DERR_INVALIDCALL;
        // The shim creates every surface.
        SurfaceImpl *src = static_cast<SurfaceImpl *>(src_surf);
        SurfaceImpl *dst = static_cast<SurfaceImpl *>(dst_surf);
        vr_format sfmt, dfmt;
        UINT sw, sh, dw, dh;
        uint8_t *sdata, *ddata;
        size_t spitch, dpitch;
        if (!src->cpu_info(&sfmt, &sw, &sh, &sdata, &spitch) ||
            !dst->cpu_info(&dfmt, &dw, &dh, &ddata, &dpitch) || sfmt != dfmt)
            return D3DERR_INVALIDCALL;

        RECT full = { 0, 0, (LONG)sw, (LONG)sh };
        UINT count = n_rects ? n_rects : 1;
        for (UINT i = 0; i < count; i++) {
            RECT r = n_rects ? src_rects[i] : full;
            POINT p = dst_points ? dst_points[i] : POINT{ r.left, r.top };
            HRESULT hr = copy_rect(sfmt, sdata, spitch, sw, sh, ddata, dpitch, dw, dh, r, p);
            if (FAILED(hr))
                return hr;
        }
        dst->cpu_commit();
        return D3D_OK;
    }

    HRESULT UpdateTexture(IDirect3DBaseTexture8 *src_tex, IDirect3DBaseTexture8 *dst_tex) override
    {
        if (!src_tex || !dst_tex)
            return D3DERR_INVALIDCALL;
        // The shim creates every texture (see SetTexture).
        Texture *src = static_cast<Texture *>(src_tex);
        Texture *dst = static_cast<Texture *>(dst_tex);
        if (src->GetType() != D3DRTYPE_TEXTURE || dst->GetType() != D3DRTYPE_TEXTURE ||
            src->owner() != this || dst->owner() != this || src->pool() != D3DPOOL_SYSTEMMEM ||
            dst->pool() != D3DPOOL_DEFAULT || src->format() != dst->format())
            return D3DERR_INVALIDCALL;

        UINT dst_w0 = dst->level_width(0), dst_h0 = dst->level_height(0);
        if (src->level_width(0) < dst_w0 || src->level_height(0) < dst_h0)
            return D3DERR_INVALIDCALL;

        UINT src_levels = src->GetLevelCount();
        UINT s = 0;
        bool found = false;
        for (; s < src_levels; s++) {
            if (src->level_width(s) == dst_w0 && src->level_height(s) == dst_h0) {
                found = true;
                break;
            }
        }
        if (!found)
            return D3DERR_INVALIDCALL;

        UINT dst_levels = dst->GetLevelCount();
        UINT count = src_levels - s;
        if (count > dst_levels)
            count = dst_levels;
        vr_format fmt = dst->format();
        for (UINT i = 0; i < count; i++) {
            size_t bytes =
                vr_format_level_bytes(fmt, (int)dst->level_width(i), (int)dst->level_height(i));
            memcpy(dst->level_data(i), src->level_data(s + i), bytes);
            dst->level_upload(i);
        }
        return D3D_OK;
    }

    HRESULT BeginScene() override
    {
        vr_gfx_begin_frame();
        return D3D_OK;
    }
    HRESULT EndScene() override { return D3D_OK; }

    HRESULT Clear(DWORD count, const D3DRECT *rects, DWORD flags, D3DCOLOR color, float z,
                  DWORD) override
    {
        float rgba[4];
        unsigned vf = 0;
        argb_to_rgba(color, rgba);
        if (flags & D3DCLEAR_TARGET)
            vf |= VR_CLEAR_COLOR;
        if (flags & D3DCLEAR_ZBUFFER)
            vf |= VR_CLEAR_DEPTH;
        if (!count || !rects) {
            vr_gfx_clear(vf, rgba, z);
            return D3D_OK;
        }
        for (DWORD i = 0; i < count; i++) {
            // Clip each rectangle to the viewport, as D3D does.
            LONG x1 = rects[i].x1 > (LONG)vp_.X ? rects[i].x1 : (LONG)vp_.X;
            LONG y1 = rects[i].y1 > (LONG)vp_.Y ? rects[i].y1 : (LONG)vp_.Y;
            LONG x2 = rects[i].x2 < (LONG)(vp_.X + vp_.Width) ? rects[i].x2 : (LONG)(vp_.X + vp_.Width);
            LONG y2 = rects[i].y2 < (LONG)(vp_.Y + vp_.Height) ? rects[i].y2 : (LONG)(vp_.Y + vp_.Height);
            if (x2 <= x1 || y2 <= y1)
                continue;
            apply_viewport(x1, y1, x2 - x1, y2 - y1, vp_.MinZ, vp_.MaxZ);
            vr_gfx_clear(vf, rgba, z);
        }
        apply_viewport((LONG)vp_.X, (LONG)vp_.Y, (LONG)vp_.Width, (LONG)vp_.Height, vp_.MinZ, vp_.MaxZ);
        return D3D_OK;
    }

    HRESULT SetTransform(D3DTRANSFORMSTATETYPE s, const D3DMATRIX *m) override
    {
        D3DMATRIX *dst = transform(s);
        if (!dst || !m)
            return D3DERR_INVALIDCALL;
        if (recording_) {
            scratch_.transforms[(DWORD)s] = *m;
            return D3D_OK;
        }
        *dst = *m;
        return D3D_OK;
    }
    HRESULT GetTransform(D3DTRANSFORMSTATETYPE s, D3DMATRIX *m) override
    {
        D3DMATRIX *src = transform(s);
        if (!src || !m)
            return D3DERR_INVALIDCALL;
        *m = *src;
        return D3D_OK;
    }
    HRESULT MultiplyTransform(D3DTRANSFORMSTATETYPE s, const D3DMATRIX *m) override
    {
        D3DMATRIX *dst = transform(s);
        if (!dst || !m)
            return D3DERR_INVALIDCALL;
        if (recording_) {
            // Compose against whatever this block already recorded for the
            // state, or the live value otherwise; the live transform is
            // never touched while recording.
            auto it = scratch_.transforms.find((DWORD)s);
            D3DMATRIX cur = it != scratch_.transforms.end() ? it->second : *dst;
            D3DMATRIX result;
            multiply(*m, cur, &result);
            scratch_.transforms[(DWORD)s] = result;
            return D3D_OK;
        }
        multiply(*m, *dst, dst);
        return D3D_OK;
    }

    HRESULT SetViewport(const D3DVIEWPORT8 *v) override
    {
        if (!v)
            return D3DERR_INVALIDCALL;
        if (recording_) {
            scratch_.viewport = *v;
            scratch_.has_viewport = true;
            return D3D_OK;
        }
        vp_ = *v;
        apply_viewport((LONG)v->X, (LONG)v->Y, (LONG)v->Width, (LONG)v->Height, v->MinZ, v->MaxZ);
        return D3D_OK;
    }
    HRESULT GetViewport(D3DVIEWPORT8 *v) override
    {
        if (!v)
            return D3DERR_INVALIDCALL;
        *v = vp_;
        return D3D_OK;
    }

    HRESULT SetMaterial(const D3DMATERIAL8 *m) override
    {
        if (!m)
            return D3DERR_INVALIDCALL;
        if (recording_) {
            scratch_.material = *m;
            scratch_.has_material = true;
            return D3D_OK;
        }
        material_ = *m;
        return D3D_OK;
    }
    HRESULT GetMaterial(D3DMATERIAL8 *m) override
    {
        if (!m)
            return D3DERR_INVALIDCALL;
        *m = material_;
        return D3D_OK;
    }

    HRESULT SetLight(DWORD i, const D3DLIGHT8 *l) override
    {
        if (!l || i >= kMaxLights)
            return D3DERR_INVALIDCALL;
        if (recording_) {
            scratch_.lights[i] = *l;
            return D3D_OK;
        }
        ensure_light_slot(i);
        lights_[i].desc = *l;
        return D3D_OK;
    }
    HRESULT GetLight(DWORD i, D3DLIGHT8 *l) override
    {
        if (!l || i >= lights_.size())
            return D3DERR_INVALIDCALL;
        *l = lights_[i].desc;
        return D3D_OK;
    }
    HRESULT LightEnable(DWORD i, BOOL enable) override
    {
        if (i >= kMaxLights)
            return D3DERR_INVALIDCALL;
        if (recording_) {
            scratch_.light_enable[i] = enable != 0;
            return D3D_OK;
        }
        ensure_light_slot(i);
        lights_[i].enabled = enable != 0;
        return D3D_OK;
    }
    HRESULT GetLightEnable(DWORD i, BOOL *enable) override
    {
        if (!enable || i >= lights_.size())
            return D3DERR_INVALIDCALL;
        *enable = lights_[i].enabled ? TRUE : FALSE;
        return D3D_OK;
    }

    HRESULT SetRenderState(D3DRENDERSTATETYPE s, DWORD v) override
    {
        if ((unsigned)s >= 256)
            return D3DERR_INVALIDCALL;
        if (recording_) {
            scratch_.rs[(DWORD)s] = v;
            return D3D_OK;
        }
        rs_[s] = v;
        return D3D_OK;
    }
    HRESULT GetRenderState(D3DRENDERSTATETYPE s, DWORD *v) override
    {
        if ((unsigned)s >= 256 || !v)
            return D3DERR_INVALIDCALL;
        *v = rs_[s];
        return D3D_OK;
    }

    HRESULT GetTexture(DWORD stage, IDirect3DBaseTexture8 **out) override
    {
        if (stage >= (DWORD)kStages || !out)
            return D3DERR_INVALIDCALL;
        *out = textures_[stage];
        if (*out)
            (*out)->AddRef();
        return D3D_OK;
    }
    HRESULT SetTexture(DWORD stage, IDirect3DBaseTexture8 *t) override
    {
        if (stage >= (DWORD)kStages)
            return D3DERR_INVALIDCALL;
        Texture *tex = static_cast<Texture *>(t); /* the shim creates every texture */
        if (recording_) {
            if (scratch_.has_texture[stage]) {
                if (scratch_.textures[stage] != tex) {
                    if (tex)
                        tex->bind();
                    if (scratch_.textures[stage])
                        scratch_.textures[stage]->unbind();
                    scratch_.textures[stage] = tex;
                }
            } else {
                if (tex)
                    tex->bind();
                scratch_.textures[stage] = tex;
                scratch_.has_texture[stage] = true;
            }
            return D3D_OK;
        }
        if (tex)
            tex->bind();
        if (textures_[stage])
            textures_[stage]->unbind();
        textures_[stage] = tex;
        return D3D_OK;
    }
    HRESULT GetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD *v) override
    {
        if (stage >= (DWORD)kStages || (unsigned)type >= 32 || !v)
            return D3DERR_INVALIDCALL;
        *v = tss_[stage][type];
        return D3D_OK;
    }
    HRESULT SetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE type, DWORD v) override
    {
        if (stage >= (DWORD)kStages || (unsigned)type >= 32)
            return D3DERR_INVALIDCALL;
        if (recording_) {
            scratch_.tss[{ stage, (DWORD)type }] = v;
            return D3D_OK;
        }
        tss_[stage][type] = v;
        return D3D_OK;
    }

    HRESULT CreateStateBlock(D3DSTATEBLOCKTYPE type, DWORD *out_token) override
    {
        if (recording_ || !out_token)
            return D3DERR_INVALIDCALL;
        if (type != D3DSBT_ALL && type != D3DSBT_PIXELSTATE && type != D3DSBT_VERTEXSTATE)
            return D3DERR_INVALIDCALL;
        StateBlockData b;
        capture_live(type, &b);
        DWORD token = next_sb_token_++;
        state_blocks_.emplace(token, std::move(b));
        *out_token = token;
        return D3D_OK;
    }
    HRESULT BeginStateBlock() override
    {
        if (recording_)
            return D3DERR_INVALIDCALL;
        scratch_ = StateBlockData();
        recording_ = true;
        return D3D_OK;
    }
    HRESULT EndStateBlock(DWORD *out_token) override
    {
        if (!recording_ || !out_token)
            return D3DERR_INVALIDCALL;
        DWORD token = next_sb_token_++;
        state_blocks_.emplace(token, std::move(scratch_));
        scratch_ = StateBlockData();
        recording_ = false;
        *out_token = token;
        return D3D_OK;
    }
    HRESULT ApplyStateBlock(DWORD token) override
    {
        if (recording_)
            return D3DERR_INVALIDCALL;
        auto it = state_blocks_.find(token);
        if (it == state_blocks_.end())
            return D3DERR_INVALIDCALL;
        apply_state_block(it->second);
        return D3D_OK;
    }
    HRESULT CaptureStateBlock(DWORD token) override
    {
        if (recording_)
            return D3DERR_INVALIDCALL;
        auto it = state_blocks_.find(token);
        if (it == state_blocks_.end())
            return D3DERR_INVALIDCALL;
        capture_state_block(&it->second);
        return D3D_OK;
    }
    HRESULT DeleteStateBlock(DWORD token) override
    {
        if (recording_)
            return D3DERR_INVALIDCALL;
        auto it = state_blocks_.find(token);
        if (it == state_blocks_.end())
            return D3DERR_INVALIDCALL;
        unbind_state_block(it->second);
        state_blocks_.erase(it);
        return D3D_OK;
    }

    HRESULT DrawPrimitive(D3DPRIMITIVETYPE type, UINT start, UINT count) override
    {
        if (!stream_ || !stride_)
            return D3DERR_INVALIDCALL;
        return draw(type, count, stream_->data(), stream_->size(), stream_->handle(), stride_,
                    start, vertex_count(type, count), nullptr, nullptr, D3DFMT_INDEX16, 0, 0);
    }

    HRESULT DrawIndexedPrimitive(D3DPRIMITIVETYPE type, UINT min_index, UINT num_vertices,
                                 UINT start_index, UINT count) override
    {
        if (!stream_ || !stride_ || !indices_)
            return D3DERR_INVALIDCALL;
        D3DFORMAT fmt = (D3DFORMAT)indices_->extra();
        size_t isz = fmt == D3DFMT_INDEX32 ? 4 : 2;
        size_t need = ((size_t)start_index + vertex_count(type, count)) * isz;
        if (need > indices_->size())
            return D3DERR_INVALIDCALL;
        return draw(type, count, stream_->data(), stream_->size(), stream_->handle(), stride_,
                    base_vertex_, min_index + num_vertices, indices_->data() + start_index * isz,
                    indices_->handle(), fmt, start_index * isz, min_index);
    }

    HRESULT DrawPrimitiveUP(D3DPRIMITIVETYPE type, UINT count, const void *data, UINT stride) override
    {
        if (!data || !stride)
            return D3DERR_INVALIDCALL;
        UINT n = vertex_count(type, count);
        return draw(type, count, (const uint8_t *)data, (size_t)n * stride, nullptr, stride, 0, n,
                    nullptr, nullptr, D3DFMT_INDEX16, 0, 0);
    }

    HRESULT DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE type, UINT min_index, UINT num_vertices,
                                   UINT count, const void *index_data, D3DFORMAT index_fmt,
                                   const void *vertex_data, UINT stride) override
    {
        if (!index_data || !vertex_data || !stride ||
            (index_fmt != D3DFMT_INDEX16 && index_fmt != D3DFMT_INDEX32))
            return D3DERR_INVALIDCALL;
        UINT n = min_index + num_vertices;
        return draw(type, count, (const uint8_t *)vertex_data, (size_t)n * stride, nullptr, stride,
                    0, n, (const uint8_t *)index_data, nullptr, index_fmt, 0, min_index);
    }

    HRESULT SetVertexShader(DWORD handle) override
    {
        DWORD fvf = 0;
        HRESULT hr = validate_vertex_shader(handle, &fvf);
        if (FAILED(hr))
            return hr;
        if (recording_) {
            scratch_.vertex_shader = handle;
            scratch_.has_vertex_shader = true;
            return D3D_OK;
        }
        vs_handle_ = handle;
        fvf_ = fvf;
        return D3D_OK;
    }
    HRESULT GetVertexShader(DWORD *h) override
    {
        if (!h)
            return D3DERR_INVALIDCALL;
        *h = vs_handle_;
        return D3D_OK;
    }
    HRESULT CreateVertexShader(const DWORD *decl, const DWORD *func, DWORD *out_handle,
                               DWORD usage) override
    {
        (void)usage;
        if (!decl || !out_handle)
            return D3DERR_INVALIDCALL;
        if (func) {
            warn_once(warned_shader_, "programmable vertex shaders");
            return D3DERR_INVALIDCALL;
        }
        DWORD fvf;
        HRESULT hr = decode_vertex_declaration(decl, &fvf);
        if (FAILED(hr))
            return hr;
        DWORD handle = (next_vs_id_++ << 1) | 1;
        decl_shaders_[handle] = fvf;
        *out_handle = handle;
        return D3D_OK;
    }
    HRESULT DeleteVertexShader(DWORD handle) override
    {
        if (!(handle & D3DFVF_RESERVED0))
            return D3DERR_INVALIDCALL;
        auto it = decl_shaders_.find(handle);
        if (it == decl_shaders_.end())
            return D3DERR_INVALIDCALL;
        decl_shaders_.erase(it);
        if (vs_handle_ == handle) {
            vs_handle_ = 0;
            fvf_ = 0;
        }
        return D3D_OK;
    }
    HRESULT SetVertexShaderConstant(DWORD reg, const void *data, DWORD count) override
    {
        if (!data || reg > 96 || count > 96 - reg)
            return D3DERR_INVALIDCALL;
        if (recording_) // recorded without mutating live state; ranges are not tracked
            return D3D_OK;
        memcpy(vs_consts_[reg], data, (size_t)count * sizeof(vs_consts_[0]));
        return D3D_OK;
    }
    HRESULT GetVertexShaderConstant(DWORD reg, void *data, DWORD count) override
    {
        if (!data || reg > 96 || count > 96 - reg)
            return D3DERR_INVALIDCALL;
        memcpy(data, vs_consts_[reg], (size_t)count * sizeof(vs_consts_[0]));
        return D3D_OK;
    }
    HRESULT SetStreamSource(UINT n, IDirect3DVertexBuffer8 *vb, UINT stride) override
    {
        if (n != 0) {
            warn_once(warned_streams_, "vertex streams other than 0");
            return D3DERR_INVALIDCALL;
        }
        VertexBuffer *buf = static_cast<VertexBuffer *>(vb);
        if (recording_) {
            if (scratch_.has_stream0) {
                if (scratch_.stream0 != buf) {
                    if (buf)
                        buf->bind();
                    if (scratch_.stream0)
                        scratch_.stream0->unbind();
                    scratch_.stream0 = buf;
                }
            } else {
                if (buf)
                    buf->bind();
                scratch_.stream0 = buf;
                scratch_.has_stream0 = true;
            }
            scratch_.stream0_stride = stride;
            return D3D_OK;
        }
        if (buf)
            buf->bind();
        if (stream_)
            stream_->unbind();
        stream_ = buf;
        stride_ = stride;
        return D3D_OK;
    }
    HRESULT GetStreamSource(UINT n, IDirect3DVertexBuffer8 **vb, UINT *stride) override
    {
        if (n != 0 || !vb || !stride)
            return D3DERR_INVALIDCALL;
        *vb = stream_;
        if (stream_)
            stream_->AddRef();
        *stride = stride_;
        return D3D_OK;
    }
    HRESULT SetIndices(IDirect3DIndexBuffer8 *ib, UINT base) override
    {
        IndexBuffer *buf = static_cast<IndexBuffer *>(ib);
        if (recording_) {
            if (scratch_.has_indices) {
                if (scratch_.indices != buf) {
                    if (buf)
                        buf->bind();
                    if (scratch_.indices)
                        scratch_.indices->unbind();
                    scratch_.indices = buf;
                }
            } else {
                if (buf)
                    buf->bind();
                scratch_.indices = buf;
                scratch_.has_indices = true;
            }
            scratch_.base_vertex_index = base;
            return D3D_OK;
        }
        if (buf)
            buf->bind();
        if (indices_)
            indices_->unbind();
        indices_ = buf;
        base_vertex_ = base;
        return D3D_OK;
    }
    HRESULT GetIndices(IDirect3DIndexBuffer8 **ib, UINT *base) override
    {
        if (!ib || !base)
            return D3DERR_INVALIDCALL;
        *ib = indices_;
        if (indices_)
            indices_->AddRef();
        *base = base_vertex_;
        return D3D_OK;
    }
    HRESULT SetPixelShader(DWORD handle) override
    {
        if (handle) {
            warn_once(warned_pshader_, "pixel shaders");
            return D3DERR_INVALIDCALL;
        }
        if (recording_) {
            scratch_.pixel_shader = handle;
            scratch_.has_pixel_shader = true;
            return D3D_OK;
        }
        pixel_shader_ = handle;
        return D3D_OK;
    }
    HRESULT GetPixelShader(DWORD *h) override
    {
        if (!h)
            return D3DERR_INVALIDCALL;
        *h = pixel_shader_;
        return D3D_OK;
    }

    HRESULT GetDeviceCaps(D3DCAPS8 *caps) override
    {
        if (!caps)
            return D3DERR_INVALIDCALL;
        fill_device_caps(caps);
        return D3D_OK;
    }
    HRESULT GetDisplayMode(D3DDISPLAYMODE *mode) override
    {
        if (!mode)
            return D3DERR_INVALIDCALL;
        // Matches GetAdapterDisplayMode: the real display, not the
        // application's virtual back-buffer size (see Reset()).
        *mode = kAdapterModes[0];
        return D3D_OK;
    }
    UINT GetAvailableTextureMem() override { return 128u * 1024u * 1024u; }
    HRESULT ValidateDevice(DWORD *num_passes) override
    {
        if (!num_passes)
            return D3DERR_INVALIDCALL;
        *num_passes = 1;
        return D3D_OK;
    }

    // There is no real hardware cursor on this target: properties and
    // position are accepted and ignored, and ShowCursor only tracks the
    // visibility flag it is documented to return.
    HRESULT SetCursorProperties(UINT, UINT, IDirect3DSurface8 *cursor_bitmap) override
    {
        return cursor_bitmap ? D3D_OK : D3DERR_INVALIDCALL;
    }
    void SetCursorPosition(UINT, UINT, DWORD) override {}
    BOOL ShowCursor(BOOL show) override
    {
        BOOL old = cursor_visible_;
        cursor_visible_ = show ? TRUE : FALSE;
        return old;
    }

    // No real gamma ramp either; store and return whatever was last set.
    void SetGammaRamp(DWORD, const D3DGAMMARAMP *ramp) override
    {
        if (ramp)
            gamma_ = *ramp;
    }
    void GetGammaRamp(D3DGAMMARAMP *ramp) override
    {
        if (ramp)
            *ramp = gamma_;
    }

    HRESULT ResourceManagerDiscardBytes(DWORD) override { return D3D_OK; }

private:
    static D3DLIGHT8 default_light()
    {
        D3DLIGHT8 l;
        memset(&l, 0, sizeof(l));
        l.Type = D3DLIGHT_DIRECTIONAL;
        l.Diffuse.r = l.Diffuse.g = l.Diffuse.b = 1.0f;
        l.Direction.z = 1.0f;
        return l;
    }

    static UINT vertex_count(D3DPRIMITIVETYPE t, UINT prims)
    {
        switch (t) {
        case D3DPT_POINTLIST: return prims;
        case D3DPT_LINELIST: return prims * 2;
        case D3DPT_LINESTRIP: return prims ? prims + 1 : 0;
        case D3DPT_TRIANGLELIST: return prims * 3;
        case D3DPT_TRIANGLESTRIP:
        case D3DPT_TRIANGLEFAN: return prims ? prims + 2 : 0;
        default: return 0;
        }
    }

    D3DMATRIX *transform(D3DTRANSFORMSTATETYPE s)
    {
        if (s == D3DTS_VIEW)
            return &view_;
        if (s == D3DTS_PROJECTION)
            return &proj_;
        if (s == D3DTS_WORLD)
            return &world_;
        if (s >= D3DTS_TEXTURE0 && s <= D3DTS_TEXTURE7)
            return &tex_[s - D3DTS_TEXTURE0];
        return nullptr;
    }

    void set_virtual_size(UINT w, UINT h)
    {
        int rw = 0, rh = 0;
        vr_gfx_get_size(&rw, &rh);
        virt_w_ = w ? w : (UINT)rw;
        virt_h_ = h ? h : (UINT)rh;
        scale_x_ = (float)rw / (float)virt_w_;
        scale_y_ = (float)rh / (float)virt_h_;
    }

    // D3D coordinates are in the application's back-buffer size; scale them
    // to the real one.
    void apply_viewport(LONG x, LONG y, LONG w, LONG h, float min_z, float max_z)
    {
        int x0 = (int)floorf((float)x * scale_x_ + 0.5f), y0 = (int)floorf((float)y * scale_y_ + 0.5f);
        int x1 = (int)floorf((float)(x + w) * scale_x_ + 0.5f);
        int y1 = (int)floorf((float)(y + h) * scale_y_ + 0.5f);
        vr_gfx_set_viewport(x0, y0, x1 - x0, y1 - y0, min_z, max_z);
    }

    void reset_state(bool depth);
    void build_state(const FvfInfo &f, vr_render_state *s, int coord_set[2]);
    void light_vertices(const FvfInfo &f, const uint8_t *src, UINT stride, UINT first, UINT count,
                        const int coord_set[2], LitVertex *out);
    void transform_tex_vertices(const FvfInfo &f, const uint8_t *src, UINT stride, UINT first,
                                 UINT count, const int coord_set[2], bool stage1_active,
                                 TexCpuVertex *out);
    bool stage_needs_tex_cpu(int stage) const
    {
        return (tss_[stage][D3DTSS_TEXCOORDINDEX] & 0xFFFF0000u) != D3DTSS_TCI_PASSTHRU ||
               tss_[stage][D3DTSS_TEXTURETRANSFORMFLAGS] != D3DTTFF_DISABLE;
    }
    HRESULT draw(D3DPRIMITIVETYPE type, UINT prims, const uint8_t *vdata, size_t vsize, vr_buffer *vb,
                 UINT stride, UINT base_vertex, UINT vcount, const uint8_t *idata, vr_buffer *ib,
                 D3DFORMAT ifmt, size_t ib_offset, UINT min_index);

    unsigned long refs_ = 1;
    Direct3D *d3d_;
    DWORD rs_[256];
    DWORD tss_[kStages][32];
    Texture *textures_[kStages] = {};
    D3DMATRIX world_, view_, proj_, tex_[8];
    D3DVIEWPORT8 vp_;
    D3DMATERIAL8 material_;
    std::vector<Light> lights_;
    DWORD fvf_ = 0;
    DWORD vs_handle_ = 0;  // what GetVertexShader returns: an FVF, or a declaration handle
    DWORD pixel_shader_ = 0;
    VertexBuffer *stream_ = nullptr;
    UINT stride_ = 0;
    IndexBuffer *indices_ = nullptr;
    UINT base_vertex_ = 0;
    UINT virt_w_ = 0, virt_h_ = 0;
    float scale_x_ = 1.0f, scale_y_ = 1.0f;
    bool has_depth_stencil_ = false;
    D3DFORMAT backbuffer_fmt_ = D3DFMT_UNKNOWN;
    D3DFORMAT depth_stencil_fmt_ = D3DFMT_UNKNOWN;
    std::vector<LitVertex> lit_;
    std::vector<TexCpuVertex> tex_lit_;
    std::vector<uint32_t> remap_;
    bool warned_shader_ = false, warned_streams_ = false, warned_pshader_ = false;
    bool warned_stage_ = false, warned_op_ = false, warned_textrans_ = false;
    bool warned_fog_ = false, warned_stencil_ = false;
    BOOL cursor_visible_ = FALSE;
    D3DGAMMARAMP gamma_ = identity_gamma_ramp();

    // Declaration-only vertex shaders: handle (odd, bit 0 set) -> decoded FVF.
    std::unordered_map<DWORD, DWORD> decl_shaders_;
    DWORD next_vs_id_ = 1;
    float vs_consts_[96][4] = {};

    // State blocks: recording_/scratch_ hold an in-progress Begin/EndStateBlock
    // recording; state_blocks_ holds every block created by CreateStateBlock or
    // finalized by EndStateBlock, keyed by its token.
    bool recording_ = false;
    StateBlockData scratch_;
    std::unordered_map<DWORD, StateBlockData> state_blocks_;
    DWORD next_sb_token_ = 1;

    void ensure_light_slot(DWORD i)
    {
        if (i >= lights_.size())
            lights_.resize(i + 1, Light{ default_light(), false });
    }
    HRESULT validate_vertex_shader(DWORD handle, DWORD *out_fvf)
    {
        if (handle & D3DFVF_RESERVED0) {
            auto it = decl_shaders_.find(handle);
            if (it == decl_shaders_.end()) {
                warn_once(warned_shader_, "programmable vertex shaders");
                return D3DERR_INVALIDCALL;
            }
            *out_fvf = it->second;
            return D3D_OK;
        }
        FvfInfo f;
        if (!decode_fvf(handle, &f)) {
            warn_once(warned_shader_, "programmable vertex shaders");
            return D3DERR_INVALIDCALL;
        }
        *out_fvf = handle;
        return D3D_OK;
    }
    static void unbind_state_block(StateBlockData &b)
    {
        for (int i = 0; i < kStages; i++)
            if (b.has_texture[i] && b.textures[i])
                b.textures[i]->unbind();
        if (b.has_stream0 && b.stream0)
            b.stream0->unbind();
        if (b.has_indices && b.indices)
            b.indices->unbind();
    }
    void capture_live(D3DSTATEBLOCKTYPE type, StateBlockData *b);
    void apply_state_block(const StateBlockData &b);
    void capture_state_block(StateBlockData *b);
};

// ---- Direct3D object -------------------------------------------------------------------

class Direct3D final : public IDirect3D8 {
public:
    HRESULT QueryInterface(REFIID, void **ppv) override
    {
        if (ppv)
            *ppv = nullptr;
        return E_NOINTERFACE;
    }
    unsigned long AddRef() override { return ++refs_; }
    unsigned long Release() override
    {
        unsigned long r = --refs_;
        if (!r)
            delete this;
        return r;
    }
    UINT GetAdapterCount() override { return 1; }
    HRESULT GetAdapterDisplayMode(UINT adapter, D3DDISPLAYMODE *mode) override
    {
        if (adapter || !mode)
            return D3DERR_INVALIDCALL;
        *mode = kAdapterModes[0];
        return D3D_OK;
    }
    HRESULT GetAdapterIdentifier(UINT adapter, DWORD, D3DADAPTER_IDENTIFIER8 *id) override
    {
        if (adapter || !id)
            return D3DERR_INVALIDCALL;
        memset(id, 0, sizeof(*id));
        snprintf(id->Driver, sizeof(id->Driver), "%s", "vr_d3d8.so");
        snprintf(id->Description, sizeof(id->Description), "%s", "Vita Runtime Direct3D 8 Shim");
        id->DriverVersion = 1;
        return D3D_OK;
    }
    UINT GetAdapterModeCount(UINT adapter) override { return adapter ? 0 : kAdapterModeCount; }
    HRESULT EnumAdapterModes(UINT adapter, UINT mode_index, D3DDISPLAYMODE *mode) override
    {
        if (adapter || !mode || mode_index >= kAdapterModeCount)
            return D3DERR_INVALIDCALL;
        *mode = kAdapterModes[mode_index];
        return D3D_OK;
    }
    HMONITOR GetAdapterMonitor(UINT adapter) override
    {
        return adapter ? nullptr : (HMONITOR)(uintptr_t)1;
    }
    HRESULT CheckDeviceType(UINT adapter, D3DDEVTYPE type, D3DFORMAT display_fmt, D3DFORMAT back_fmt,
                            BOOL) override
    {
        if (adapter)
            return D3DERR_INVALIDCALL;
        if (type != D3DDEVTYPE_HAL)
            return D3DERR_NOTAVAILABLE;
        bool ok_display = display_fmt == D3DFMT_X8R8G8B8 || display_fmt == D3DFMT_R5G6B5;
        bool ok_back = back_fmt == D3DFMT_X8R8G8B8 || back_fmt == D3DFMT_R5G6B5;
        return ok_display && ok_back ? D3D_OK : D3DERR_NOTAVAILABLE;
    }
    HRESULT CheckDepthStencilMatch(UINT adapter, D3DDEVTYPE type, D3DFORMAT adapter_fmt,
                                   D3DFORMAT rt_fmt, D3DFORMAT ds_fmt) override
    {
        if (adapter)
            return D3DERR_INVALIDCALL;
        if (type != D3DDEVTYPE_HAL)
            return D3DERR_NOTAVAILABLE;
        bool ok_adapter = adapter_fmt == D3DFMT_X8R8G8B8 || adapter_fmt == D3DFMT_A8R8G8B8 ||
                          adapter_fmt == D3DFMT_R5G6B5;
        bool ok_rt = rt_fmt == D3DFMT_X8R8G8B8 || rt_fmt == D3DFMT_A8R8G8B8 || rt_fmt == D3DFMT_R5G6B5;
        bool ok_ds = ds_fmt == D3DFMT_D16 || ds_fmt == D3DFMT_D24S8 || ds_fmt == D3DFMT_D24X8;
        return ok_adapter && ok_rt && ok_ds ? D3D_OK : D3DERR_NOTAVAILABLE;
    }
    HRESULT CheckDeviceMultiSampleType(UINT adapter, D3DDEVTYPE type, D3DFORMAT fmt, BOOL,
                                       D3DMULTISAMPLE_TYPE ms) override
    {
        if (adapter)
            return D3DERR_INVALIDCALL;
        if (type != D3DDEVTYPE_HAL || ms != D3DMULTISAMPLE_NONE)
            return D3DERR_NOTAVAILABLE;
        return (fmt == D3DFMT_X8R8G8B8 || fmt == D3DFMT_R5G6B5) ? D3D_OK : D3DERR_NOTAVAILABLE;
    }
    HRESULT GetDeviceCaps(UINT adapter, D3DDEVTYPE type, D3DCAPS8 *caps) override
    {
        if (adapter || !caps)
            return D3DERR_INVALIDCALL;
        if (type != D3DDEVTYPE_HAL)
            return D3DERR_NOTAVAILABLE;
        fill_device_caps(caps);
        return D3D_OK;
    }
    HRESULT CheckDeviceFormat(UINT adapter, D3DDEVTYPE, D3DFORMAT, DWORD usage, D3DRESOURCETYPE rtype,
                              D3DFORMAT fmt) override
    {
        vr_format v;
        if (adapter)
            return D3DERR_INVALIDCALL;
        if (rtype == D3DRTYPE_TEXTURE && !(usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)))
            return map_format(fmt, &v) ? D3D_OK : D3DERR_NOTAVAILABLE;
        if ((usage & D3DUSAGE_DEPTHSTENCIL) && (fmt == D3DFMT_D16 || fmt == D3DFMT_D24X8 || fmt == D3DFMT_D24S8))
            return D3D_OK;
        return D3DERR_NOTAVAILABLE;
    }
    HRESULT CreateDevice(UINT adapter, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS *pp,
                         IDirect3DDevice8 **out) override
    {
        vr_gfx_desc gd;
        int w = 0, h = 0;
        if (adapter || !pp || !out)
            return D3DERR_INVALIDCALL;
        vr_gfx_get_size(&w, &h);
        if (!w) {
            // The Vita display has a fixed size; the device scales the
            // application's back-buffer coordinates onto it.
            gd.width = 0;
            gd.height = 0;
            gd.vsync = pp->FullScreen_PresentationInterval != D3DPRESENT_INTERVAL_IMMEDIATE;
            if (vr_gfx_init(&gd) != VR_OK)
                return D3DERR_NOTAVAILABLE;
        }
        Device *dev = new (std::nothrow) Device(this, *pp);
        if (!dev)
            return E_OUTOFMEMORY;
        *out = dev;
        return D3D_OK;
    }

private:
    unsigned long refs_ = 1;
};

void device_ref(Device *dev, bool add)
{
    if (add)
        dev->AddRef();
    else
        dev->Release();
}

template <class Base>
HRESULT Resource<Base>::GetDevice(IDirect3DDevice8 **ppDevice)
{
    if (!ppDevice)
        return D3DERR_INVALIDCALL;
    *ppDevice = static_cast<IDirect3DDevice8 *>(device_);
    device_->AddRef();
    return D3D_OK;
}

HRESULT ImageSurface::GetDevice(IDirect3DDevice8 **ppDevice)
{
    if (!ppDevice)
        return D3DERR_INVALIDCALL;
    *ppDevice = static_cast<IDirect3DDevice8 *>(device_);
    device_->AddRef();
    return D3D_OK;
}

HRESULT DescriptorSurface::GetDevice(IDirect3DDevice8 **ppDevice)
{
    if (!ppDevice)
        return D3DERR_INVALIDCALL;
    *ppDevice = static_cast<IDirect3DDevice8 *>(device_);
    device_->AddRef();
    return D3D_OK;
}

Device::Device(Direct3D *d3d, const D3DPRESENT_PARAMETERS &pp) : d3d_(d3d)
{
    d3d_->AddRef();
    set_virtual_size(pp.BackBufferWidth, pp.BackBufferHeight);
    has_depth_stencil_ = pp.EnableAutoDepthStencil != 0;
    backbuffer_fmt_ = pp.BackBufferFormat;
    depth_stencil_fmt_ = pp.AutoDepthStencilFormat;
    reset_state(pp.EnableAutoDepthStencil != 0);
}

Device::~Device()
{
    // Release every state block's held resource bindings first: a block may
    // be the last thing keeping a texture, stream or index buffer bound.
    for (auto &kv : state_blocks_)
        unbind_state_block(kv.second);
    state_blocks_.clear();
    if (recording_)
        unbind_state_block(scratch_);

    for (int i = 0; i < kStages; i++)
        if (textures_[i])
            textures_[i]->unbind();
    if (stream_)
        stream_->unbind();
    if (indices_)
        indices_->unbind();
    d3d_->Release();
}

HRESULT Device::GetDirect3D(IDirect3D8 **out)
{
    if (!out)
        return D3DERR_INVALIDCALL;
    *out = d3d_;
    d3d_->AddRef();
    return D3D_OK;
}

// Default values from the Direct3D 8 documentation.
void Device::reset_state(bool depth)
{
    memset(rs_, 0, sizeof(rs_));
    rs_[D3DRS_ZENABLE] = depth ? D3DZB_TRUE : D3DZB_FALSE;
    rs_[D3DRS_FILLMODE] = 3; /* D3DFILL_SOLID */
    rs_[D3DRS_SHADEMODE] = 2; /* D3DSHADE_GOURAUD */
    rs_[D3DRS_ZWRITEENABLE] = TRUE;
    rs_[D3DRS_LASTPIXEL] = TRUE;
    rs_[D3DRS_SRCBLEND] = D3DBLEND_ONE;
    rs_[D3DRS_DESTBLEND] = D3DBLEND_ZERO;
    rs_[D3DRS_CULLMODE] = D3DCULL_CCW;
    rs_[D3DRS_ZFUNC] = D3DCMP_LESSEQUAL;
    rs_[D3DRS_ALPHAFUNC] = D3DCMP_ALWAYS;
    rs_[D3DRS_FOGSTART] = f2dw(0.0f);
    rs_[D3DRS_FOGEND] = f2dw(1.0f);
    rs_[D3DRS_FOGDENSITY] = f2dw(1.0f);
    rs_[D3DRS_STENCILFAIL] = 1; /* D3DSTENCILOP_KEEP */
    rs_[D3DRS_STENCILZFAIL] = 1;
    rs_[D3DRS_STENCILPASS] = 1;
    rs_[D3DRS_STENCILFUNC] = D3DCMP_ALWAYS;
    rs_[D3DRS_STENCILMASK] = 0xFFFFFFFF;
    rs_[D3DRS_STENCILWRITEMASK] = 0xFFFFFFFF;
    rs_[D3DRS_TEXTUREFACTOR] = 0xFFFFFFFF;
    rs_[D3DRS_CLIPPING] = TRUE;
    rs_[D3DRS_LIGHTING] = TRUE;
    rs_[D3DRS_COLORVERTEX] = TRUE;
    rs_[D3DRS_LOCALVIEWER] = TRUE;
    rs_[D3DRS_DIFFUSEMATERIALSOURCE] = D3DMCS_COLOR1;
    rs_[D3DRS_SPECULARMATERIALSOURCE] = D3DMCS_COLOR2;
    rs_[D3DRS_AMBIENTMATERIALSOURCE] = D3DMCS_MATERIAL;
    rs_[D3DRS_EMISSIVEMATERIALSOURCE] = D3DMCS_MATERIAL;
    rs_[D3DRS_POINTSIZE] = f2dw(1.0f);
    rs_[D3DRS_POINTSIZE_MAX] = f2dw(64.0f);
    rs_[D3DRS_POINTSCALE_A] = f2dw(1.0f);
    rs_[D3DRS_MULTISAMPLEANTIALIAS] = TRUE;
    rs_[D3DRS_MULTISAMPLEMASK] = 0xFFFFFFFF;
    rs_[D3DRS_COLORWRITEENABLE] = 0xF;
    rs_[D3DRS_BLENDOP] = D3DBLENDOP_ADD;

    memset(tss_, 0, sizeof(tss_));
    for (int s = 0; s < kStages; s++) {
        tss_[s][D3DTSS_COLOROP] = s == 0 ? D3DTOP_MODULATE : D3DTOP_DISABLE;
        tss_[s][D3DTSS_COLORARG1] = D3DTA_TEXTURE;
        tss_[s][D3DTSS_COLORARG2] = D3DTA_CURRENT;
        tss_[s][D3DTSS_ALPHAOP] = s == 0 ? D3DTOP_SELECTARG1 : D3DTOP_DISABLE;
        tss_[s][D3DTSS_ALPHAARG1] = D3DTA_TEXTURE;
        tss_[s][D3DTSS_ALPHAARG2] = D3DTA_CURRENT;
        tss_[s][D3DTSS_TEXCOORDINDEX] = (DWORD)s;
        tss_[s][D3DTSS_ADDRESSU] = D3DTADDRESS_WRAP;
        tss_[s][D3DTSS_ADDRESSV] = D3DTADDRESS_WRAP;
        tss_[s][D3DTSS_MAGFILTER] = D3DTEXF_POINT;
        tss_[s][D3DTSS_MINFILTER] = D3DTEXF_POINT;
        tss_[s][D3DTSS_MIPFILTER] = D3DTEXF_NONE;
        tss_[s][D3DTSS_MAXANISOTROPY] = 1;
    }
    identity(&world_);
    identity(&view_);
    identity(&proj_);
    for (int i = 0; i < 8; i++)
        identity(&tex_[i]);
    memset(&material_, 0, sizeof(material_));
    lights_.clear();
    vp_.X = 0;
    vp_.Y = 0;
    vp_.Width = virt_w_;
    vp_.Height = virt_h_;
    vp_.MinZ = 0.0f;
    vp_.MaxZ = 1.0f;
    apply_viewport(0, 0, (LONG)virt_w_, (LONG)virt_h_, 0.0f, 1.0f);
}

// ---- State blocks -----------------------------------------------------------------------

// Snapshots live state into *b for CreateStateBlock. D3DSBT_PIXELSTATE and
// D3DSBT_VERTEXSTATE capture the render/texture-stage states listed in
// kPixelRenderStates/kVertexRenderStates (see d3dshim/README.md); D3DSBT_ALL
// captures both subsets plus every remaining render state and texture stage
// state slot, so nothing is left out.
void Device::capture_live(D3DSTATEBLOCKTYPE type, StateBlockData *b)
{
    bool all = type == D3DSBT_ALL;
    bool pixel = all || type == D3DSBT_PIXELSTATE;
    bool vertex = all || type == D3DSBT_VERTEXSTATE;

    if (pixel) {
        for (D3DRENDERSTATETYPE rs : kPixelRenderStates)
            b->rs[(DWORD)rs] = rs_[rs];
        for (int s = 0; s < kStages; s++)
            for (int t = 0; t < 32; t++)
                b->tss[{ (DWORD)s, (DWORD)t }] = tss_[s][t];
        b->has_pixel_shader = true;
        b->pixel_shader = pixel_shader_;
        for (int s = 0; s < kStages; s++) {
            b->has_texture[s] = true;
            b->textures[s] = textures_[s];
            if (textures_[s])
                textures_[s]->bind();
        }
    }
    if (vertex) {
        for (D3DRENDERSTATETYPE rs : kVertexRenderStates)
            b->rs[(DWORD)rs] = rs_[rs];
        b->transforms[(DWORD)D3DTS_WORLD] = world_;
        b->transforms[(DWORD)D3DTS_VIEW] = view_;
        b->transforms[(DWORD)D3DTS_PROJECTION] = proj_;
        for (int i = 0; i < 8; i++)
            b->transforms[(DWORD)D3DTS_TEXTURE0 + i] = tex_[i];
        b->has_material = true;
        b->material = material_;
        for (size_t i = 0; i < lights_.size(); i++) {
            b->lights[(DWORD)i] = lights_[i].desc;
            b->light_enable[(DWORD)i] = lights_[i].enabled;
        }
        b->has_viewport = true;
        b->viewport = vp_;
        b->has_vertex_shader = true;
        b->vertex_shader = vs_handle_;
        b->has_stream0 = true;
        b->stream0 = stream_;
        b->stream0_stride = stride_;
        if (stream_)
            stream_->bind();
        b->has_indices = true;
        b->indices = indices_;
        b->base_vertex_index = base_vertex_;
        if (indices_)
            indices_->bind();
    }
    if (all) {
        for (DWORD rs = 0; rs < 256; rs++)
            b->rs[rs] = rs_[rs];
        for (int s = 0; s < kStages; s++)
            for (int t = 0; t < 32; t++)
                b->tss[{ (DWORD)s, (DWORD)t }] = tss_[s][t];
    }
}

// Applies every slot recorded in b to live device state. Resources bound by
// the block get an extra live bind(); the block keeps its own for as long as
// it exists.
void Device::apply_state_block(const StateBlockData &b)
{
    for (auto &kv : b.rs)
        rs_[kv.first] = kv.second;
    for (auto &kv : b.tss)
        tss_[kv.first.first][kv.first.second] = kv.second;
    for (auto &kv : b.transforms) {
        D3DMATRIX *dst = transform((D3DTRANSFORMSTATETYPE)kv.first);
        if (dst)
            *dst = kv.second;
    }
    if (b.has_viewport) {
        vp_ = b.viewport;
        apply_viewport((LONG)vp_.X, (LONG)vp_.Y, (LONG)vp_.Width, (LONG)vp_.Height, vp_.MinZ, vp_.MaxZ);
    }
    if (b.has_material)
        material_ = b.material;
    for (auto &kv : b.lights) {
        ensure_light_slot(kv.first);
        lights_[kv.first].desc = kv.second;
    }
    for (auto &kv : b.light_enable) {
        ensure_light_slot(kv.first);
        lights_[kv.first].enabled = kv.second;
    }
    if (b.has_vertex_shader) {
        DWORD fvf;
        // A handle captured by the block may since have been deleted by
        // DeleteVertexShader; leave the live vertex shader alone rather than
        // fail the whole Apply.
        if (SUCCEEDED(validate_vertex_shader(b.vertex_shader, &fvf))) {
            vs_handle_ = b.vertex_shader;
            fvf_ = fvf;
        }
    }
    if (b.has_pixel_shader)
        pixel_shader_ = b.pixel_shader;
    for (int s = 0; s < kStages; s++) {
        if (!b.has_texture[s])
            continue;
        if (b.textures[s])
            b.textures[s]->bind();
        if (textures_[s])
            textures_[s]->unbind();
        textures_[s] = b.textures[s];
    }
    if (b.has_stream0) {
        if (b.stream0)
            b.stream0->bind();
        if (stream_)
            stream_->unbind();
        stream_ = b.stream0;
        stride_ = b.stream0_stride;
    }
    if (b.has_indices) {
        if (b.indices)
            b.indices->bind();
        if (indices_)
            indices_->unbind();
        indices_ = b.indices;
        base_vertex_ = b.base_vertex_index;
    }
}

// Re-captures live state into every slot already present in *b (and no
// others), for CaptureStateBlock.
void Device::capture_state_block(StateBlockData *b)
{
    for (auto &kv : b->rs)
        kv.second = rs_[kv.first];
    for (auto &kv : b->tss)
        kv.second = tss_[kv.first.first][kv.first.second];
    for (auto &kv : b->transforms) {
        D3DMATRIX *src = transform((D3DTRANSFORMSTATETYPE)kv.first);
        if (src)
            kv.second = *src;
    }
    if (b->has_viewport)
        b->viewport = vp_;
    if (b->has_material)
        b->material = material_;
    for (auto &kv : b->lights)
        kv.second = kv.first < lights_.size() ? lights_[kv.first].desc : default_light();
    for (auto &kv : b->light_enable)
        kv.second = kv.first < lights_.size() && lights_[kv.first].enabled;
    if (b->has_vertex_shader)
        b->vertex_shader = vs_handle_;
    if (b->has_pixel_shader)
        b->pixel_shader = pixel_shader_;
    for (int s = 0; s < kStages; s++) {
        if (!b->has_texture[s])
            continue;
        if (textures_[s])
            textures_[s]->bind();
        if (b->textures[s])
            b->textures[s]->unbind();
        b->textures[s] = textures_[s];
    }
    if (b->has_stream0) {
        if (stream_)
            stream_->bind();
        if (b->stream0)
            b->stream0->unbind();
        b->stream0 = stream_;
        b->stream0_stride = stride_;
    }
    if (b->has_indices) {
        if (indices_)
            indices_->bind();
        if (b->indices)
            b->indices->unbind();
        b->indices = indices_;
        b->base_vertex_index = base_vertex_;
    }
}

// ---- State translation ------------------------------------------------------------------

vr_compare map_cmp(DWORD c)
{
    switch (c) {
    case D3DCMP_NEVER: return VR_CMP_NEVER;
    case D3DCMP_LESS: return VR_CMP_LESS;
    case D3DCMP_EQUAL: return VR_CMP_EQUAL;
    case D3DCMP_LESSEQUAL: return VR_CMP_LEQUAL;
    case D3DCMP_GREATER: return VR_CMP_GREATER;
    case D3DCMP_NOTEQUAL: return VR_CMP_NOTEQUAL;
    case D3DCMP_GREATEREQUAL: return VR_CMP_GEQUAL;
    default: return VR_CMP_ALWAYS;
    }
}

vr_blend_factor map_blend(DWORD b)
{
    switch (b) {
    case D3DBLEND_ZERO: return VR_BLEND_ZERO;
    case D3DBLEND_SRCCOLOR: return VR_BLEND_SRC_COLOR;
    case D3DBLEND_INVSRCCOLOR: return VR_BLEND_INV_SRC_COLOR;
    case D3DBLEND_SRCALPHA: return VR_BLEND_SRC_ALPHA;
    case D3DBLEND_INVSRCALPHA: return VR_BLEND_INV_SRC_ALPHA;
    case D3DBLEND_DESTALPHA: return VR_BLEND_DST_ALPHA;
    case D3DBLEND_INVDESTALPHA: return VR_BLEND_INV_DST_ALPHA;
    case D3DBLEND_DESTCOLOR: return VR_BLEND_DST_COLOR;
    case D3DBLEND_INVDESTCOLOR: return VR_BLEND_INV_DST_COLOR;
    case D3DBLEND_SRCALPHASAT: return VR_BLEND_SRC_ALPHA_SAT;
    default: return VR_BLEND_ONE;
    }
}

int map_arg(DWORD a)
{
    int mods = (int)(a & (D3DTA_COMPLEMENT | D3DTA_ALPHAREPLICATE)); /* same bits in vr */
    switch (a & D3DTA_SELECTMASK) {
    case D3DTA_DIFFUSE: return VR_TARG_DIFFUSE | mods;
    case D3DTA_TEXTURE: return VR_TARG_TEXTURE | mods;
    case D3DTA_TFACTOR: return VR_TARG_TFACTOR | mods;
    case D3DTA_SPECULAR: return VR_TARG_SPECULAR | mods;
    default: return VR_TARG_CURRENT | mods; /* CURRENT, TEMP */
    }
}

bool map_op(DWORD op, vr_texture_op *out)
{
    switch (op) {
    case D3DTOP_DISABLE: *out = VR_TOP_DISABLE; return true;
    case D3DTOP_SELECTARG1: *out = VR_TOP_SELECT_ARG1; return true;
    case D3DTOP_SELECTARG2: *out = VR_TOP_SELECT_ARG2; return true;
    case D3DTOP_MODULATE: *out = VR_TOP_MODULATE; return true;
    case D3DTOP_MODULATE2X: *out = VR_TOP_MODULATE2X; return true;
    case D3DTOP_MODULATE4X: *out = VR_TOP_MODULATE4X; return true;
    case D3DTOP_ADD: *out = VR_TOP_ADD; return true;
    case D3DTOP_ADDSIGNED: *out = VR_TOP_ADD_SIGNED; return true;
    case D3DTOP_ADDSIGNED2X: *out = VR_TOP_ADD_SIGNED2X; return true;
    case D3DTOP_SUBTRACT: *out = VR_TOP_SUBTRACT; return true;
    case D3DTOP_ADDSMOOTH: *out = VR_TOP_ADD_SMOOTH; return true;
    case D3DTOP_BLENDDIFFUSEALPHA: *out = VR_TOP_BLEND_DIFFUSE_ALPHA; return true;
    case D3DTOP_BLENDTEXTUREALPHA:
    case D3DTOP_BLENDTEXTUREALPHAPM: *out = VR_TOP_BLEND_TEXTURE_ALPHA; return op == D3DTOP_BLENDTEXTUREALPHA;
    case D3DTOP_BLENDFACTORALPHA: *out = VR_TOP_BLEND_FACTOR_ALPHA; return true;
    case D3DTOP_BLENDCURRENTALPHA: *out = VR_TOP_BLEND_CURRENT_ALPHA; return true;
    case D3DTOP_DOTPRODUCT3: *out = VR_TOP_DOTPRODUCT3; return true;
    default: *out = VR_TOP_MODULATE; return false;
    }
}

// Whether a (non-disabled) stage op reads D3DTA_TEXTURE through either
// argument. SELECTARG1/2 ignore the other one.
bool reads_texture_arg(DWORD op, DWORD arg1, DWORD arg2)
{
    return (op != D3DTOP_SELECTARG2 && (arg1 & D3DTA_SELECTMASK) == D3DTA_TEXTURE) ||
           (op != D3DTOP_SELECTARG1 && (arg2 & D3DTA_SELECTMASK) == D3DTA_TEXTURE);
}

vr_address map_address(DWORD a)
{
    return a == D3DTADDRESS_MIRROR ? VR_ADDRESS_MIRROR :
           (a == D3DTADDRESS_WRAP ? VR_ADDRESS_WRAP : VR_ADDRESS_CLAMP);
}

void Device::build_state(const FvfInfo &f, vr_render_state *s, int coord_set[2])
{
    vr_render_state_default(s);

    s->depth_test_enable = rs_[D3DRS_ZENABLE] != D3DZB_FALSE;
    s->depth_write_enable = rs_[D3DRS_ZWRITEENABLE] != 0;
    s->depth_func = map_cmp(rs_[D3DRS_ZFUNC]);
    s->depth_bias = -(float)rs_[D3DRS_ZBIAS] / 65536.0f; /* higher ZBIAS draws nearer */
    s->alpha_test_enable = rs_[D3DRS_ALPHATESTENABLE] != 0;
    s->alpha_func = map_cmp(rs_[D3DRS_ALPHAFUNC]);
    s->alpha_ref = (float)(rs_[D3DRS_ALPHAREF] & 0xFF) / 255.0f;
    s->blend_enable = rs_[D3DRS_ALPHABLENDENABLE] != 0;
    if (rs_[D3DRS_SRCBLEND] == D3DBLEND_BOTHSRCALPHA) {
        s->blend_src = VR_BLEND_SRC_ALPHA;
        s->blend_dst = VR_BLEND_INV_SRC_ALPHA;
    } else if (rs_[D3DRS_SRCBLEND] == D3DBLEND_BOTHINVSRCALPHA) {
        s->blend_src = VR_BLEND_INV_SRC_ALPHA;
        s->blend_dst = VR_BLEND_SRC_ALPHA;
    } else {
        s->blend_src = map_blend(rs_[D3DRS_SRCBLEND]);
        s->blend_dst = map_blend(rs_[D3DRS_DESTBLEND]);
    }
    switch (rs_[D3DRS_BLENDOP]) {
    case D3DBLENDOP_SUBTRACT: s->blend_op = VR_BLEND_OP_SUBTRACT; break;
    case D3DBLENDOP_REVSUBTRACT: s->blend_op = VR_BLEND_OP_REV_SUBTRACT; break;
    case D3DBLENDOP_MIN: s->blend_op = VR_BLEND_OP_MIN; break;
    case D3DBLENDOP_MAX: s->blend_op = VR_BLEND_OP_MAX; break;
    default: s->blend_op = VR_BLEND_OP_ADD; break;
    }
    s->cull = rs_[D3DRS_CULLMODE] == D3DCULL_NONE ? VR_CULL_NONE :
              (rs_[D3DRS_CULLMODE] == D3DCULL_CW ? VR_CULL_CW : VR_CULL_CCW);
    s->color_write_mask = rs_[D3DRS_COLORWRITEENABLE] & 0xF;
    s->specular_enable = rs_[D3DRS_SPECULARENABLE] != 0;
    argb_to_rgba(rs_[D3DRS_TEXTUREFACTOR], s->texture_factor);

    if (rs_[D3DRS_FOGENABLE]) {
        DWORD mode = rs_[D3DRS_FOGTABLEMODE] != D3DFOG_NONE ? rs_[D3DRS_FOGTABLEMODE]
                                                             : rs_[D3DRS_FOGVERTEXMODE];
        if (mode == D3DFOG_LINEAR) {
            s->fog_enable = 1;
            s->fog_start = dw2f(rs_[D3DRS_FOGSTART]);
            s->fog_end = dw2f(rs_[D3DRS_FOGEND]);
            argb_to_rgba(rs_[D3DRS_FOGCOLOR], s->fog_color);
        } else if (mode != D3DFOG_NONE) {
            warn_once(warned_fog_, "exponential fog");
        }
    }
    if (rs_[D3DRS_STENCILENABLE])
        warn_once(warned_stencil_, "stencil");

    coord_set[0] = coord_set[1] = 0;
    for (int st = 0; st < kStages; st++) {
        if (tss_[st][D3DTSS_COLOROP] == D3DTOP_DISABLE)
            break;
        if (st >= VR_MAX_TEXTURE_STAGES) {
            warn_once(warned_stage_, "more than two texture stages");
            break;
        }
        vr_texture_stage *vs = &s->stages[st];
        vr_texture_op op;
        if (!map_op(tss_[st][D3DTSS_COLOROP], &op))
            warn_once(warned_op_, "an exact match for this texture operation (approximating)");
        vs->color_op = op;
        if (!map_op(tss_[st][D3DTSS_ALPHAOP], &op))
            warn_once(warned_op_, "an exact match for this texture operation (approximating)");
        vs->alpha_op = op;
        vs->color_arg1 = map_arg(tss_[st][D3DTSS_COLORARG1]);
        vs->color_arg2 = map_arg(tss_[st][D3DTSS_COLORARG2]);
        vs->alpha_arg1 = map_arg(tss_[st][D3DTSS_ALPHAARG1]);
        vs->alpha_arg2 = map_arg(tss_[st][D3DTSS_ALPHAARG2]);
        {
            DWORD tci = tss_[st][D3DTSS_TEXCOORDINDEX] & 0xFFFF0000u;
            if (tci != D3DTSS_TCI_PASSTHRU && tci != D3DTSS_TCI_CAMERASPACENORMAL &&
                tci != D3DTSS_TCI_CAMERASPACEPOSITION &&
                tci != D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR)
                warn_once(warned_textrans_, "this generated texture coordinate mode");
        }
        coord_set[st] = (int)(tss_[st][D3DTSS_TEXCOORDINDEX] & 0xFFFF);
        vs->texcoord = st;
        IDirect3DBaseTexture8 *t = textures_[st];
        vs->texture = t && t->GetType() == D3DRTYPE_TEXTURE ? static_cast<Texture *>(t)->handle()
                                                           : nullptr;
        // With nothing bound, Direct3D does not sample: an op that reads the
        // texture passes CURRENT through instead, separately for colour and
        // alpha. (vr_gfx on its own would sample opaque white.)
        if (!vs->texture) {
            if (vs->color_op != VR_TOP_DISABLE &&
                reads_texture_arg(tss_[st][D3DTSS_COLOROP], tss_[st][D3DTSS_COLORARG1],
                                  tss_[st][D3DTSS_COLORARG2])) {
                vs->color_op = VR_TOP_SELECT_ARG1;
                vs->color_arg1 = VR_TARG_CURRENT;
            }
            if (vs->alpha_op != VR_TOP_DISABLE &&
                reads_texture_arg(tss_[st][D3DTSS_ALPHAOP], tss_[st][D3DTSS_ALPHAARG1],
                                  tss_[st][D3DTSS_ALPHAARG2])) {
                vs->alpha_op = VR_TOP_SELECT_ARG1;
                vs->alpha_arg1 = VR_TARG_CURRENT;
            }
        }
        vs->mag_filter = tss_[st][D3DTSS_MAGFILTER] == D3DTEXF_POINT ? VR_FILTER_NEAREST
                                                                      : VR_FILTER_LINEAR;
        vs->min_filter = tss_[st][D3DTSS_MINFILTER] == D3DTEXF_POINT ? VR_FILTER_NEAREST
                                                                      : VR_FILTER_LINEAR;
        vs->mip_filter = tss_[st][D3DTSS_MIPFILTER] == D3DTEXF_NONE ? VR_MIP_NONE :
                         (tss_[st][D3DTSS_MIPFILTER] == D3DTEXF_POINT ? VR_MIP_NEAREST : VR_MIP_LINEAR);
        vs->address_u = map_address(tss_[st][D3DTSS_ADDRESSU]);
        vs->address_v = map_address(tss_[st][D3DTSS_ADDRESSV]);
    }
    if (s->stages[0].color_op != VR_TOP_DISABLE && s->stages[1].color_op == VR_TOP_DISABLE)
        s->stages[1].alpha_op = VR_TOP_DISABLE;
    (void)f;
}

// ---- CPU lighting -------------------------------------------------------------------------

struct V3 {
    float x, y, z;
};

V3 v3(float x, float y, float z)
{
    V3 r = { x, y, z };
    return r;
}
V3 sub(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
V3 add(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 norm(V3 a)
{
    float l = sqrtf(dot(a, a));
    return l > 0.0f ? v3(a.x / l, a.y / l, a.z / l) : a;
}

V3 xform_point(const D3DMATRIX &m, V3 p)
{
    return v3(p.x * m._11 + p.y * m._21 + p.z * m._31 + m._41,
              p.x * m._12 + p.y * m._22 + p.z * m._32 + m._42,
              p.x * m._13 + p.y * m._23 + p.z * m._33 + m._43);
}

// Normal matrix: inverse transpose of the upper 3x3 (row-vector convention).
// Returns false for a singular matrix.
bool normal_matrix(const D3DMATRIX &m, float out[9])
{
    float a = m._11, b = m._12, c = m._13, d = m._21, e = m._22, f = m._23, g = m._31, h = m._32,
          i = m._33;
    float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (fabsf(det) < 1e-20f)
        return false;
    // (M^-1)^T = cofactor(M) / det
    out[0] = (e * i - f * h) / det;
    out[1] = (f * g - d * i) / det;
    out[2] = (d * h - e * g) / det;
    out[3] = (c * h - b * i) / det;
    out[4] = (a * i - c * g) / det;
    out[5] = (b * g - a * h) / det;
    out[6] = (b * f - c * e) / det;
    out[7] = (c * d - a * f) / det;
    out[8] = (a * e - b * d) / det;
    return true;
}

V3 xform_dir(const D3DMATRIX &m, V3 d)
{
    return v3(d.x * m._11 + d.y * m._21 + d.z * m._31,
              d.x * m._12 + d.y * m._22 + d.z * m._32,
              d.x * m._13 + d.y * m._23 + d.z * m._33);
}

// World-space camera position from a row-vector view matrix.
V3 camera_position(const D3DMATRIX &v)
{
    float a = v._11, b = v._12, c = v._13, d = v._21, e = v._22, f = v._23, g = v._31, h = v._32,
          i = v._33;
    float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (fabsf(det) < 1e-12f)
        return v3(0, 0, 0);
    // p = -T * R^-1
    float inv[9] = { (e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det,
                     (f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det,
                     (d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det };
    V3 t = v3(-v._41, -v._42, -v._43);
    return v3(t.x * inv[0] + t.y * inv[3] + t.z * inv[6], t.x * inv[1] + t.y * inv[4] + t.z * inv[7],
              t.x * inv[2] + t.y * inv[5] + t.z * inv[8]);
}

// Texture coordinate generation and D3DTS_TEXTURE0/1 transform for one
// stage, applied on the CPU so it works identically on every backend. cam_p
// and cam_n are the camera-space position/normal (already normalized by the
// caller according to D3DRS_NORMALIZENORMALS where that applies); they are
// unused for D3DTSS_TCI_PASSTHRU.
void gen_tex_coord(DWORD tci, int set, DWORD flags, const D3DMATRIX &tex_m, const FvfInfo &f,
                    const uint8_t *vtx, V3 cam_p, V3 cam_n, float dst[2])
{
    if (tci == D3DTSS_TCI_PASSTHRU && flags == D3DTTFF_DISABLE) {
        // No generation, no transform: forward the application's raw texture
        // coordinates unchanged.
        dst[0] = dst[1] = 0.0f;
        if (set < f.tex_count)
            memcpy(dst, vtx + f.tex[set], f.tex_size[set] >= 2 ? 8u : 4u);
        return;
    }

    float s[4];
    switch (tci) {
    case D3DTSS_TCI_CAMERASPACENORMAL:
        s[0] = cam_n.x;
        s[1] = cam_n.y;
        s[2] = cam_n.z;
        s[3] = 1.0f;
        break;
    case D3DTSS_TCI_CAMERASPACEPOSITION:
        s[0] = cam_p.x;
        s[1] = cam_p.y;
        s[2] = cam_p.z;
        s[3] = 1.0f;
        break;
    case D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR: {
        V3 v = norm(cam_p), n = norm(cam_n);
        float d2 = 2.0f * dot(v, n);
        V3 r = sub(v, v3(n.x * d2, n.y * d2, n.z * d2));
        s[0] = r.x;
        s[1] = r.y;
        s[2] = r.z;
        s[3] = 1.0f;
        break;
    }
    default: // D3DTSS_TCI_PASSTHRU with a transform: pad per the D3D8 fixed
             // function convention so the texture matrix can translate 2D UVs.
        if (set < f.tex_count) {
            int   sz = f.tex_size[set];
            float tmp[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            memcpy(tmp, vtx + f.tex[set], (size_t)sz * 4);
            switch (sz) {
            case 1:
                s[0] = tmp[0];
                s[1] = 1.0f;
                s[2] = 0.0f;
                s[3] = 0.0f;
                break;
            case 2:
                s[0] = tmp[0];
                s[1] = tmp[1];
                s[2] = 1.0f;
                s[3] = 0.0f;
                break;
            case 3:
                s[0] = tmp[0];
                s[1] = tmp[1];
                s[2] = tmp[2];
                s[3] = 1.0f;
                break;
            default:
                s[0] = tmp[0];
                s[1] = tmp[1];
                s[2] = tmp[2];
                s[3] = tmp[3];
                break;
            }
        } else {
            s[0] = 0.0f;
            s[1] = 0.0f;
            s[2] = 1.0f;
            s[3] = 0.0f;
        }
        break;
    }

    if (flags == D3DTTFF_DISABLE) {
        dst[0] = s[0];
        dst[1] = s[1];
        return;
    }
    float o[4];
    for (int j = 0; j < 4; j++)
        o[j] = s[0] * tex_m.m[0][j] + s[1] * tex_m.m[1][j] + s[2] * tex_m.m[2][j] + s[3] * tex_m.m[3][j];
    int count = (int)(flags & 0xFF);
    if ((flags & D3DTTFF_PROJECTED) && count >= 2 && count <= 4) {
        float w = o[count - 1];
        if (fabsf(w) > 1e-8f) {
            o[0] /= w;
            o[1] /= w;
        }
    }
    dst[0] = o[0];
    dst[1] = count >= 2 ? o[1] : 0.0f;
}

uint8_t to_byte(float v)
{
    return (uint8_t)(v <= 0.0f ? 0 : (v >= 1.0f ? 255 : (int)(v * 255.0f + 0.5f)));
}

void bgra_to_value(const uint8_t *p, D3DCOLORVALUE *c)
{
    c->b = p[0] / 255.0f;
    c->g = p[1] / 255.0f;
    c->r = p[2] / 255.0f;
    c->a = p[3] / 255.0f;
}

void Device::light_vertices(const FvfInfo &f, const uint8_t *src, UINT stride, UINT first, UINT count,
                            const int coord_set[2], LitVertex *out)
{
    D3DCOLORVALUE global;
    V3 cam = camera_position(view_);
    bool specular = rs_[D3DRS_SPECULARENABLE] != 0;
    bool normalize = rs_[D3DRS_NORMALIZENORMALS] != 0;
    bool color_vertex = rs_[D3DRS_COLORVERTEX] != 0;
    float nm[9];
    bool have_nm = normal_matrix(world_, nm);
    {
        float g[4];
        argb_to_rgba(rs_[D3DRS_AMBIENT], g);
        global.r = g[0];
        global.g = g[1];
        global.b = g[2];
        global.a = g[3];
    }

    for (UINT n = 0; n < count; n++) {
        const uint8_t *vtx = src + (size_t)(first + n) * stride;
        LitVertex *o = &out[n];
        V3 p, nrm = v3(0, 0, 0);
        D3DCOLORVALUE vd = { 1, 1, 1, 1 }, vs = { 0, 0, 0, 0 };
        float amb[3] = { 0, 0, 0 }, dif[3] = { 0, 0, 0 }, spc[3] = { 0, 0, 0 };

        memcpy(&p, vtx, 12);
        o->x = p.x;
        o->y = p.y;
        o->z = p.z;
        p = xform_point(world_, p);
        if (f.has_normal) {
            memcpy(&nrm, vtx + f.normal, 12);
            if (have_nm)
                nrm = v3(nrm.x * nm[0] + nrm.y * nm[3] + nrm.z * nm[6],
                         nrm.x * nm[1] + nrm.y * nm[4] + nrm.z * nm[7],
                         nrm.x * nm[2] + nrm.y * nm[5] + nrm.z * nm[8]);
            else
                nrm = xform_dir(world_, nrm);
            if (normalize)
                nrm = norm(nrm);
        }
        if (f.has_diffuse)
            bgra_to_value(vtx + f.diffuse, &vd);
        if (f.has_specular)
            bgra_to_value(vtx + f.specular, &vs);

        auto source = [&](DWORD rs, const D3DCOLORVALUE &mat) -> D3DCOLORVALUE {
            if (color_vertex && rs_[rs] == D3DMCS_COLOR1 && f.has_diffuse)
                return vd;
            if (color_vertex && rs_[rs] == D3DMCS_COLOR2 && f.has_specular)
                return vs;
            return mat;
        };
        D3DCOLORVALUE md = source(D3DRS_DIFFUSEMATERIALSOURCE, material_.Diffuse);
        D3DCOLORVALUE ma = source(D3DRS_AMBIENTMATERIALSOURCE, material_.Ambient);
        D3DCOLORVALUE ms = source(D3DRS_SPECULARMATERIALSOURCE, material_.Specular);
        D3DCOLORVALUE me = source(D3DRS_EMISSIVEMATERIALSOURCE, material_.Emissive);

        int active_lights = 0;
        for (size_t li = 0; li < lights_.size(); li++) {
            const D3DLIGHT8 &l = lights_[li].desc;
            V3 L;
            float atten = 1.0f, spot = 1.0f;

            if (!lights_[li].enabled)
                continue;
            // D3DCAPS8::MaxActiveLights: only the lowest-indexed enabled
            // lights contribute once that many are already lit.
            if (active_lights++ >= kMaxActiveLights)
                break;
            if (l.Type == D3DLIGHT_DIRECTIONAL) {
                L = norm(v3(-l.Direction.x, -l.Direction.y, -l.Direction.z));
            } else {
                V3 d = sub(v3(l.Position.x, l.Position.y, l.Position.z), p);
                float dist = sqrtf(dot(d, d));
                if (dist > l.Range)
                    continue;
                L = dist > 0.0f ? v3(d.x / dist, d.y / dist, d.z / dist) : v3(0, 0, 1);
                float den = l.Attenuation0 + l.Attenuation1 * dist + l.Attenuation2 * dist * dist;
                atten = den > 0.0f ? 1.0f / den : 1.0f;
                if (l.Type == D3DLIGHT_SPOT) {
                    V3 dir = norm(v3(l.Direction.x, l.Direction.y, l.Direction.z));
                    float rho = -dot(L, dir), ct = cosf(l.Theta * 0.5f), cp = cosf(l.Phi * 0.5f);
                    if (rho <= cp)
                        spot = 0.0f;
                    else if (rho < ct)
                        spot = powf((rho - cp) / (ct - cp), l.Falloff);
                }
            }
            float k = atten * spot, ndl = dot(nrm, L);
            amb[0] += k * l.Ambient.r;
            amb[1] += k * l.Ambient.g;
            amb[2] += k * l.Ambient.b;
            if (ndl > 0.0f) {
                dif[0] += k * ndl * l.Diffuse.r;
                dif[1] += k * ndl * l.Diffuse.g;
                dif[2] += k * ndl * l.Diffuse.b;
                if (specular) {
                    V3 h = norm(add(norm(sub(cam, p)), L));
                    float ndh = dot(nrm, h);
                    if (ndh > 0.0f) {
                        float sp = k * powf(ndh, material_.Power);
                        spc[0] += sp * l.Specular.r;
                        spc[1] += sp * l.Specular.g;
                        spc[2] += sp * l.Specular.b;
                    }
                }
            }
        }
        o->c0[0] = to_byte(me.r + ma.r * (global.r + amb[0]) + md.r * dif[0]);
        o->c0[1] = to_byte(me.g + ma.g * (global.g + amb[1]) + md.g * dif[1]);
        o->c0[2] = to_byte(me.b + ma.b * (global.b + amb[2]) + md.b * dif[2]);
        o->c0[3] = to_byte(md.a);
        o->c1[0] = to_byte(ms.r * spc[0]);
        o->c1[1] = to_byte(ms.g * spc[1]);
        o->c1[2] = to_byte(ms.b * spc[2]);
        o->c1[3] = to_byte(ms.a);

        // p and nrm are already in world space (above); the view matrix's
        // rotational part is orthonormal, so applying it directly (rather
        // than its inverse-transpose) keeps nrm's length and gives the
        // correct camera-space normal.
        V3 cam_p = xform_point(view_, p);
        V3 cam_n = f.has_normal ? xform_dir(view_, nrm) : v3(0, 0, 1);
        for (int t = 0; t < 2; t++) {
            DWORD tci = tss_[t][D3DTSS_TEXCOORDINDEX] & 0xFFFF0000u;
            DWORD flags = tss_[t][D3DTSS_TEXTURETRANSFORMFLAGS];
            gen_tex_coord(tci, coord_set[t], flags, tex_[t], f, vtx, cam_p, cam_n, t ? o->t1 : o->t0);
        }
    }
}

// Texture coordinate generation/transform for unlit (or pretransformed)
// vertices: position and colors pass straight through, only t0/t1 are
// computed on the CPU.
void Device::transform_tex_vertices(const FvfInfo &f, const uint8_t *src, UINT stride, UINT first,
                                     UINT count, const int coord_set[2], bool stage1_active,
                                     TexCpuVertex *out)
{
    D3DMATRIX wv;
    multiply(world_, view_, &wv);
    float nm[9];
    bool have_nm = !f.rhw && normal_matrix(wv, nm);

    DWORD tci[2] = { tss_[0][D3DTSS_TEXCOORDINDEX] & 0xFFFF0000u,
                     tss_[1][D3DTSS_TEXCOORDINDEX] & 0xFFFF0000u };
    DWORD flags[2] = { tss_[0][D3DTSS_TEXTURETRANSFORMFLAGS], tss_[1][D3DTSS_TEXTURETRANSFORMFLAGS] };
    if (f.rhw) {
        // Pretransformed vertices have no meaningful camera space; only
        // pass-through coordinates apply.
        tci[0] = tci[1] = D3DTSS_TCI_PASSTHRU;
    }

    for (UINT n = 0; n < count; n++) {
        const uint8_t *vtx = src + (size_t)(first + n) * stride;
        TexCpuVertex *o = &out[n];

        if (f.rhw)
            memcpy(&o->x, vtx, 16);
        else {
            memcpy(&o->x, vtx, 12);
            o->w = 1.0f;
        }
        if (f.has_diffuse)
            memcpy(o->c0, vtx + f.diffuse, 4);
        else
            memset(o->c0, 0xff, 4);
        if (f.has_specular)
            memcpy(o->c1, vtx + f.specular, 4);
        else
            memset(o->c1, 0, 4);

        V3 cam_p = v3(0, 0, 0), cam_n = v3(0, 0, 1);
        if (!f.rhw) {
            V3 p;
            memcpy(&p, vtx, 12);
            cam_p = xform_point(wv, p);
            if (f.has_normal) {
                V3 raw;
                memcpy(&raw, vtx + f.normal, 12);
                cam_n = have_nm ? v3(raw.x * nm[0] + raw.y * nm[3] + raw.z * nm[6],
                                     raw.x * nm[1] + raw.y * nm[4] + raw.z * nm[7],
                                     raw.x * nm[2] + raw.y * nm[5] + raw.z * nm[8])
                                : xform_dir(wv, raw);
                if (rs_[D3DRS_NORMALIZENORMALS])
                    cam_n = norm(cam_n);
            }
        }

        gen_tex_coord(tci[0], coord_set[0], flags[0], tex_[0], f, vtx, cam_p, cam_n, o->t0);
        if (stage1_active)
            gen_tex_coord(tci[1], coord_set[1], flags[1], tex_[1], f, vtx, cam_p, cam_n, o->t1);
        else
            o->t1[0] = o->t1[1] = 0.0f;
    }
}

// ---- Drawing --------------------------------------------------------------------------------

HRESULT Device::draw(D3DPRIMITIVETYPE type, UINT prims, const uint8_t *vdata, size_t vsize, vr_buffer *vb,
                     UINT stride, UINT base_vertex, UINT vcount, const uint8_t *idata, vr_buffer *ib,
                     D3DFORMAT ifmt, size_t ib_offset, UINT min_index)
{
    static const vr_primitive prim_map[] = { VR_PRIM_TRIANGLE_LIST, VR_PRIM_POINT_LIST,
                                             VR_PRIM_LINE_LIST, VR_PRIM_LINE_STRIP,
                                             VR_PRIM_TRIANGLE_LIST, VR_PRIM_TRIANGLE_STRIP,
                                             VR_PRIM_TRIANGLE_FAN };
    FvfInfo f;
    vr_render_state rs;
    vr_vertex_layout layout;
    vr_draw_desc d;
    D3DMATRIX wv, wvp;
    int coord_set[2];
    UINT count = vertex_count(type, prims);

    if (type < D3DPT_POINTLIST || type > D3DPT_TRIANGLEFAN || !decode_fvf(fvf_, &f) || stride < f.stride)
        return D3DERR_INVALIDCALL;
    if (!count)
        return D3D_OK;
    if (((uint64_t)base_vertex + vcount) * stride > (uint64_t)vsize)
        return D3DERR_INVALIDCALL;
    build_state(f, &rs, coord_set);

    memset(&d, 0, sizeof(d));
    d.primitive = prim_map[type];
    d.state = &rs;
    d.screen_scale[0] = scale_x_;
    d.screen_scale[1] = scale_y_;
    /* D3D pixel centres are at integer coordinates; vr_gfx's are at +0.5.
     * Pre-transformed vertices get the exact mapping (half a virtual pixel)
     * so 2D quads cover whole scaled pixels. Transformed geometry gets half
     * a real pixel, which keeps viewport edges fully covered when scaling;
     * both are the same at 1:1. */
    {
        bool rhw = (fvf_ & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW;
        d.screen_offset[0] = rhw ? 0.5f * scale_x_ : 0.5f;
        d.screen_offset[1] = rhw ? 0.5f * scale_y_ : 0.5f;
    }
    multiply(world_, view_, &wv);
    multiply(wv, proj_, &wvp);
    d.transform = &wvp.m[0][0];

    bool lit = rs_[D3DRS_LIGHTING] && !f.rhw;
    if (lit) {
        // Light the referenced range into a temporary array and draw that.
        UINT first = idata ? min_index : 0;
        UINT n = idata ? vcount - min_index : count;
        lit_.resize(n);
        light_vertices(f, vdata + (size_t)base_vertex * stride, stride, first, n, coord_set, lit_.data());
        layout.count = 4;
        layout.stride = sizeof(LitVertex);
        layout.attrs[0] = { VR_ATTR_POSITION, VR_ATTR_FLOAT3, offsetof(LitVertex, x) };
        layout.attrs[1] = { VR_ATTR_COLOR0, VR_ATTR_UBYTE4_RGBA, offsetof(LitVertex, c0) };
        layout.attrs[2] = { VR_ATTR_COLOR1, VR_ATTR_UBYTE4_RGBA, offsetof(LitVertex, c1) };
        layout.attrs[3] = { VR_ATTR_TEXCOORD0, VR_ATTR_FLOAT2, offsetof(LitVertex, t0) };
        layout.attrs[4] = { VR_ATTR_TEXCOORD1, VR_ATTR_FLOAT2, offsetof(LitVertex, t1) };
        layout.count = 5;
        d.layout = &layout;
        d.vertex_data = lit_.data();
        d.vertex_count = n;
        if (idata) {
            remap_.resize(count);
            for (UINT i = 0; i < count; i++) {
                uint32_t v;
                if (ifmt == D3DFMT_INDEX32) {
                    memcpy(&v, idata + 4 * (size_t)i, 4);
                } else {
                    uint16_t s;
                    memcpy(&s, idata + 2 * (size_t)i, 2);
                    v = s;
                }
                if (v < min_index || v - min_index >= n)
                    return D3DERR_INVALIDCALL;
                remap_[i] = v - min_index;
            }
            d.index_data = remap_.data();
            d.index_type = VR_INDEX_32;
            d.index_count = count;
        }
        return vr_gfx_draw(&d) == VR_OK ? D3D_OK : D3DERR_INVALIDCALL;
    }

    bool stage1_active = rs.stages[1].color_op != VR_TOP_DISABLE;
    bool need_tex_cpu = stage_needs_tex_cpu(0) || (stage1_active && stage_needs_tex_cpu(1));
    if (need_tex_cpu) {
        // Generate/transform texture coordinates for the referenced range
        // into a temporary array and draw that; position and colors pass
        // through unchanged (no lighting is active here).
        UINT first = idata ? min_index : 0;
        UINT n = idata ? vcount - min_index : count;
        tex_lit_.resize(n);
        transform_tex_vertices(f, vdata + (size_t)base_vertex * stride, stride, first, n, coord_set,
                               stage1_active, tex_lit_.data());
        layout.count = 0;
        layout.stride = sizeof(TexCpuVertex);
        layout.attrs[layout.count++] = { f.rhw ? VR_ATTR_POSITION_T : VR_ATTR_POSITION,
                                         f.rhw ? VR_ATTR_FLOAT4 : VR_ATTR_FLOAT3,
                                         offsetof(TexCpuVertex, x) };
        if (f.has_diffuse)
            layout.attrs[layout.count++] = { VR_ATTR_COLOR0, VR_ATTR_UBYTE4_BGRA,
                                             offsetof(TexCpuVertex, c0) };
        if (f.has_specular)
            layout.attrs[layout.count++] = { VR_ATTR_COLOR1, VR_ATTR_UBYTE4_BGRA,
                                             offsetof(TexCpuVertex, c1) };
        layout.attrs[layout.count++] = { VR_ATTR_TEXCOORD0, VR_ATTR_FLOAT2, offsetof(TexCpuVertex, t0) };
        if (stage1_active)
            layout.attrs[layout.count++] = { VR_ATTR_TEXCOORD1, VR_ATTR_FLOAT2,
                                             offsetof(TexCpuVertex, t1) };
        d.layout = &layout;
        d.vertex_data = tex_lit_.data();
        d.vertex_count = n;
        if (idata) {
            remap_.resize(count);
            for (UINT i = 0; i < count; i++) {
                uint32_t v;
                if (ifmt == D3DFMT_INDEX32) {
                    memcpy(&v, idata + 4 * (size_t)i, 4);
                } else {
                    uint16_t s;
                    memcpy(&s, idata + 2 * (size_t)i, 2);
                    v = s;
                }
                if (v < min_index || v - min_index >= n)
                    return D3DERR_INVALIDCALL;
                remap_[i] = v - min_index;
            }
            d.index_data = remap_.data();
            d.index_type = VR_INDEX_32;
            d.index_count = count;
        }
        return vr_gfx_draw(&d) == VR_OK ? D3D_OK : D3DERR_INVALIDCALL;
    }

    // Unlit: describe the application's vertices directly.
    layout.count = 0;
    layout.stride = stride;
    layout.attrs[layout.count++] = { f.rhw ? VR_ATTR_POSITION_T : VR_ATTR_POSITION,
                                     f.rhw ? VR_ATTR_FLOAT4 : VR_ATTR_FLOAT3, 0 };
    if (f.has_diffuse)
        layout.attrs[layout.count++] = { VR_ATTR_COLOR0, VR_ATTR_UBYTE4_BGRA, f.diffuse };
    if (f.has_specular)
        layout.attrs[layout.count++] = { VR_ATTR_COLOR1, VR_ATTR_UBYTE4_BGRA, f.specular };
    for (int t = 0; t < 2; t++) {
        int set = coord_set[t];
        if (set < f.tex_count && (t == 0 || rs.stages[1].color_op != VR_TOP_DISABLE))
            layout.attrs[layout.count++] = { t ? VR_ATTR_TEXCOORD1 : VR_ATTR_TEXCOORD0,
                                             float_type(f.tex_size[set] < 2 ? 1 : 2), f.tex[set] };
    }
    d.layout = &layout;
    if (vb)
        d.vertex_buffer = vb;
    else
        d.vertex_data = vdata;
    d.base_vertex = (int32_t)base_vertex;
    d.vertex_count = vcount;
    if (idata) {
        d.index_type = ifmt == D3DFMT_INDEX32 ? VR_INDEX_32 : VR_INDEX_16;
        d.index_count = count;
        if (ib) {
            d.index_buffer = ib;
            d.index_offset = ib_offset;
        } else {
            d.index_data = idata;
        }
    }
    return vr_gfx_draw(&d) == VR_OK ? D3D_OK : D3DERR_INVALIDCALL;
}

} // namespace

IDirect3D8 *Direct3DCreate8(UINT SDKVersion)
{
    (void)SDKVersion;
    return new (std::nothrow) Direct3D();
}
