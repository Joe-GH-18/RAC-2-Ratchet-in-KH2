// SPDX-License-Identifier: GPL-3.0-or-later
// Ratchet's picture (bridge/picture.h) in KH2's: drawn into the game's own command list after its 3D scene and before
// its HUD, each pixel at its own depth, so KH2's walls and figures hide him.
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#define WIDL_C_INLINE_WRAPPERS
#define INITGUID
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <math.h>
#include "overlay.h"

typedef HRESULT (WINAPI *Serialize)(const D3D12_ROOT_SIGNATURE_DESC *, D3D_ROOT_SIGNATURE_VERSION, ID3DBlob **, ID3DBlob **);
typedef ID3D12GraphicsCommandList List;

#define UPLOADS 4  // the GPU may still read those before
#define PARAMETERS 8
enum { COLOUR, DEPTH, FLAT, LAYERS };
static const struct { UINT width, height, offset; } layers[LAYERS] = {
    {RP_WIDTH, RP_HEIGHT, 0}, {RP_WIDTH, RP_HEIGHT, RP_DEPTH_AT}, {RP_FLAT_WIDTH, RP_FLAT_HEIGHT, RP_FLAT_AT}};

static volatile PictureHead *head;
static FILE *logfile;
static uint32_t drawn, uploaded, failed, shaded;
// His shadow, KH2 units: its radius on the floor, how dark its middle is, and the height at which it has faded most.
#define SHADOW_RADIUS 55.f
#define SHADOW_DARK .45f
#define SHADOW_FADE 500.f

// What the game has set in each of its lists. D3D12 cannot be asked, so its calls are watched.
typedef struct {
    List *list;
    ID3D12PipelineState *pipeline;
    D3D12_GPU_VIRTUAL_ADDRESS buffer[PARAMETERS];
    D3D12_GPU_DESCRIPTOR_HANDLE table[PARAMETERS];
    D3D12_VIEWPORT port;  // KH2 often leaves a small one behind, of a shadow or an effect (live)
    D3D12_RECT cut;
    SIZE_T target;        // the first render target bound, 0: none seen
    unsigned calls;       // of KH2's that came through the table since its Reset: for the log
} Set;
static Set sets[64];
static ID3D12GraphicsCommandListVtbl original, *watched;
// KH2 records its scene into a bundle (live: GetType 1), which takes viewport, scissor and render target from the
// direct list that plays it: our own RSSetViewports in it do nothing (live). The direct lists are watched as well.
static ID3D12GraphicsCommandListVtbl direct, *direct_watched;
static List *ours;          // the bundle drawn into last
static int trace_left;      // bundles played to log

// Keep old states alive for command lists still in flight when KH2 switches MSAA.
typedef struct {
    ID3D12PipelineState *world, *flat, *shade;
    int failed;
} Pipelines;

static struct {
    int state;  // 0 not made, 1 ready, -1 given up
    ID3D12Device *device;
    ID3D12RootSignature *root;
    ID3DBlob *vs, *ps, *ps_flat, *ps_shade;
    Pipelines by_samples[9];  // KH2 uses 1, 2, 4 or 8
    ID3D12Resource *picture, *upload[UPLOADS];  // each as a slot's memory
    unsigned char *memory[UPLOADS];
    ID3D12CommandAllocator *allocator[UPLOADS];
    List *list;  // ours, for the uploads
    ID3D12Fence *fence;
    HANDLE event;
    UINT64 until[UPLOADS], last;
    unsigned next;
    uint32_t number;  // of the picture in it
    PictureSlot slot;
} d;

typedef struct {
    float corner[4][4], box[4], ahead[4];
    float depth[2], plain, between;  // PictureSlot's, the depth of light, from our camera to the guest's
    float to_depth[2], nearer;
    uint32_t offset, size[2];        // of the layer
    int32_t first[2], last[2];       // its pixels that are fresh
} Constants;
_Static_assert(sizeof(Constants) == 38 * 4, "constants");

// Ratchet's draws for the bundle KH2 records its scene into, ready for where it is played.
typedef struct {
    List *bundle;
    const Pipelines *pipes;
    int ready, shadow, world, flat;
    Constants shade, constants, flat_constants;
    D3D12_VIEWPORT port;
    ID3D12RootSignature *root;  // KH2's
} Pending;
static Pending pending;
static uint32_t played_at;  // `drawn` when a bundle of ours was last seen played

// The picture is read from a plain buffer: in KH2's list a heap of our own textures did not take effect (live).
static const char shader[] =
    "cbuffer C : register(b0) { float4 corner[4], box, ahead; float2 depth; float plain, between; float2 to_depth; float nearer;"
    " uint offset; uint2 size; int2 first; int2 last; };"
    "ByteAddressBuffer data : register(t0);"
    "struct V { float4 at : SV_Position; float2 uv : TEXCOORD; float ahead : AHEAD; };"
    "V vs(uint i : SV_VertexID) { V v; v.at = corner[i]; v.uv = float2(i & 1 ? box.z : box.x, i >> 1 ? box.w : box.y); v.ahead = ahead[i]; return v; }"
    "uint place(int2 p) { p = clamp(p, first, last); return ((uint)p.y * size.x + (uint)p.x) * 4; }"
    "float4 colour(int2 p) { uint c = data.Load(offset + place(p)); return float4(c & 255, c >> 8 & 255, c >> 16 & 255, c >> 24) / 255.; }"
    "float4 smooth(float2 at, out int2 p) { at -= .5; p = (int2)floor(at); float2 f = at - p;"
    "  return lerp(lerp(colour(p), colour(p + int2(1, 0)), f.x), lerp(colour(p + int2(0, 1)), colour(p + int2(1, 1)), f.x), f.y); }"
    "float far(int2 p) { return asfloat(data.Load(DEPTH_AT + place(p))); }"
    "float4 ps(V v, out float at : SV_Depth) : SV_Target {"
    "  int2 p; float4 c = smooth(v.uv * size, p);"
    "  float z = max(max(far(p), far(p + int2(1, 0))), max(far(p + int2(0, 1)), far(p + int2(1, 1))));"
    "  float w = between + v.ahead * (z > 0 ? depth.x / (z + depth.y) : plain) - nearer;"
    "  at = saturate(to_depth.x + to_depth.y / max(w, 1e-3));"
    "  return float4(c.rgb * (1 + .5 * c.a), c.a); }"  // RC2's level is darker than KH2's rooms
    "float4 ps_flat(V v) : SV_Target { int2 p; return smooth(v.uv * size, p); }"
    // His shadow: a soft disc on KH2's floor, `plain` dark in the middle.
    "float4 ps_shade(V v) : SV_Target { float r = length(v.uv * 2 - 1); return float4(0, 0, 0, plain * smoothstep(1, .35, r)); }";

static int bad(HRESULT r, const char *what) {
    if (SUCCEEDED(r)) return 0;
    if (logfile) fprintf(logfile, "Picture: %s failed: %08lx\n", what, (unsigned long)r), fflush(logfile);
    return 1;
}

static Set *of(List *list) {
    static Set *last = sets;
    static unsigned next;
    if (last->list == list) return last;
    for (int i = 0; i < 64; ++i) if (sets[i].list == list) return last = &sets[i];
    last = &sets[next++ % 64];
    memset(last, 0, sizeof *last);
    last->list = list;
    return last;
}

static void STDMETHODCALLTYPE set_pipeline(List *l, ID3D12PipelineState *p) {
    of(l)->pipeline = p, ++of(l)->calls;
    original.SetPipelineState(l, p);
}

static void STDMETHODCALLTYPE set_buffer(List *l, UINT i, D3D12_GPU_VIRTUAL_ADDRESS at) {
    if (i < PARAMETERS) of(l)->buffer[i] = at;
    ++of(l)->calls;
    original.SetGraphicsRootConstantBufferView(l, i, at);
}

static void STDMETHODCALLTYPE set_table(List *l, UINT i, D3D12_GPU_DESCRIPTOR_HANDLE at) {
    if (i < PARAMETERS) of(l)->table[i] = at;
    ++of(l)->calls;
    original.SetGraphicsRootDescriptorTable(l, i, at);
}

static void STDMETHODCALLTYPE set_targets(List *l, UINT n, const D3D12_CPU_DESCRIPTOR_HANDLE *t, WINBOOL range,
                                          const D3D12_CPU_DESCRIPTOR_HANDLE *depth) {
    of(l)->target = n && t ? t->ptr : 0, ++of(l)->calls;
    original.OMSetRenderTargets(l, n, t, range, depth);
}

// The size of each render target, by its descriptor. KH2 draws its 3D scene into a picture of its own, which is not
// the size of its window once that was resized (live, 1095x635: Ratchet small at the top left). D3D12 cannot be asked
// what a descriptor holds, so their making is watched: from before KH2 makes its device (overlay_watch_device).
#define TARGETS 512
static struct { SIZE_T at; UINT width, height; } targets[TARGETS];
static unsigned targets_made;
static void (STDMETHODCALLTYPE *make_target)(ID3D12Device *, ID3D12Resource *, const D3D12_RENDER_TARGET_VIEW_DESC *,
                                             D3D12_CPU_DESCRIPTOR_HANDLE);
static void STDMETHODCALLTYPE made_target(ID3D12Device *device, ID3D12Resource *resource, const D3D12_RENDER_TARGET_VIEW_DESC *view,
                                          D3D12_CPU_DESCRIPTOR_HANDLE at) {
    make_target(device, resource, view, at);
    if (!resource) return;
    D3D12_RESOURCE_DESC desc;
    resource->lpVtbl->GetDesc(resource, &desc);
    const UINT mip = view && view->ViewDimension == D3D12_RTV_DIMENSION_TEXTURE2D ? view->Texture2D.MipSlice : 0;
    UINT width = (UINT)(desc.Width >> mip), height = desc.Height >> mip;
    width += !width, height += !height;
    unsigned i = 0;
    while (i < TARGETS && targets[i].at && targets[i].at != at.ptr) ++i;  // a descriptor made again: its new size
    if (i == TARGETS) i = targets_made % TARGETS;
    targets[i].at = at.ptr, targets[i].width = width, targets[i].height = height;
    if (logfile && targets_made < 256)
        fprintf(logfile, "Picture: target %u made, %llx %ux%u format %u samples %u\n", targets_made, (unsigned long long)at.ptr, width, height,
                (unsigned)desc.Format, desc.SampleDesc.Count), fflush(logfile);
    ++targets_made;
}
static int target_size(SIZE_T at, UINT *width, UINT *height) {
    for (unsigned i = 0; at && i < TARGETS && targets[i].at; ++i)
        if (targets[i].at == at) return *width = targets[i].width, *height = targets[i].height, 1;
    return 0;
}

int overlay_watch_device(void *device) {
    static ID3D12DeviceVtbl *done;
    ID3D12DeviceVtbl *t = device ? ((ID3D12Device *)device)->lpVtbl : NULL;
    DWORD old;
    if (!t || t == done || t->CreateRenderTargetView == made_target) return t != NULL;
    if (make_target && make_target != t->CreateRenderTargetView) return 0;  // another kind of device: one is enough
    if (!VirtualProtect(t, sizeof *t, PAGE_EXECUTE_READWRITE, &old)) return 0;
    make_target = t->CreateRenderTargetView, t->CreateRenderTargetView = made_target, done = t;
    VirtualProtect(t, sizeof *t, old, &old);
    return 1;
}

typedef HRESULT (WINAPI *MakeDevice)(IUnknown *, D3D_FEATURE_LEVEL, REFIID, void **);
static DWORD WINAPI watch_early(void *unused) {
    (void)unused;
    HMODULE d3d12 = LoadLibraryA("d3d12.dll");
    MakeDevice make = d3d12 ? (MakeDevice)(void *)GetProcAddress(d3d12, "D3D12CreateDevice") : NULL;
    ID3D12Device *device = NULL;
    if (!make || FAILED(make(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&device)) || !device) return 0;
    const int ok = overlay_watch_device(device);
    ID3D12Device_Release(device);
    if (logfile) fprintf(logfile, "Picture: render targets %s (%u seen)\n", ok ? "watched" : "not watched", targets_made), fflush(logfile);
    return ok;
}

int overlay_watch_early(void) {
    // On a thread of its own, not waited for: OnInit may run under the loader's lock, where it cannot start, and
    // waiting held up KH2's start (live: the guest found no bridge yet).
    HANDLE thread = CreateThread(NULL, 0, watch_early, NULL, 0, NULL);
    if (thread) CloseHandle(thread);
    return thread != NULL;
}

static void STDMETHODCALLTYPE set_viewports(List *l, UINT n, const D3D12_VIEWPORT *v) {
    if (n) of(l)->port = *v;
    ++of(l)->calls;
    original.RSSetViewports(l, n, v);
}

static void STDMETHODCALLTYPE set_scissors(List *l, UINT n, const D3D12_RECT *r) {
    if (n) of(l)->cut = *r;
    ++of(l)->calls;
    original.RSSetScissorRects(l, n, r);
}

static HRESULT STDMETHODCALLTYPE begin(List *l, ID3D12CommandAllocator *a, ID3D12PipelineState *p) {
    Set *s = of(l);
    memset(s, 0, sizeof *s);
    s->list = l, s->pipeline = p;
    return original.Reset(l, a, p);
}

static void STDMETHODCALLTYPE direct_viewports(List *l, UINT n, const D3D12_VIEWPORT *v) {
    if (n) of(l)->port = *v;
    ++of(l)->calls;
    direct.RSSetViewports(l, n, v);
}

static void STDMETHODCALLTYPE direct_scissors(List *l, UINT n, const D3D12_RECT *r) {
    if (n) of(l)->cut = *r;
    ++of(l)->calls;
    direct.RSSetScissorRects(l, n, r);
}

static void STDMETHODCALLTYPE direct_targets(List *l, UINT n, const D3D12_CPU_DESCRIPTOR_HANDLE *t, WINBOOL range,
                                             const D3D12_CPU_DESCRIPTOR_HANDLE *depth) {
    of(l)->target = n && t ? t->ptr : 0, ++of(l)->calls;
    direct.OMSetRenderTargets(l, n, t, range, depth);
}

static HRESULT STDMETHODCALLTYPE direct_begin(List *l, ID3D12CommandAllocator *a, ID3D12PipelineState *p) {
    Set *s = of(l);
    memset(s, 0, sizeof *s);
    s->list = l, s->pipeline = p;
    return direct.Reset(l, a, p);
}

static int target_size(SIZE_T at, UINT *width, UINT *height);
static void emit(List *l, const ID3D12GraphicsCommandListVtbl *fn, const Pending *p, const Set *kh2, D3D12_VIEWPORT port, D3D12_RECT cut);
static void STDMETHODCALLTYPE direct_play(List *l, ID3D12GraphicsCommandList *bundle) {
    direct.ExecuteBundle(l, bundle);
    if ((List *)bundle == ours) played_at = drawn;
    if ((List *)bundle == pending.bundle && pending.ready) {
        const Set *s = of(l);
        emit(l, &direct, &pending, of((List *)bundle), s->port, s->cut);
    }
    if (logfile && trace_left > 0) {
        --trace_left;
        const Set *s = of(l);
        UINT w = 0, h = 0;
        const int known = target_size(s->target, &w, &h);
        fprintf(logfile, "Picture: bundle %p%s played in %p: target %llx %ux%u%s, area %g,%g %gx%g, cut %ld,%ld-%ld,%ld\n",
                (void *)bundle, (List *)bundle == ours ? " (Ratchet's)" : "", (void *)l, (unsigned long long)s->target, w, h,
                known ? "" : " (size unknown)", s->port.TopLeftX, s->port.TopLeftY, s->port.Width, s->port.Height,
                s->cut.left, s->cut.top, s->cut.right, s->cut.bottom);
        fflush(logfile);
    }
}

// The direct lists' table, from a direct list of ours: KH2's are of that kind.
static void watch_direct(List *list) {
    ID3D12GraphicsCommandListVtbl *t = list->lpVtbl;
    DWORD old;
    if (direct_watched || t == watched || !VirtualProtect(t, sizeof *t, PAGE_EXECUTE_READWRITE, &old)) return;
    direct = *t, direct_watched = t;
    t->RSSetViewports = direct_viewports, t->RSSetScissorRects = direct_scissors, t->OMSetRenderTargets = direct_targets;
    t->Reset = direct_begin, t->ExecuteBundle = direct_play;
    VirtualProtect(t, sizeof *t, old, &old);
    if (logfile) fprintf(logfile, "Picture: direct lists watched (%s table)\n", t == watched ? "the bundles'" : "their own"), fflush(logfile);
}

// 1 once the game's calls have been watched for some whole frames.
static int watch(List *list) {
    static int frames;
    ID3D12GraphicsCommandListVtbl *t = list->lpVtbl;
    DWORD old;
    if (watched == t) return ++frames > 8;
    if (watched || !VirtualProtect(t, sizeof *t, PAGE_EXECUTE_READWRITE, &old)) return 0;
    original = *t, watched = t;
    if (logfile) {
        fprintf(logfile, "Picture: KH2's list is of type %d\n", (int)ID3D12GraphicsCommandList_GetType(list));
        const void *f[4] = {(void *)original.RSSetViewports, (void *)original.DrawInstanced, (void *)original.OMSetRenderTargets, (void *)t};
        const char *name[4] = {"RSSetViewports", "DrawInstanced", "OMSetRenderTargets", "table"};
        for (int i = 0; i < 4; ++i) {
            HMODULE m = NULL;
            char file[MAX_PATH] = "?";
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, f[i], &m))
                GetModuleFileNameA(m, file, sizeof file);
            fprintf(logfile, "Picture: list %s at %p in %s+%llx\n", name[i], f[i], file,
                    (unsigned long long)((const char *)f[i] - (const char *)m));
        }
        fflush(logfile);
    }
    t->SetPipelineState = set_pipeline, t->SetGraphicsRootConstantBufferView = set_buffer, t->SetGraphicsRootDescriptorTable = set_table;
    t->RSSetViewports = set_viewports, t->RSSetScissorRects = set_scissors, t->Reset = begin, t->OMSetRenderTargets = set_targets;
    VirtualProtect(t, sizeof *t, old, &old);
    return 0;
}

static ID3D12Resource *buffer(D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state) {
    const D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = RP_SLOT_BYTES, .Height = 1, .DepthOrArraySize = 1,
        .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    const D3D12_HEAP_PROPERTIES p = {.Type = heap};
    ID3D12Resource *r = NULL;
    return bad(ID3D12Device_CreateCommittedResource(d.device, &p, D3D12_HEAP_FLAG_NONE, &desc, state, NULL,
                                                    &IID_ID3D12Resource, (void **)&r), "memory") ? NULL : r;
}

static int shaders(void) {
    HMODULE compiler = LoadLibraryA("d3dcompiler_47.dll"), d3d12 = GetModuleHandleA("d3d12.dll");
    pD3DCompile compile = compiler ? (pD3DCompile)(void *)GetProcAddress(compiler, "D3DCompile") : NULL;
    Serialize serialize = d3d12 ? (Serialize)(void *)GetProcAddress(d3d12, "D3D12SerializeRootSignature") : NULL;
    if (!compile || !serialize) return bad(E_NOINTERFACE, "shader compiler"), 0;
    char depth_at[16];
    snprintf(depth_at, sizeof depth_at, "%u", RP_DEPTH_AT);
    const D3D_SHADER_MACRO macros[2] = {{"DEPTH_AT", depth_at}};
    ID3DBlob *vs = NULL, *ps = NULL, *ps_flat = NULL, *ps_shade = NULL, *root = NULL;
    if (bad(compile(shader, sizeof shader - 1, NULL, macros, NULL, "vs", "vs_5_0", 0, 0, &vs, NULL), "vertex shader")
        || bad(compile(shader, sizeof shader - 1, NULL, macros, NULL, "ps", "ps_5_0", 0, 0, &ps, NULL), "pixel shader")
        || bad(compile(shader, sizeof shader - 1, NULL, macros, NULL, "ps_flat", "ps_5_0", 0, 0, &ps_flat, NULL), "pixel shader")
        || bad(compile(shader, sizeof shader - 1, NULL, macros, NULL, "ps_shade", "ps_5_0", 0, 0, &ps_shade, NULL), "pixel shader")) return 0;
    const D3D12_ROOT_PARAMETER parameters[2] = {
        {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS, .Constants = {0, 0, sizeof(Constants) / 4}, .ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL},
        {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV, .ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL}};
    const D3D12_ROOT_SIGNATURE_DESC rd = {2, parameters, 0, NULL, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    if (bad(serialize(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &root, NULL), "root signature")
        || bad(ID3D12Device_CreateRootSignature(d.device, 0, ID3D10Blob_GetBufferPointer(root), ID3D10Blob_GetBufferSize(root),
                                                &IID_ID3D12RootSignature, (void **)&d.root), "root signature")) return 0;
    ID3D10Blob_Release(root);
    d.vs = vs, d.ps = ps, d.ps_flat = ps_flat, d.ps_shade = ps_shade;
    return 1;
}

static const Pipelines *pipelines(unsigned samples) {
    if (!samples || samples > 8 || (samples & (samples - 1))) return NULL;
    Pipelines *pipes = &d.by_samples[samples];
    if (pipes->failed) return NULL;
    if (pipes->world) return pipes;
    ID3DBlob *vs = d.vs, *ps = d.ps, *ps_flat = d.ps_flat, *ps_shade = d.ps_shade;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p = {.pRootSignature = d.root,
        .VS = {ID3D10Blob_GetBufferPointer(vs), ID3D10Blob_GetBufferSize(vs)},
        .PS = {ID3D10Blob_GetBufferPointer(ps), ID3D10Blob_GetBufferSize(ps)},
        .SampleMask = ~0u, .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE, .DepthClipEnable = TRUE},
        .DepthStencilState = {.DepthEnable = TRUE, .DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO, .DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL},
        .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, .NumRenderTargets = 1, .RTVFormats = {DXGI_FORMAT_B8G8R8A8_UNORM},
        .DSVFormat = DXGI_FORMAT_D32_FLOAT_S8X24_UINT, .SampleDesc = {samples, 0}};  // KH2's formats, always
    p.BlendState.RenderTarget[0] = (D3D12_RENDER_TARGET_BLEND_DESC){.BlendEnable = TRUE,  // colour already times alpha
        .SrcBlend = D3D12_BLEND_ONE, .DestBlend = D3D12_BLEND_INV_SRC_ALPHA, .BlendOp = D3D12_BLEND_OP_ADD,
        .SrcBlendAlpha = D3D12_BLEND_ZERO, .DestBlendAlpha = D3D12_BLEND_ONE, .BlendOpAlpha = D3D12_BLEND_OP_ADD,
        .LogicOp = D3D12_LOGIC_OP_NOOP, .RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL};
    int ok = !bad(ID3D12Device_CreateGraphicsPipelineState(d.device, &p, &IID_ID3D12PipelineState, (void **)&pipes->world), "pipeline");
    // The shadow's depth comes from its corners: tested against KH2's floor, behind what stands in front of it.
    p.PS = (D3D12_SHADER_BYTECODE){ID3D10Blob_GetBufferPointer(ps_shade), ID3D10Blob_GetBufferSize(ps_shade)};
    ok = ok && !bad(ID3D12Device_CreateGraphicsPipelineState(d.device, &p, &IID_ID3D12PipelineState, (void **)&pipes->shade), "pipeline");
    p.PS = (D3D12_SHADER_BYTECODE){ID3D10Blob_GetBufferPointer(ps_flat), ID3D10Blob_GetBufferSize(ps_flat)};
    p.DepthStencilState.DepthEnable = FALSE;
    ok = ok && !bad(ID3D12Device_CreateGraphicsPipelineState(d.device, &p, &IID_ID3D12PipelineState, (void **)&pipes->flat), "pipeline");
    pipes->failed = !ok;
    if (logfile) fprintf(logfile, "Picture: %ux MSAA pipelines %s\n", samples, ok ? "ready" : "failed"), fflush(logfile);
    return ok ? pipes : NULL;
}

static int make(const Scene *scene) {
    ID3D12Device *device = d.device = scene->device;
    ID3D12Device_AddRef(device);
    if (!shaders()) return 0;
    if (!(d.picture = buffer(D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON))) return 0;
    for (int i = 0; i < UPLOADS; ++i) {
        d.upload[i] = buffer(D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        if (!d.upload[i] || bad(ID3D12Device_CreateCommandAllocator(device, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator,
                                                                    (void **)&d.allocator[i]), "allocator")
            || bad(ID3D12Resource_Map(d.upload[i], 0, NULL, (void **)&d.memory[i]), "map")) return 0;
    }
    if (bad(ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, d.allocator[0], NULL, &IID_ID3D12GraphicsCommandList,
                                           (void **)&d.list), "list")
        || bad(ID3D12GraphicsCommandList_Close(d.list), "list")) return 0;
    watch_direct(d.list);
    d.event = CreateEventW(NULL, FALSE, FALSE, NULL);
    return d.event && !bad(ID3D12Device_CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&d.fence), "fence");
}

static float dot(const float *a, const float *b) { return a[0]*b[0] + a[1]*b[1] + a[2]*b[2]; }

// KH2's camera as forward, right and up. 0 when it has none.
static int basis(const View *view, float f[3], float r[3], float u[3]) {
    for (int i = 0; i < 3; ++i) f[i] = view->target[i] - view->eye[i];
    const float length = sqrtf(dot(f, f)), flat = sqrtf(f[0]*f[0] + f[2]*f[2]);
    if (!(length > 0) || !(flat > 1e-3f * length) || !(view->zoom[0] > 0) || !(view->zoom[1] > 0)) return 0;
    for (int i = 0; i < 3; ++i) f[i] /= length;
    // Up is -y. right = forward x up, up = right x forward.
    r[0] = f[2], r[1] = 0, r[2] = -f[0];
    const float n = sqrtf(dot(r, r));
    r[0] /= n, r[2] /= n;
    u[0] = r[1]*f[2] - r[2]*f[1], u[1] = r[2]*f[0] - r[0]*f[2], u[2] = r[0]*f[1] - r[1]*f[0];
    return 1;
}

int overlay_ground(const View *view, const float centre[3], float radius, float clip[4][4]) {
    float f[3], r[3], u[3], most = 0;
    if (!basis(view, f, r, u) || !(radius > 0)) return 0;
    for (int c = 0; c < 4; ++c) {
        const float p[3] = {centre[0] + (c & 1 ? radius : -radius) - view->eye[0], centre[1] - view->eye[1],
                            centre[2] + (c & 2 ? radius : -radius) - view->eye[2]};
        const float w = dot(p, f);
        clip[c][0] = view->zoom[0] * dot(p, r), clip[c][1] = view->zoom[1] * dot(p, u);
        clip[c][2] = view->depth[0] * w + view->depth[1], clip[c][3] = w;  // z / w is KH2's depth
        most = fmaxf(most, w);
    }
    return most > 0;
}

int overlay_corners(const View *view, const PictureSlot *slot, const float box[4], float clip[4][4], float ahead[4]) {
    float f[3], r[3], u[3];
    if (!basis(view, f, r, u) || !(slot->distance > 0)) return 0;
    float most = 0;
    for (int c = 0; c < 4; ++c) {
        const float x = 2 * box[c & 1 ? 2 : 0] - 1, y = 2 * box[c & 2 ? 3 : 1] - 1;
        float p[3], ray[3];
        for (int i = 0; i < 3; ++i) {
            const float at = slot->centre[i] + x * slot->right[i] + y * slot->up[i];
            p[i] = at - view->eye[i], ray[i] = (at - slot->eye[i]) / slot->distance;
        }
        ahead[c] = dot(ray, f);
        clip[c][0] = view->zoom[0] * dot(p, r), clip[c][1] = view->zoom[1] * dot(p, u);
        clip[c][2] = 0, clip[c][3] = dot(p, f);
        most = fmaxf(most, clip[c][3]);
    }
    return most > 0;  // corners behind a close camera are cut off by the GPU
}

static void copy_box(unsigned char *to, const unsigned char *from, int layer, PictureBox b) {
    const size_t pitch = layers[layer].width * 4;
    for (unsigned y = b.bottom; y < b.top; ++y) {
        const size_t at = layers[layer].offset + y * pitch + b.left * 4;
        memcpy(to + at, from + at, (b.right - b.left) * 4);
    }
}

static int box_ok(PictureBox b, int layer) {
    return b.left <= b.right && b.right <= layers[layer].width && b.bottom <= b.top && b.top <= layers[layer].height;
}

// The newest whole picture into upload memory. 0 when there is no newer one.
static int take(unsigned char *to) {
    for (int tries = 0; tries < 2; ++tries) {
        const uint32_t number = head->latest;
        if (number == 0 || number == d.number) return 0;
        const volatile PictureSlot *slot = &head->slot[number % RP_SLOTS];
        MemoryBarrier();
        if (slot->number != number) continue;
        PictureSlot s;
        memcpy(&s, (const void *)slot, sizeof s);
        if (!box_ok(s.world, COLOUR) || !box_ok(s.flat, FLAT)) continue;
        const unsigned char *from = (const unsigned char *)head + RP_HEAD + (number % RP_SLOTS) * (size_t)RP_SLOT_BYTES;
        copy_box(to, from, COLOUR, s.world), copy_box(to, from, DEPTH, s.world), copy_box(to, from, FLAT, s.flat);
        MemoryBarrier();
        if (slot->number != number) continue;  // written over meanwhile
        d.slot = s, d.number = number;
        return 1;
    }
    return 0;
}

// The newest picture into the GPU's memory, by a list of our own. It runs before the game's, which is not sent yet.
static void upload(ID3D12CommandQueue *queue) {
    const unsigned i = d.next;
    if (head->latest == d.number) return;
    if (ID3D12Fence_GetCompletedValue(d.fence) < d.until[i]) {
        ID3D12Fence_SetEventOnCompletion(d.fence, d.until[i], d.event);
        if (WaitForSingleObject(d.event, 100) != WAIT_OBJECT_0) {
            if (failed++ < 3) bad(E_PENDING, "waiting for the GPU");
            return;
        }
    }
    if (!take(d.memory[i])) return;
    HRESULT r = ID3D12CommandAllocator_Reset(d.allocator[i]);
    if (SUCCEEDED(r)) r = ID3D12GraphicsCommandList_Reset(d.list, d.allocator[i], NULL);  // its own table: not that of KH2's lists (live)
    if (FAILED(r)) {
        if (failed++ < 3) bad(r, "starting an upload");
        return;
    }
    for (int k = 0; k < LAYERS; ++k) {  // a buffer takes and loses its states by itself
        const PictureBox b = k == FLAT ? d.slot.flat : d.slot.world;
        const UINT64 row = layers[k].width * 4, at = layers[k].offset + b.bottom * row;
        if (b.top > b.bottom) ID3D12GraphicsCommandList_CopyBufferRegion(d.list, d.picture, at, d.upload[i], at, (b.top - b.bottom) * row);
    }
    if (FAILED(r = ID3D12GraphicsCommandList_Close(d.list))) {
        if (failed++ < 3) bad(r, "an upload");
        return;
    }
    ID3D12CommandQueue_ExecuteCommandLists(queue, 1, (ID3D12CommandList *const *)&d.list);
    ID3D12CommandQueue_Signal(queue, d.fence, d.until[i] = ++d.last);
    d.next = (i + 1) % UPLOADS;
    ++uploaded;
}

static void quad(List *list, const ID3D12GraphicsCommandListVtbl *fn, ID3D12PipelineState *pipeline, const Constants *c) {
    fn->SetPipelineState(list, pipeline);
    fn->SetGraphicsRoot32BitConstants(list, 0, sizeof *c / 4, c, 0);
    fn->DrawInstanced(list, 4, 1, 0, 0);
}

static void part_of(Constants *c, PictureBox b, int layer) {
    const UINT w = layers[layer].width, h = layers[layer].height;
    c->offset = layers[layer].offset, c->size[0] = w, c->size[1] = h;
    c->first[0] = b.left, c->first[1] = b.bottom, c->last[0] = b.right - 1, c->last[1] = b.top - 1;
    c->box[0] = (float)b.left / w, c->box[1] = (float)b.bottom / h, c->box[2] = (float)b.right / w, c->box[3] = (float)b.top / h;
}

// Records Ratchet's draws into a list, with the functions of its kind, then puts back what KH2 had set: `kh2` (its
// pipeline and root arguments, as they were seen) and its area, if seen.
static void emit(List *l, const ID3D12GraphicsCommandListVtbl *fn, const Pending *p, const Set *kh2, D3D12_VIEWPORT port, D3D12_RECT cut) {
    const D3D12_VIEWPORT ours = p->port;
    const D3D12_RECT clip = {(LONG)ours.TopLeftX, (LONG)ours.TopLeftY, (LONG)ceilf(ours.TopLeftX + ours.Width),
                             (LONG)ceilf(ours.TopLeftY + ours.Height)};
    fn->RSSetViewports(l, 1, &ours);
    fn->RSSetScissorRects(l, 1, &clip);
    fn->SetGraphicsRootSignature(l, d.root);
    fn->SetGraphicsRootShaderResourceView(l, 1, ID3D12Resource_GetGPUVirtualAddress(d.picture));
    fn->IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    if (p->shadow) quad(l, fn, p->pipes->shade, &p->shade);
    if (p->world) quad(l, fn, p->pipes->world, &p->constants);
    if (p->flat) quad(l, fn, p->pipes->flat, &p->flat_constants);
    fn->SetGraphicsRootSignature(l, p->root);
    for (int i = 0; i < PARAMETERS; ++i) {
        if (kh2->buffer[i]) fn->SetGraphicsRootConstantBufferView(l, i, kh2->buffer[i]);
        if (kh2->table[i].ptr) fn->SetGraphicsRootDescriptorTable(l, i, kh2->table[i]);
    }
    if (kh2->pipeline) fn->SetPipelineState(l, kh2->pipeline);
    if (port.Width > 0) fn->RSSetViewports(l, 1, &port);
    if (cut.right > 0) fn->RSSetScissorRects(l, 1, &cut);
}

static BOOL CALLBACK own_window(HWND window, LPARAM found) {
    DWORD owner = 0;
    GetWindowThreadProcessId(window, &owner);
    if (owner != GetCurrentProcessId() || !IsWindowVisible(window)) return TRUE;
    *(HWND *)found = window;
    return FALSE;
}

int overlay_draw(const Scene *scene, const View *view, uint32_t request) {
    List *list = scene->list;
    overlay_watch_device(scene->device);  // if it was missed at the start
    if (!head || d.state < 0 || !scene->device || !scene->queue || !list || !scene->root || !watch(list)) return 0;
    if (!d.state) {
        d.state = make(scene) ? 1 : -1;
        if (logfile) fprintf(logfile, "Picture: %s, KH2 draws %ux%u with %u samples\n", d.state > 0 ? "ready" : "not possible",
                             scene->width, scene->height, scene->samples), fflush(logfile);
        if (d.state < 0) return 0;
    }
    const Pipelines *pipes = pipelines(scene->samples);
    if (!pipes) return 0;
    ours = list;
    upload(scene->queue);
    // An old picture is worse than none: the guest has stopped.
    if (!d.number || request - d.slot.request > 30) return 0;

    // KH2's 3D picture: 16:9 in the middle of the picture it draws into, with black bars beside or above it (live,
    // 1600x868; run, 1392x966: rows 92-873). The list here is a bundle: the area it is played with is not always that
    // (run: the whole window; live, two screens: a quarter at the top left), so Ratchet is drawn after it, in this one.
    // The picture is the render target bound, else as large as the window.
    const Set *set = of(list);
    UINT width = scene->width, height = scene->height;
    const int known = target_size(set->target, &width, &height);
    static SIZE_T told_target;
    static UINT told_width, told_height;
    if (logfile && (set->target != told_target || width != told_width || height != told_height)) {
        told_target = set->target, told_width = width, told_height = height;
        trace_left = 6;  // where the next bundles are played
        fprintf(logfile, "Picture: drawn into %ux%u (%s %llx; window %ux%u; %u targets seen)\n", width, height,
                known ? "target" : set->target ? "unknown target" : "no target seen", (unsigned long long)set->target,
                scene->width, scene->height, targets_made);
        fflush(logfile);
    }
    const float wide = fminf(width, height * 16.f / 9), high = wide * 9 / 16;
    D3D12_VIEWPORT port = {floorf((width - wide) / 2), floorf((height - high) / 2), wide, high, 0, 1};
    // For finding out, in a running KH2: `ratchet.port` beside it with "X Y WIDTH HEIGHT" draws into that area,
    // "kh2" into the one KH2 set last (if seen), "off" as usual.
    static int forced;  // 1 an area, 2 KH2's
    static D3D12_VIEWPORT force;
    if (drawn % 30 == 0 && GetFileAttributesA("ratchet.port") != INVALID_FILE_ATTRIBUTES) {
        FILE *in = fopen("ratchet.port", "r");
        char word[16] = "";
        float a[4];
        if (in && fscanf(in, "%f %f %f %f", &a[0], &a[1], &a[2], &a[3]) == 4) forced = 1, force = (D3D12_VIEWPORT){a[0], a[1], a[2], a[3], 0, 1};
        else if (in && (rewind(in), fscanf(in, "%15s", word) == 1)) forced = !strcmp(word, "kh2") ? 2 : 0;
        if (in) fclose(in);
        DeleteFileA("ratchet.port");
        if (logfile) fprintf(logfile, "Picture: area %s\n", forced == 1 ? "forced" : forced == 2 ? "KH2's" : "as usual"), fflush(logfile);
    }
    // `ratchet.window` with "WIDTH HEIGHT": KH2's window takes that size, as a desktop does it (a test without a
    // window manager, where Wine passes no resize on).
    if (drawn % 30 == 15 && GetFileAttributesA("ratchet.window") != INVALID_FILE_ATTRIBUTES) {
        FILE *in = fopen("ratchet.window", "r");
        int w = 0, h = 0;
        const int ok = in && fscanf(in, "%d %d", &w, &h) == 2;
        if (in) fclose(in);
        DeleteFileA("ratchet.window");
        HWND window = NULL;
        EnumWindows(own_window, (LPARAM)&window);
        const int done = ok && window && SetWindowPos(window, NULL, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        if (logfile) fprintf(logfile, "Picture: window to %dx%d %s\n", w, h, done ? "asked" : "not possible"), fflush(logfile);
    }
    if (forced == 1) port = force;
    else if (forced == 2 && set->port.Width > 0) port = set->port;
    if (logfile && drawn % 600 == 0) {
        fprintf(logfile, "Picture: list %p, %u of KH2's calls seen, its area %g,%g %gx%g, ours %g,%g %gx%g\n", (void *)list, set->calls,
                set->port.TopLeftX, set->port.TopLeftY, set->port.Width, set->port.Height, port.TopLeftX, port.TopLeftY, port.Width, port.Height);
        fflush(logfile);
    }
    Pending *p = &pending;
    p->ready = 0, p->pipes = pipes, p->port = port, p->root = (ID3D12RootSignature *)scene->root;
    p->constants = (Constants){.depth = {d.slot.depth[0], d.slot.depth[1]}, .plain = d.slot.distance, .nearer = 2,
                               .to_depth = {view->depth[0], view->depth[1]}};
    // His shadow first, so he stands on it. Smaller and fainter the higher he is.
    const uint32_t ground_for = head->ground_for;
    p->shadow = 0;
    if (ground_for && request - ground_for <= 30) {
        const float above = fmaxf(head->above, 0), lift = 2;  // KH2 units over the floor, against flickering in it
        const float centre[3] = {head->ground[0], head->ground[1] - lift, head->ground[2]};
        p->shade = (Constants){.plain = SHADOW_DARK * fmaxf(1 - above / SHADOW_FADE, .2f), .box = {0, 0, 1, 1}};
        p->shadow = overlay_ground(view, centre, SHADOW_RADIUS * fmaxf(1 - above / (2 * SHADOW_FADE), .5f), p->shade.corner);
    }
    p->world = 0;
    if (d.slot.world.right) {
        Constants *c = &p->constants;
        part_of(c, d.slot.world, COLOUR);
        float f[3], length = 0;
        for (int i = 0; i < 3; ++i) f[i] = view->target[i] - view->eye[i], length += f[i] * f[i];
        for (int i = 0; i < 3; ++i) c->between += (d.slot.eye[i] - view->eye[i]) * f[i] / sqrtf(length);
        p->world = overlay_corners(view, &d.slot, c->box, c->corner, c->ahead);
        if (logfile && drawn % 600 == 0) {
            fprintf(logfile, "Picture: camera %.0f,%.0f,%.0f to %.0f,%.0f,%.0f zoom %.3f %.3f; plane %.0f,%.0f,%.0f eye %.0f,%.0f,%.0f;"
                    " corners", view->eye[0], view->eye[1], view->eye[2], view->target[0], view->target[1], view->target[2],
                    view->zoom[0], view->zoom[1], d.slot.centre[0], d.slot.centre[1], d.slot.centre[2], d.slot.eye[0], d.slot.eye[1], d.slot.eye[2]);
            for (int i = 0; i < 4; ++i) fprintf(logfile, " %.3f,%.3f", c->corner[i][0] / c->corner[i][3], c->corner[i][1] / c->corner[i][3]);
            fprintf(logfile, " box %.3f,%.3f-%.3f,%.3f\n", c->box[0], c->box[1], c->box[2], c->box[3]);
            fflush(logfile);
        }
    }
    p->flat = 0;
    if (d.slot.flat.right) {
        // 4:3 in the middle, as high as the screen. What fills it all, as the quick select's shade, goes on to the sides.
        Constants *c = &p->flat_constants;
        *c = p->constants;
        part_of(c, d.slot.flat, FLAT);
        const float wide = port.Height * 4 / 3 / port.Width;
        if (c->box[0] == 0 && c->box[2] == 1 && wide < 1) c->box[0] = .5f - .5f / wide, c->box[2] = .5f + .5f / wide;
        for (int i = 0; i < 4; ++i) {
            const float at[4] = {(2 * c->box[i & 1 ? 2 : 0] - 1) * wide, 2 * c->box[i & 2 ? 3 : 1] - 1, 0, 1};
            memcpy(c->corner[i], at, sizeof at);
        }
        p->flat = 1;
    }
    // Drawn where KH2 plays this bundle (direct_play), with our own area. If no bundle of ours was seen played of
    // late, into the bundle itself as before: then in the area KH2's list has.
    const int later = direct_watched && drawn - played_at < 30;
    static int told = -1;
    if (logfile && later != told) {
        told = later;
        fprintf(logfile, "Picture: Ratchet drawn %s\n", later ? "where KH2 plays its bundle, in our area" : "in KH2's bundle, in its area");
        fflush(logfile);
    }
    if (later) {
        p->bundle = list, p->ready = 1;
    } else {
        const Set *set = of(list);
        emit(list, &original, p, set, set->port, set->cut);
    }
    if (p->shadow) ++shaded;
    ++drawn;
    return 1;
}

void overlay_start(volatile PictureHead *file, FILE *log) { head = file, logfile = log; }

void overlay_numbers(uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *e) { *a = drawn, *b = uploaded, *c = failed, *e = shaded; }
