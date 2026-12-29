// SPDX-License-Identifier: GPL-3.0-or-later
// The overlay in a real D3D12 command list with a picture and a depth as KH2's, without KH2. Run by overlay_test.sh.
#include "../plugin/overlay.c"
#include <stdlib.h>

#define W 640
#define H 360
#define CHECK(x) do { HRESULT r_ = (x); if (FAILED(r_)) { printf("FAIL  %s: %08lx\n", #x, (unsigned long)r_); exit(1); } } while (0)

static ID3D12Device *device;
static ID3D12CommandQueue *queue;
static ID3D12CommandAllocator *allocator;
static ID3D12GraphicsCommandList *list;
static ID3D12DescriptorHeap *colours, *depths, *textures, *samplers;
static ID3D12Resource *target, *depth_buffer, *back_copy, *constants, *paint_of_hud;
static ID3D12RootSignature *root;
static ID3D12PipelineState *hud;
static ID3D12Fence *done;
static UINT64 count;
static int failures;

static void run(void) {
    CHECK(ID3D12GraphicsCommandList_Close(list));
    ID3D12CommandQueue_ExecuteCommandLists(queue, 1, (ID3D12CommandList **)&list);
    CHECK(ID3D12CommandQueue_Signal(queue, done, ++count));
    while (ID3D12Fence_GetCompletedValue(done) < count) Sleep(1);
    CHECK(ID3D12CommandAllocator_Reset(allocator));
    CHECK(ID3D12GraphicsCommandList_Reset(list, allocator, NULL));
}

static ID3D12Resource *resource(D3D12_HEAP_TYPE heap, D3D12_RESOURCE_DESC desc, D3D12_RESOURCE_STATES state) {
    const D3D12_HEAP_PROPERTIES p = {.Type = heap};
    ID3D12Resource *r;
    CHECK(ID3D12Device_CreateCommittedResource(device, &p, 0, &desc, state, NULL, &IID_ID3D12Resource, (void **)&r));
    return r;
}

// KH2's drawing: a small square top left. Its colour is a constant buffer's times a texture's, set before Ratchet was drawn.
static void make_hud(void) {
    static const char code[] = "cbuffer C : register(b0) { float4 c; }; Texture2D t : register(t0); SamplerState s : register(s0); float4 vs(uint i : SV_VertexID) : SV_Position {"
        "return float4(-1 + .1 * (i & 1), 1 - .1 * (i >> 1), 0, 1); } float4 ps() : SV_Target { return c * t.Sample(s, .5); }";
    pD3DCompile compile = (pD3DCompile)(void *)GetProcAddress(LoadLibraryA("d3dcompiler_47.dll"), "D3DCompile");
    ID3DBlob *vs, *ps, *rs;
    CHECK(compile(code, sizeof code - 1, NULL, NULL, NULL, "vs", "vs_5_0", 0, 0, &vs, NULL));
    CHECK(compile(code, sizeof code - 1, NULL, NULL, NULL, "ps", "ps_5_0", 0, 0, &ps, NULL));
    const D3D12_DESCRIPTOR_RANGE t = {.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV, .NumDescriptors = 1},
        w = {.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, .NumDescriptors = 1};
    const D3D12_ROOT_PARAMETER parameter[3] = {{.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV},
        {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, .DescriptorTable = {1, &t}},
        {.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, .DescriptorTable = {1, &w}}};
    const D3D12_ROOT_SIGNATURE_DESC rd = {.NumParameters = 3, .pParameters = parameter};
    CHECK(((Serialize)(void *)GetProcAddress(GetModuleHandleA("d3d12.dll"), "D3D12SerializeRootSignature"))(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &rs, NULL));
    CHECK(ID3D12Device_CreateRootSignature(device, 0, ID3D10Blob_GetBufferPointer(rs), ID3D10Blob_GetBufferSize(rs), &IID_ID3D12RootSignature, (void **)&root));
    D3D12_GRAPHICS_PIPELINE_STATE_DESC p = {.pRootSignature = root, .VS = {ID3D10Blob_GetBufferPointer(vs), ID3D10Blob_GetBufferSize(vs)},
        .PS = {ID3D10Blob_GetBufferPointer(ps), ID3D10Blob_GetBufferSize(ps)}, .SampleMask = ~0u,
        .RasterizerState = {.FillMode = D3D12_FILL_MODE_SOLID, .CullMode = D3D12_CULL_MODE_NONE},
        .PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, .NumRenderTargets = 1, .RTVFormats = {DXGI_FORMAT_B8G8R8A8_UNORM},
        .DSVFormat = DXGI_FORMAT_D32_FLOAT_S8X24_UINT, .SampleDesc = {1, 0}};
    p.BlendState.RenderTarget[0].RenderTargetWriteMask = 15;
    CHECK(ID3D12Device_CreateGraphicsPipelineState(device, &p, &IID_ID3D12PipelineState, (void **)&hud));
    const D3D12_RESOURCE_DESC b = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = 256, .Height = 1, .DepthOrArraySize = 1,
        .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    constants = resource(D3D12_HEAP_TYPE_UPLOAD, b, D3D12_RESOURCE_STATE_GENERIC_READ);
    float *c;
    CHECK(ID3D12Resource_Map(constants, 0, NULL, (void **)&c));
    c[0] = c[1] = c[3] = 1, c[2] = 0;
}

static int in_it;  // what overlay_draw said
static unsigned window_w = W, window_h = H;  // KH2's window, as it tells it: its picture is W x H all the same
// A frame as KH2's: grey, its left part (x < 300) `wall` ahead of the camera, the rest far away, Ratchet, the HUD. Returns it, BGRA.
static const unsigned char *frame(const View *view, uint32_t request, float wall) {
    static void *seen;
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(colours),
        dsv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(depths);
    const float grey[4] = {.5f, .5f, .5f, 1};
    const D3D12_VIEWPORT port = {0, 0, W, H, 0, 1};
    const D3D12_RECT all = {0, 0, W, H}, left = {0, 0, 300, H};
    ID3D12GraphicsCommandList_OMSetRenderTargets(list, 1, &rtv, FALSE, &dsv);
    ID3D12GraphicsCommandList_RSSetViewports(list, 1, &port);
    ID3D12GraphicsCommandList_RSSetScissorRects(list, 1, &all);
    ID3D12GraphicsCommandList_ClearRenderTargetView(list, rtv, grey, 0, NULL);
    ID3D12GraphicsCommandList_ClearDepthStencilView(list, dsv, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, NULL);
    ID3D12GraphicsCommandList_ClearDepthStencilView(list, dsv, D3D12_CLEAR_FLAG_DEPTH, 1 - 4 / wall, 0, 1, &left);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(list, root);
    ID3D12DescriptorHeap *both[2] = {textures, samplers};
    ID3D12GraphicsCommandList_SetDescriptorHeaps(list, 2, both);
    ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(list, 0, ID3D12Resource_GetGPUVirtualAddress(constants));
    ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(list, 1, ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(textures));
    ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(list, 2, ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(samplers));
    ID3D12GraphicsCommandList_SetPipelineState(list, hud);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D12GraphicsCommandList_DrawInstanced(list, 4, 1, 0, 0);
    const D3D12_VIEWPORT small = {0, 0, 64, 64, 0, 1};  // as an effect leaves it behind
    const D3D12_RECT small_cut = {0, 0, 64, 64};
    ID3D12GraphicsCommandList_RSSetViewports(list, 1, &small);
    ID3D12GraphicsCommandList_RSSetScissorRects(list, 1, &small_cut);
    const Scene scene = {device, queue, list, root, 1, window_w, window_h};
    in_it = view ? overlay_draw(&scene, view, request) : 0;
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D12GraphicsCommandList_DrawInstanced(list, 4, 1, 0, 0);
    const D3D12_TEXTURE_COPY_LOCATION from = {.pResource = target, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX},
        to = {.pResource = back_copy, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
              .PlacedFootprint = {0, {DXGI_FORMAT_B8G8R8A8_UNORM, W, H, 1, W * 4}}};
    D3D12_RESOURCE_BARRIER b = {.Transition = {target, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &b);
    ID3D12GraphicsCommandList_CopyTextureRegion(list, &to, 0, 0, 0, &from, NULL);
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE, b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &b);
    run();
    if (!seen) CHECK(ID3D12Resource_Map(back_copy, 0, NULL, &seen));
    return seen;
}

static void check(int ok, const char *what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what), failures += !ok; }

static void expect(const unsigned char *p, int x, int y, int r, int g, int b, const char *what) {
    p += (y * W + x) * 4;
    const int ok = abs(p[2] - r) < 4 && abs(p[1] - g) < 4 && abs(p[0] - b) < 4;
    check(ok, what);
    if (!ok) printf("      at %d,%d: %d %d %d\n", x, y, p[2], p[1], p[0]);
}

// The guest saw it from 0,0,0 along z with KH2's zoom, the plane 400 ahead. A square of +-100 in the middle, in quarters:
// bottom left red, bottom right green, top left light (dim blue, no depth), top right empty. All around is old rubbish.
// The figure is `ahead` of the camera. `flat`: the 2D layer is a half dark shade all over with white in its middle.
static void paint(volatile PictureHead *file, uint32_t number, uint32_t request, float ahead, int flat) {
    unsigned char *base = (unsigned char *)file + RP_HEAD + (number % RP_SLOTS) * (size_t)RP_SLOT_BYTES;
    const float depth[2] = {10, .001f}, z = depth[0] / ahead - depth[1];
    const unsigned x0 = RP_WIDTH * 3 / 8, x1 = RP_WIDTH * 5 / 8;  // x +-.25 of the half width 400
    const unsigned y0 = RP_HEIGHT / 2 - RP_HEIGHT * 2 / 9, y1 = RP_HEIGHT / 2 + RP_HEIGHT * 2 / 9;  // y +-.444 of 225
    for (unsigned y = 0; y < RP_HEIGHT; ++y) for (unsigned x = 0; x < RP_WIDTH; ++x) {
        unsigned char *p = base + (y * RP_WIDTH + x) * 4u;
        float *d_ = (float *)(void *)(base + RP_DEPTH_AT) + y * RP_WIDTH + x;
        if (x < x0 || x >= x1 || y < y0 || y >= y1) { memset(p, 77, 4), *d_ = 9; continue; }
        const int right = x >= RP_WIDTH / 2, top = y >= RP_HEIGHT / 2;
        p[0] = !right && !top ? 160 : 0, p[1] = right && !top ? 160 : 0, p[2] = !right && top ? 64 : 0, p[3] = top ? 0 : 255;
        *d_ = top ? 0 : z;
    }
    if (flat) for (unsigned y = 0; y < RP_FLAT_HEIGHT; ++y) for (unsigned x = 0; x < RP_FLAT_WIDTH; ++x) {
        unsigned char *p = base + RP_FLAT_AT + (y * RP_FLAT_WIDTH + x) * 4u;
        const int middle = x >= 448 && x < 576 && y >= 320 && y < 448;
        p[0] = p[1] = p[2] = middle ? 255 : 0, p[3] = middle ? 255 : 128;
    }
    PictureSlot s = {.number = number, .request = request, .centre = {0, 0, 400}, .right = {-400, 0, 0}, .up = {0, -225, 0},
        .distance = 400, .depth = {depth[0], depth[1]}, .world = {x0, y0, x1, y1}};
    if (flat) s.flat = (PictureBox){0, 0, RP_FLAT_WIDTH, RP_FLAT_HEIGHT};
    memcpy((void *)&file->slot[number % RP_SLOTS], &s, sizeof s);
    file->latest = number;
}

// Render the same picture to KH2-sized sample grids and resolve them before reading pixels.
// A 1x pipeline on an 8x attachment squeezed even the centre of the picture into the top left.
static void msaa_frame(const View *view, UINT samples) {
    D3D12_RESOURCE_DESC desc = ID3D12Resource_GetDesc(target);
    desc.SampleDesc.Count = samples;
    D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS support = {.Format = desc.Format, .SampleCount = samples};
    CHECK(ID3D12Device_CheckFeatureSupport(device, D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &support, sizeof support));
    if (!support.NumQualityLevels) { printf("skip  %ux MSAA unavailable\n", samples); return; }
    printf("      %ux MSAA\n", samples);
    ID3D12Resource *colour = resource(D3D12_HEAP_TYPE_DEFAULT, desc, D3D12_RESOURCE_STATE_RENDER_TARGET);
    desc.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT, desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    ID3D12Resource *depth = resource(D3D12_HEAP_TYPE_DEFAULT, desc, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(colours),
        dsv = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(depths);
    ID3D12Device_CreateRenderTargetView(device, colour, NULL, rtv);
    ID3D12Device_CreateDepthStencilView(device, depth, NULL, dsv);
    ID3D12GraphicsCommandList_OMSetRenderTargets(list, 1, &rtv, FALSE, &dsv);
    ID3D12GraphicsCommandList_ClearRenderTargetView(list, rtv, (const float[4]){.5f,.5f,.5f,1}, 0, NULL);
    ID3D12GraphicsCommandList_ClearDepthStencilView(list, dsv, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, NULL);
    const Scene scene = {device, queue, list, root, samples, W, H};
    check(overlay_draw(&scene, view, 19), "still visible after a sample count change");
    D3D12_RESOURCE_BARRIER barriers[] = {
        {.Transition = {colour, 0, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE}},
        {.Transition = {target, 0, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_DEST}}};
    ID3D12GraphicsCommandList_ResourceBarrier(list, 2, barriers);
    ID3D12GraphicsCommandList_ResolveSubresource(list, target, 0, colour, 0, DXGI_FORMAT_B8G8R8A8_UNORM);
    D3D12_RESOURCE_BARRIER b = {.Transition = {target, 0, D3D12_RESOURCE_STATE_RESOLVE_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &b);
    const D3D12_TEXTURE_COPY_LOCATION from = {.pResource = target, .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX},
        to = {.pResource = back_copy, .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
              .PlacedFootprint = {0, {DXGI_FORMAT_B8G8R8A8_UNORM, W, H, 1, W * 4}}};
    ID3D12GraphicsCommandList_CopyTextureRegion(list, &to, 0, 0, 0, &from, NULL);
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE, b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &b);
    run();
    void *seen = NULL;
    CHECK(ID3D12Resource_Map(back_copy, 0, NULL, &seen));
    expect(seen, 320, 180, 255, 255, 255, "HUD stays centred");
    expect(seen, 370, 220, 120, 0, 0, "world stays under the HUD at full size");
    expect(seen, 630, 350, 64, 64, 64, "HUD still covers the far edge");
    ID3D12Resource_Unmap(back_copy, 0, NULL);
    ID3D12Device_CreateRenderTargetView(device, target, NULL, rtv);
    ID3D12Device_CreateDepthStencilView(device, depth_buffer, NULL, dsv);
    ID3D12Resource_Release(colour);
    ID3D12Resource_Release(depth);
}

int main(int argc, char **argv) {
    if (argc > 1) freopen(argv[1], "w", stdout);  // proton run shows no output
    setvbuf(stdout, NULL, _IONBF, 0);
    CHECK(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&device));
    const D3D12_COMMAND_QUEUE_DESC q = {.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
    CHECK(ID3D12Device_CreateCommandQueue(device, &q, &IID_ID3D12CommandQueue, (void **)&queue));
    CHECK(ID3D12Device_CreateCommandAllocator(device, q.Type, &IID_ID3D12CommandAllocator, (void **)&allocator));
    CHECK(ID3D12Device_CreateCommandList(device, 0, q.Type, allocator, NULL, &IID_ID3D12GraphicsCommandList, (void **)&list));
    CHECK(ID3D12Device_CreateFence(device, 0, 0, &IID_ID3D12Fence, (void **)&done));
    const D3D12_DESCRIPTOR_HEAP_DESC hc = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, 0, 0}, hd = {D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, 0, 0},
        ht = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 8, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0},
        hs = {D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, 1, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    check(overlay_watch_device(device), "render targets are watched");
    CHECK(ID3D12Device_CreateDescriptorHeap(device, &hc, &IID_ID3D12DescriptorHeap, (void **)&colours));
    CHECK(ID3D12Device_CreateDescriptorHeap(device, &hd, &IID_ID3D12DescriptorHeap, (void **)&depths));
    CHECK(ID3D12Device_CreateDescriptorHeap(device, &ht, &IID_ID3D12DescriptorHeap, (void **)&textures));
    CHECK(ID3D12Device_CreateDescriptorHeap(device, &hs, &IID_ID3D12DescriptorHeap, (void **)&samplers));
    D3D12_RESOURCE_DESC rd = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D, .Width = W, .Height = H, .DepthOrArraySize = 1, .MipLevels = 1,
        .Format = DXGI_FORMAT_B8G8R8A8_UNORM, .SampleDesc = {1, 0}, .Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    target = resource(D3D12_HEAP_TYPE_DEFAULT, rd, D3D12_RESOURCE_STATE_RENDER_TARGET);
    rd.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT, rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    depth_buffer = resource(D3D12_HEAP_TYPE_DEFAULT, rd, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    ID3D12Device_CreateRenderTargetView(device, target, NULL, ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(colours));
    ID3D12Device_CreateDepthStencilView(device, depth_buffer, NULL, ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(depths));
    const D3D12_RESOURCE_DESC back = {.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = W * H * 4, .Height = 1, .DepthOrArraySize = 1,
        .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
    back_copy = resource(D3D12_HEAP_TYPE_READBACK, back, D3D12_RESOURCE_STATE_COPY_DEST);
    make_hud();
    rd.Format = DXGI_FORMAT_R8G8B8A8_UNORM, rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, rd.Width = rd.Height = 4;
    paint_of_hud = resource(D3D12_HEAP_TYPE_DEFAULT, rd, D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_CPU_DESCRIPTOR_HANDLE each = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(textures);
    for (int i = 0; i < 8; ++i, each.ptr += ID3D12Device_GetDescriptorHandleIncrementSize(device, ht.Type)) ID3D12Device_CreateShaderResourceView(device, paint_of_hud, NULL, each);
    const D3D12_SAMPLER_DESC sd = {.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT, .AddressU = 3, .AddressV = 3, .AddressW = 3};
    ID3D12Device_CreateSampler(device, &sd, ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(samplers));
    const D3D12_CPU_DESCRIPTOR_HANDLE white = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(colours);
    ID3D12Device_CreateRenderTargetView(device, paint_of_hud, NULL, white);
    ID3D12GraphicsCommandList_ClearRenderTargetView(list, white, (const float[4]){1, 1, 1, 1}, 0, NULL);
    const D3D12_RESOURCE_BARRIER seen = {.Transition = {paint_of_hud, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &seen);
    run();
    ID3D12Device_CreateRenderTargetView(device, target, NULL, white);

    volatile PictureHead *file = VirtualAlloc(NULL, RP_BYTES, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    const View v = {{0, 0, 0}, {0, 0, 100}, {1, 16 / 9.f}, {1, -4}};
    overlay_start(file, stdout);
    const float far_away = 1e6f;
    const unsigned char *p = NULL;
    for (int i = 0; i < 10; ++i) p = frame(&v, 5, far_away);
    expect(p, 280, 220, 128, 128, 128, "no picture yet, nothing drawn");
    expect(p, 10, 5, 255, 255, 0, "KH2's HUD");
    check(!in_it, "he does not count as visible");
    paint(file, 1, 5, 400, 0);
    p = frame(&v, 5, far_away);
    expect(p, 340, 220, 240, 0, 0, "bottom left, on the right of KH2's mirrored plane");
    expect(p, 280, 220, 0, 240, 0, "bottom right");
    expect(p, 340, 140, 128, 128, 192, "light is added");
    expect(p, 280, 140, 128, 128, 128, "empty part shows the game");
    expect(p, 236, 180, 128, 128, 128, "nothing beside it");
    expect(p, 244, 190, 0, 240, 0, "as wide as it should be");
    expect(p, 2, 2, 255, 255, 0, "KH2's HUD is drawn as before, with its own state");
    check(in_it, "he counts as visible");
    p = frame(&v, 5, 390);
    expect(p, 280, 220, 128, 128, 128, "a wall just before him hides him");
    expect(p, 310, 220, 0, 240, 0, "but not beside it");
    p = frame(&v, 5, 410);
    expect(p, 280, 220, 0, 240, 0, "a wall just behind him does not");
    paint(file, 2, 6, 200, 0);
    p = frame(&v, 6, 250);
    expect(p, 280, 220, 0, 240, 0, "his pixels' own depth counts: before a wall that is before his plane");
    expect(p, 340, 140, 128, 128, 192, "light beside the wall");
    paint(file, 3, 7, 600, 0);
    p = frame(&v, 7, 500);
    expect(p, 280, 220, 128, 128, 128, "and behind one that is behind his plane");
    for (int i = 4; i < 14; ++i) paint(file, i, 5 + i, 400, 0), p = frame(&v, 5 + i, far_away);
    expect(p, 340, 220, 240, 0, 0, "after ten more");
    // His shadow: the floor 200 below the camera, 400 ahead. Its middle is at 320,340, 44 pixels to each side.
    expect(p, 320, 340, 128, 128, 128, "no floor told, no shadow");
    file->ground[0] = 0, file->ground[1] = 200, file->ground[2] = 400, file->above = 0, file->ground_for = 18;
    p = frame(&v, 18, far_away);
    expect(p, 320, 340, 70, 70, 70, "a shadow under him");
    expect(p, 370, 340, 128, 128, 128, "only round him");
    expect(p, 340, 220, 240, 0, 0, "and he is still drawn");
    file->above = 1000;
    p = frame(&v, 18, far_away);
    expect(p, 320, 340, 116, 116, 116, "fainter when he is high above it");
    expect(p, 345, 340, 128, 128, 128, "and smaller");
    file->ground[0] = -55, file->above = 0;  // its middle at 276, where the wall is
    expect(frame(&v, 18, 390), 276, 340, 128, 128, 128, "a wall before the floor hides it");
    expect(frame(&v, 18, 410), 276, 340, 70, 70, 70, "one behind it does not");
    expect(frame(&v, 60, far_away), 276, 340, 128, 128, 128, "a stopped guest casts none");
    file->ground_for = 0;
    View moved = v;
    moved.eye[2] = moved.target[2] = 0, moved.eye[2] = 100, moved.target[2] = 200;  // KH2's camera has gone 100 closer
    expect(frame(&moved, 18, 290), 280, 220, 128, 128, 128, "closer camera: hidden behind a wall 290 ahead");
    expect(frame(&moved, 18, 310), 280, 220, 0, 240, 0, "closer camera: before a wall 310 ahead");
    View aside = v;
    aside.target[0] = 100;  // 45 degrees to the side: he leaves to the other edge
    p = frame(&aside, 18, far_away);
    int green = 0, red = 0;
    for (int x = 0; x < W; ++x) green += p[(240 * W + x) * 4 + 1] > 200 && p[(240 * W + x) * 4 + 2] < 50, red += p[(240 * W + x) * 4 + 2] > 200 && p[(240 * W + x) * 4 + 1] < 50;
    check(green + red > 120 && green + red < 136, "turned aside: at the edge");
    expect(p, 320, 220, 128, 128, 128, "and no longer in the middle");
    View close = aside;
    close.eye[2] = 300, close.target[2] = 400;  // one of his sides is now beside the camera
    p = frame(&close, 18, far_away);
    expect(p, 1, 1, 255, 255, 0, "close camera, one side behind it");
    paint(file, 14, 19, 400, 1);
    p = frame(&v, 19, 100);
    expect(p, 200, 300, 64, 64, 64, "quick select: KH2 is shaded");
    expect(p, 630, 350, 64, 64, 64, "to the sides of the wide screen");
    expect(p, 320, 180, 255, 255, 255, "its ring is over all");
    expect(p, 1, 1, 255, 255, 0, "under KH2's HUD");
    expect(p, 10, 5, 128, 128, 0, "which still draws into the small area it had set");
    msaa_frame(&v, 2);
    msaa_frame(&v, 4);
    msaa_frame(&v, 8);
    msaa_frame(&v, 2);
    paint(file, 15, 20, 400, 0);
    window_w = W / 2, window_h = H / 3;  // resized: KH2 still draws into its own picture
    p = frame(&v, 20, far_away);
    expect(p, 340, 220, 240, 0, 0, "a window of another size: drawn as large as KH2's picture");
    expect(p, 280, 220, 0, 240, 0, "and in its place");
    window_w = W, window_h = H;
    expect(frame(&v, 100, far_away), 340, 220, 128, 128, 128, "the guest stopped, nothing drawn");
    check(!in_it, "he counts as gone");
    uint32_t a, b, f, s;
    overlay_numbers(&a, &b, &f, &s);
    printf("      counted %u drawn, %u uploaded, %u failed\n", a, b, f);
    check(b == 15 && f == 0, "every picture uploaded once");
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), failures);  // leaving in order can hang in Proton
}
