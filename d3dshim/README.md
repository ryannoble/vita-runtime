# Direct3D 8 shim

A source-compatible subset of the Direct3D 8 fixed-function pipeline, built on
`vr_gfx`. A port that already renders through `IDirect3DDevice8` can usually
keep its rendering code and link this library instead of the Windows runtime.

It is written in C++11. The interfaces are plain abstract C++ classes, not a
binary COM ABI: there is no real `IUnknown` layout, `QueryInterface` always
returns `E_NOINTERFACE`, and you must compile your code against these headers.

## Using it

```cpp
#include <d3d8.h>   // or "vr_d3d8.h"; d3d8.h just includes vr_d3d8.h

IDirect3D8 *d3d = Direct3DCreate8(D3D_SDK_VERSION);
```

```cmake
target_link_libraries(my_port PRIVATE vr_d3d8)
```

The `vr_d3d8` target links `vita_runtime` and adds `d3dshim/include` to your
include path. It is built when the CMake option `VR_BUILD_D3D8` is `ON` (the
default). Turn it off for a C-only build.

`CreateDevice` initializes `vr_gfx` if it is not already running. The
`FullScreen_PresentationInterval` field of the present parameters selects
vsync (`D3DPRESENT_INTERVAL_IMMEDIATE` turns it off). Window handles and
behavior flags are ignored.

## Resolution scaling

The Vita display is fixed at 960x544. The back-buffer size in the present
parameters is a virtual size: your code keeps working in its own coordinates
and the shim scales them to the real display.

- Viewports (`SetViewport`) and `Clear` rectangles are scaled by
  `real size / virtual size` and rounded to whole pixels.
- Pretransformed vertices (`D3DFVF_XYZRHW`) are scaled with the same factors
  when drawn (`screen_scale` in `vr_gfx`).
- Direct3D 8 puts pixel centres on integer coordinates, while `vr_gfx` samples
  at `x + 0.5`. The shim passes a `screen_offset` of +0.5 so that a D3D
  coordinate of 0 lands on the centre of pixel 0. For pretransformed vertices
  the offset is half a virtual pixel (0.5 × scale), so 2D quads cover whole
  scaled pixels. For transformed geometry it is half a real pixel, which keeps
  viewport edges covered when scaling. The two are the same at 1:1.
- A back-buffer size of 0 means "use the real size".
- `GetAdapterDisplayMode` reports 960x544 at 60 Hz, `D3DFMT_X8R8G8B8`.

The scaling is a stretch. It does not preserve aspect ratio.

## Supported

| Area | What works |
| ---- | ---------- |
| Objects | `Direct3DCreate8`, one adapter, `CreateDevice`, `Reset`, `Present`, `BeginScene`/`EndScene`, `CheckDeviceFormat` (see formats below) |
| Adapter queries | `GetAdapterIdentifier`, `GetAdapterModeCount`/`EnumAdapterModes` (8 modes: 960x544, 640x480, 800x600, 1024x768, each in `X8R8G8B8` and `R5G6B5` at 60 Hz), `GetAdapterMonitor` (a non-null opaque sentinel), `CheckDeviceType`, `CheckDepthStencilMatch`, `CheckDeviceMultiSampleType` (`D3DMULTISAMPLE_NONE` only) |
| Capabilities | `GetDeviceCaps` on `IDirect3D8` and `IDirect3DDevice8` (identical, honest fixed-function values: no programmable shaders, no stencil, two texture stages, stream 0 only), `GetDisplayMode` (960x544 at 60 Hz, `X8R8G8B8`, matching `GetAdapterDisplayMode`), `GetAvailableTextureMem`, `ValidateDevice` (always one pass) |
| Primitives | point list, line list/strip, triangle list/strip/fan; `DrawPrimitive`, `DrawIndexedPrimitive`, and the `...UP` variants; 16-bit and 32-bit indices; base vertex index |
| Vertex formats | FVF codes passed to `SetVertexShader`: `XYZ`, `XYZRHW`, `XYZB1`..`XYZB5` (weights skipped), normal, point size (skipped), diffuse, specular, up to 8 texture coordinate sets with 1, 2, 3 or 4 components |
| Buffers | vertex and index buffers (`Lock`/`Unlock` with a CPU copy; `Unlock` uploads the locked range), stream 0 only |
| Textures | 2D textures with mip chains, `LockRect`/`UnlockRect` per level, `AddDirtyRect` (validates the rectangle only; `UnlockRect` already uploaded the level), formats `A8R8G8B8`, `X8R8G8B8`, `R5G6B5`, `A1R5G5B5`, `X1R5G5B5`, `A4R4G4B4`, `L8`, `A8`, `A8L8`, `DXT1`..`DXT5` (DXT2 and DXT4 decode as DXT3 and DXT5) |
| Surfaces | `IDirect3DSurface8`, `IDirect3DTexture8::GetSurfaceLevel`, `CreateImageSurface` (a CPU-only `D3DPOOL_SYSTEMMEM` surface in any texture-compatible format), `GetBackBuffer`, `GetRenderTarget`, `GetDepthStencilSurface` (descriptor-only: report a `D3DSURFACE_DESC` but cannot be locked), `CopyRects` between texture-level and image surfaces (same format, with 4x4 block-aligned rects for DXT formats). There is no offscreen `D3DUSAGE_RENDERTARGET`/`D3DUSAGE_DEPTHSTENCIL` texture and no `SetRenderTarget`: rendering always goes to the one real back buffer |
| `UpdateTexture` | Copies from a `D3DPOOL_SYSTEMMEM` texture to a `D3DPOOL_DEFAULT` texture of the same format created by the same device: finds the source mip level whose size matches destination level 0, then copies that level and as many of the following ones as both mip chains have, uploading each through the same path as `UnlockRect` |
| Cursor, gamma ramp, resource manager | `SetCursorProperties` (fails only on a null surface), `SetCursorPosition`, `ShowCursor` (tracks and returns the visibility flag), `SetGammaRamp`/`GetGammaRamp` (stored, identity by default), `ResourceManagerDiscardBytes` — all stored/no-op stubs, since there is no real hardware cursor or gamma ramp on this target |
| Transforms | world (index 0), view, projection, texture matrices are stored; `MultiplyTransform` |
| Render states | `ZENABLE`, `ZWRITEENABLE`, `ZFUNC`, `ZBIAS`, alpha test (`ALPHATESTENABLE`, `ALPHAFUNC`, `ALPHAREF`), alpha blending (`SRCBLEND`, `DESTBLEND` including `BOTHSRCALPHA` and `BOTHINVSRCALPHA`, `BLENDOP`), `CULLMODE`, `COLORWRITEENABLE`, `SPECULARENABLE`, `TEXTUREFACTOR`, linear fog, plus the lighting states below |
| Clear | colour and depth, with optional rectangles clipped to the viewport |
| Texture stages | two stages (see limits below): colour and alpha ops `DISABLE`, `SELECTARG1/2`, `MODULATE`, `MODULATE2X/4X`, `ADD`, `ADDSIGNED`, `ADDSIGNED2X`, `SUBTRACT`, `ADDSMOOTH`, `BLENDDIFFUSEALPHA`, `BLENDTEXTUREALPHA`, `BLENDFACTORALPHA`, `BLENDCURRENTALPHA`, `DOTPRODUCT3`; arguments `DIFFUSE`, `CURRENT`, `TEXTURE`, `TFACTOR`, `SPECULAR`, with `COMPLEMENT` and `ALPHAREPLICATE`; `ADDRESSU/V` wrap, mirror, clamp; point and linear mag/min/mip filters; stages with no texture bound (see below) |
| Texture coordinate generation and transform (stages 0 and 1) | `TEXCOORDINDEX`: the set index, or the generated coordinates `TCI_CAMERASPACENORMAL`, `TCI_CAMERASPACEPOSITION`, `TCI_CAMERASPACEREFLECTIONVECTOR` (camera space = object space transformed by world * view; the normal uses its inverse transpose). `TEXTURETRANSFORMFLAGS`: `DISABLE`, `COUNT1`..`COUNT4` (multiplies the (possibly generated) coordinate, padded to a 4-vector, by the stage's `D3DTS_TEXTURE0`/`D3DTS_TEXTURE1` matrix), `PROJECTED` (divides by the last of `COUNT2`..`COUNT4` components). Computed on the CPU for both the lit and unlit vertex paths, so it needs no shader support on either backend |
| State blocks | `CreateStateBlock` (`D3DSBT_ALL`/`PIXELSTATE`/`VERTEXSTATE`), `BeginStateBlock`/`EndStateBlock`, `ApplyStateBlock`, `CaptureStateBlock`, `DeleteStateBlock` (see below) |
| Vertex shaders (declaration-only) | `CreateVertexShader`/`DeleteVertexShader` for a stream-0, fixed-function vertex declaration (no bytecode); `SetVertexShaderConstant`/`GetVertexShaderConstant`, 96 float4 registers (see below) |

### Stages with no texture bound

As in Direct3D, a stage with no texture does not sample one. If its colour op
reads `D3DTA_TEXTURE` through an argument it uses, the op becomes
`SELECTARG1(CURRENT)` for that draw; the alpha op is checked and replaced the
same way, independently. In stage 0 `CURRENT` is the diffuse colour, so an
untextured draw with the default stage states shows the vertex colour and
alpha. The whole op is replaced: `MODULATE(TEXTURE, TFACTOR)` with no texture
gives `CURRENT`, not the texture factor. The stored stage states do not change,
and `BLENDTEXTUREALPHA` whose arguments do not name the texture is left as is
(it sees an alpha of 1). `vr_gfx` used directly still samples opaque white for
a null texture.

### Lighting

When `D3DRS_LIGHTING` is `TRUE` (the Direct3D default) and the vertices are
untransformed (not `XYZRHW`), the shim lights vertices on the CPU and draws the
result. This applies to every draw call, so scenes that do not need lighting
should set `D3DRS_LIGHTING` to `FALSE`. Pretransformed vertices are never
lit.

- Light types: directional, point and spot. Lights are set with `SetLight` and must be
  enabled with `LightEnable`. At most 8 enabled lights (the lowest indices) contribute to
  any one draw call, matching `D3DCAPS8::MaxActiveLights`.
- Point and spot lights use range cut-off and the three attenuation terms. Spot
  lights use theta, phi and falloff.
- Colour terms: global ambient (`D3DRS_AMBIENT`), light ambient and diffuse,
  and specular when `D3DRS_SPECULARENABLE` is set (Blinn half vector, material
  power, camera position taken from the view matrix).
- Material colour sources: diffuse, ambient, specular and emissive may each
  come from the material or from the vertex colour 1 (diffuse) or 2 (specular)
  via `D3DRS_*MATERIALSOURCE`, when `D3DRS_COLORVERTEX` is `TRUE` and the
  vertex has that colour. Otherwise the material is used.
- `D3DRS_NORMALIZENORMALS` is honoured. Normals are transformed by the
  inverse transpose of the world matrix, as in Direct3D.
- The default material is all zeros, as in Direct3D. With the default
  `D3DRS_DIFFUSEMATERIALSOURCE` (`D3DMCS_COLOR1`), vertices with a diffuse
  colour still get it lit, while vertices without one stay black until the
  application calls `SetMaterial`.
- Only the first two texture coordinate sets referenced by stages 0 and 1 are
  passed through, and only their first two components (after any `TCI_*`
  generation and `D3DTS_TEXTURE0`/`D3DTS_TEXTURE1` transform; see Texture
  stages above).

### Reference counting

Counts follow Direct3D 8 (as checked by Wine's conformance tests):

- Every texture or buffer holds a reference to its device, so the device is
  destroyed only after its last resource is released, in any order.
- `SetTexture`, `SetStreamSource` and `SetIndices` do not change a resource's
  count. A resource released while bound stays usable and is freed when it is
  unbound or the device is destroyed. `Get*` calls return an extra reference.
- A surface from `GetSurfaceLevel` holds a reference on its owning texture
  (not the device directly), so releasing the texture first is fine: the
  surface, and the texture through it, stay alive until the surface is also
  released. A surface from `CreateImageSurface`, `GetBackBuffer`,
  `GetRenderTarget` or `GetDepthStencilSurface` holds a reference on the
  device directly, like a texture or buffer.

### State blocks

`BeginStateBlock`/`EndStateBlock` record exactly the render states, texture
stage states, transforms, viewport, material, lights (description and
enable), vertex/pixel shader handle, bound textures (stages 0..7), stream 0
vertex buffer and stride, and index buffer and base vertex index that are
explicitly set between the two calls, without changing live device state
while recording. `CreateStateBlock` instead snapshots a fixed subset of the
*current* live state:

- `D3DSBT_PIXELSTATE`: the render states `ZENABLE`, `FILLMODE`, `SHADEMODE`,
  `ZWRITEENABLE`, `ALPHATESTENABLE`, `LASTPIXEL`, `SRCBLEND`, `DESTBLEND`,
  `CULLMODE`, `ZFUNC`, `ZBIAS`, `ALPHAREF`, `ALPHAFUNC`, `DITHERENABLE`,
  `ALPHABLENDENABLE`, `FOGENABLE`, `SPECULARENABLE`, `FOGCOLOR`,
  `FOGTABLEMODE`, `FOGSTART`, `FOGEND`, `FOGDENSITY`, the stencil render
  states, `TEXTUREFACTOR`, `WRAP0`..`WRAP7`, `COLORWRITEENABLE`, `BLENDOP`;
  every texture stage state on every stage; the pixel shader handle; the
  bound texture on every stage (0..7).
- `D3DSBT_VERTEXSTATE`: the render states `LIGHTING`, `COLORVERTEX`,
  `LOCALVIEWER`, `NORMALIZENORMALS`, the four `*MATERIALSOURCE` states,
  `CLIPPING`, `CLIPPLANEENABLE`, `AMBIENT`, `FOGVERTEXMODE`,
  `RANGEFOGENABLE`, `VERTEXBLEND`, `SOFTWAREVERTEXPROCESSING`,
  `INDEXEDVERTEXBLENDENABLE`, the point size/scale/sprite states,
  `MULTISAMPLEANTIALIAS`, `MULTISAMPLEMASK`, `PATCHEDGESTYLE`,
  `PATCHSEGMENTS`, `TWEENFACTOR`, `POSITIONORDER`, `NORMALORDER`; the world,
  view, projection and all 8 texture transforms; the material; every light's
  description and enable flag; the viewport; the vertex shader handle
  (FVF or declaration handle); the stream 0 vertex buffer, stride, index
  buffer and base vertex index.
- `D3DSBT_ALL`: both of the above, plus every remaining render state and
  texture stage state slot.

`ApplyStateBlock` writes every slot the block holds back to live device
state (rebinding any captured texture, vertex buffer or index buffer).
`CaptureStateBlock` does the opposite: it refreshes the block's own slots
from current live state, without adding or removing slots. `DeleteStateBlock`
frees the token and releases any resources the block was holding; so does
destroying the device while blocks still exist. A block captured, applied or
deleted while a `BeginStateBlock`/`EndStateBlock` recording is in progress
fails with `D3DERR_INVALIDCALL`, as does ending or capturing when not
recording, beginning while already recording, or any of the token-based
calls with an unknown token.

### Declaration-only vertex shaders

`CreateVertexShader` accepts a stream-0, fixed-function vertex declaration
(`D3DVSD_STREAM(0)`, one or more `D3DVSD_REG(register, type)`, optional
`D3DVSD_SKIP`/`D3DVSD_CONST` tokens, terminated by `D3DVSD_END()`) and turns
it into an FVF code, following the same mapping `SetVertexShader` already
applies to raw FVF codes: `D3DVSDE_POSITION` (`FLOAT3`/`FLOAT4` ->
`D3DFVF_XYZ`/`XYZRHW`), `D3DVSDE_BLENDWEIGHT` (`FLOAT1`..`FLOAT4` ->
`XYZB1`..`XYZB4`), `D3DVSDE_NORMAL` (`FLOAT3`), `D3DVSDE_PSIZE` (`FLOAT1`),
`D3DVSDE_DIFFUSE`/`SPECULAR` (`D3DCOLOR`), and `D3DVSDE_TEXCOORD0`..`7`
(`FLOAT1`..`FLOAT4`, which must be a contiguous run starting at texcoord
set 0). The resulting handle has bit 0 set (no FVF has that bit) and is used
exactly like an FVF with `SetVertexShader`; `GetVertexShader` returns this
handle, not the FVF it decoded to. `DeleteVertexShader` frees it. A non-null
`pFunction` (shader bytecode), a non-zero stream, `D3DVSD_TOKEN_EXT`, or any
other unsupported register/type combination fails with `D3DERR_INVALIDCALL`
(bytecode also logs the one-time "programmable vertex shaders" warning).

`SetVertexShaderConstant`/`GetVertexShaderConstant` store 96 `float[4]`
registers, zeroed at device creation; `Register + ConstantCount` must not
exceed 96. Nothing in the fixed-function pipeline reads them yet, since
declaration-only vertex shaders have no bytecode to reference a register
from; they are plain storage for now.

## Not supported yet

Items marked "warns" log a one-time warning through `vr_log` at `VR_LOG_WARN`
the first time they are used (for example
`d3d8 shim: pixel shaders is not supported`). Everything else listed here is
silently ignored.

| Feature | Behavior |
| ------- | -------- |
| Programmable vertex shaders | Declaration-only vertex shaders (see above) work. `CreateVertexShader` with a non-null `pFunction` (bytecode), and `SetVertexShader` with a handle that is neither an FVF nor a declaration-only handle, warn and return `D3DERR_INVALIDCALL` |
| Pixel shaders | `SetPixelShader` with a nonzero handle warns and returns `D3DERR_INVALIDCALL` |
| Vertex streams other than 0 | warns, returns `D3DERR_INVALIDCALL` |
| More than two texture stages | stages after the second are dropped; warns. Textures can still be set on stages 2..7 |
| Some texture ops | `PREMODULATE`, `MODULATEALPHA_ADDCOLOR`, `MODULATECOLOR_ADDALPHA`, `MODULATEINVALPHA_ADDCOLOR`, `MODULATEINVCOLOR_ADDALPHA`, `BUMPENVMAP`, `BUMPENVMAPLUMINANCE`, and any other op not listed above fall back to `MODULATE`, with a warning. `BLENDTEXTUREALPHAPM` warns too but is drawn as plain `BLENDTEXTUREALPHA`. `D3DTA_TEMP` is treated as `CURRENT` |
| Generated texture coordinates on stages 2..7 | `TEXCOORDINDEX`'s `TCI_*` high bits are only applied for stages 0 and 1 (see below); a `TCI_*` mode this shim does not recognize warns and falls back to `TCI_PASSTHRU` |
| Exponential fog | `EXP` and `EXP2` warn; fog is off for that draw. Only linear fog works. Range-based fog and per-vertex fog are not used |
| Stencil | stencil render states are stored; enabling stencil warns and has no effect. The stencil value in `Clear` is ignored |
| Render targets and depth buffers | textures cannot be created with `D3DUSAGE_RENDERTARGET` or `D3DUSAGE_DEPTHSTENCIL`, so there are no offscreen render targets or depth-stencil surfaces, and no `SetRenderTarget`, `CreateRenderTarget` or `CreateDepthStencilSurface`. `GetBackBuffer`, `GetRenderTarget` and `GetDepthStencilSurface` return a descriptor-only surface for the one real back buffer / depth buffer; it cannot be locked or used with `CopyRects` |
| Texture kinds | no cube or volume textures, no palettised formats. `SetLOD` is a no-op and `GetLOD` returns 0 |
| Vertex blending | weights in `XYZB1`..`XYZB5` are skipped, not applied. Only world matrix 0 is available |
| Point sprites and point size | point lists draw, but `POINTSIZE*`, `POINTSCALE*` and `POINTSPRITEENABLE` are not applied |
| Fill and shade modes | wireframe and point fill, and flat shading, are not applied (always solid, Gouraud) |
| User clip planes, scissor, dithering, multisampling | not applied |
| Other | `Present` ignores its arguments, `TestCooperativeLevel` always returns `D3D_OK`, `QueryInterface` is not implemented, windowed mode and multiple adapters are not modelled |

Not every unsupported render state warns. If a port behaves differently from
Windows, check this list before looking elsewhere.

## Tests

`tests/test_d3d8.cpp` builds as `vr_d3d8_tests` when this repository is the
top-level project, and runs under `ctest` with `VR_HEADLESS=1` against the host
software rasterizer.
