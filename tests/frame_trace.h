// SPDX-License-Identifier: GPL-3.0-or-later
// Development only (build with -DFRAME_TRACE): writes what KH2 records in one frame into frame-trace.txt
// when a file frame-trace.now appears beside the game. Included at the end of plugin/overlay.c.
static FILE *trace;
static int trace_draws;
static void trace_flush(void) { if (trace && trace_draws) fprintf(trace, "  %d draws\n", trace_draws), trace_draws = 0; }
#define SAY(...) do { if (trace) trace_flush(), fprintf(trace, __VA_ARGS__); } while (0)
typedef ID3D12GraphicsCommandList CL;
static ID3D12GraphicsCommandListVtbl was;
// The game's functions on the way to a draw, outermost first, and the shader pair it uses.
static void trace_stack(void) {
    void *at[40];
    char *const base = (char *)GetModuleHandleA(NULL);
    const int n = CaptureStackBackTrace(1, 40, at, NULL);
    fprintf(trace, "draw pair=%d", *(int *)(base + 0x8a0970 + 0x60));
    for (int i = n - 1; i >= 0; --i)
        if ((char *)at[i] > base && (char *)at[i] < base + 0x57a000) fprintf(trace, " %x", (unsigned)((char *)at[i] - base));
    fputs("\n", trace);
}
static void describe(ID3D12Resource *r) {
    if (!r) { fputs("none", trace); return; }
    const D3D12_RESOURCE_DESC d = ID3D12Resource_GetDesc(r);
    fprintf(trace, "%p[%ux%u f%d s%u]", (void *)r, (unsigned)d.Width, d.Height, d.Format, d.SampleDesc.Count);
}
static void STDMETHODCALLTYPE t_draw(CL *l, UINT a, UINT b, UINT c, UINT e) { if (trace) trace_stack(); was.DrawInstanced(l, a, b, c, e); }
static void STDMETHODCALLTYPE t_drawi(CL *l, UINT a, UINT b, UINT c, INT e, UINT f) { if (trace) trace_stack(); was.DrawIndexedInstanced(l, a, b, c, e, f); }
static void STDMETHODCALLTYPE t_targets(CL *l, UINT n, const D3D12_CPU_DESCRIPTOR_HANDLE *r, BOOL s, const D3D12_CPU_DESCRIPTOR_HANDLE *z) {
    SAY("targets list=%p rtv=%llx dsv=%llx\n", (void *)l, n ? (unsigned long long)r->ptr : 0, z ? (unsigned long long)z->ptr : 0);
    was.OMSetRenderTargets(l, n, r, s, z);
}
static void STDMETHODCALLTYPE t_cleard(CL *l, D3D12_CPU_DESCRIPTOR_HANDLE h, D3D12_CLEAR_FLAGS f, FLOAT z, UINT8 s, UINT n, const D3D12_RECT *r) {
    SAY("clear depth dsv=%llx to %f rects=%u\n", (unsigned long long)h.ptr, z, n); was.ClearDepthStencilView(l, h, f, z, s, n, r);
}
static void STDMETHODCALLTYPE t_clearc(CL *l, D3D12_CPU_DESCRIPTOR_HANDLE h, const FLOAT *c, UINT n, const D3D12_RECT *r) {
    SAY("clear colour rtv=%llx\n", (unsigned long long)h.ptr); was.ClearRenderTargetView(l, h, c, n, r);
}
static void STDMETHODCALLTYPE t_resolve(CL *l, ID3D12Resource *d, UINT a, ID3D12Resource *s, UINT b, DXGI_FORMAT f) {
    if (trace) trace_flush(), fputs("resolve ", trace), describe(s), fputs(" -> ", trace), describe(d), fputs("\n", trace);
    was.ResolveSubresource(l, d, a, s, b, f);
}
static void STDMETHODCALLTYPE t_copy(CL *l, ID3D12Resource *d, ID3D12Resource *s) {
    if (trace) trace_flush(), fputs("copy ", trace), describe(s), fputs(" -> ", trace), describe(d), fputs("\n", trace);
    was.CopyResource(l, d, s);
}
static void STDMETHODCALLTYPE t_viewport(CL *l, UINT n, const D3D12_VIEWPORT *v) {
    SAY("viewport %g,%g %gx%g depth %g-%g\n", v->TopLeftX, v->TopLeftY, v->Width, v->Height, v->MinDepth, v->MaxDepth); was.RSSetViewports(l, n, v);
}
static void STDMETHODCALLTYPE t_pipe(CL *l, ID3D12PipelineState *p) { SAY("pipeline %p\n", (void *)p); was.SetPipelineState(l, p); }
static void STDMETHODCALLTYPE t_root(CL *l, ID3D12RootSignature *p) { SAY("root signature\n"); was.SetGraphicsRootSignature(l, p); }
static void STDMETHODCALLTYPE t_heaps(CL *l, UINT n, ID3D12DescriptorHeap *const *h) { SAY("heaps\n"); was.SetDescriptorHeaps(l, n, h); }
// Upload memory, learnt from a device of our own made before the game's: both have the same functions.
static struct { ID3D12Resource *r; D3D12_GPU_VIRTUAL_ADDRESS at; UINT64 bytes; } uploads[4096];
static volatile LONG upload_count;
static HRESULT (STDMETHODCALLTYPE *was_committed)(ID3D12Device *, const D3D12_HEAP_PROPERTIES *, D3D12_HEAP_FLAGS, const D3D12_RESOURCE_DESC *,
    D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE *, REFIID, void **);
static HRESULT STDMETHODCALLTYPE t_committed(ID3D12Device *v, const D3D12_HEAP_PROPERTIES *p, D3D12_HEAP_FLAGS f, const D3D12_RESOURCE_DESC *e,
    D3D12_RESOURCE_STATES s, const D3D12_CLEAR_VALUE *c, REFIID iid, void **out) {
    const HRESULT r = was_committed(v, p, f, e, s, c, iid, out);
    if (SUCCEEDED(r) && out && p->Type == D3D12_HEAP_TYPE_UPLOAD && e->Width >= 65536) {
        const LONG i = InterlockedIncrement(&upload_count) - 1;
        if (i < 4096) uploads[i].r = *out, uploads[i].at = ID3D12Resource_GetGPUVirtualAddress(uploads[i].r), uploads[i].bytes = e->Width;
    }
    return r;
}
void trace_early(void) {
    HMODULE m = LoadLibraryA("d3d12.dll");
    PFN_D3D12_CREATE_DEVICE make_device = (PFN_D3D12_CREATE_DEVICE)(void *)GetProcAddress(m, "D3D12CreateDevice");
    ID3D12Device *v = NULL;
    DWORD old;
    if (!make_device || FAILED(make_device(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&v))) return;
    if (VirtualProtect(v->lpVtbl, sizeof *v->lpVtbl, PAGE_EXECUTE_READWRITE, &old))
        was_committed = v->lpVtbl->CreateCommittedResource, v->lpVtbl->CreateCommittedResource = t_committed;
}
static void trace_constants(UINT i, D3D12_GPU_VIRTUAL_ADDRESS a) {
    if (!trace) return;
    trace_flush(), fprintf(trace, "cbv %u", i);
    for (int k = 0; k < upload_count && k < 4096; ++k) {
        float *at;
        if (a < uploads[k].at || a >= uploads[k].at + uploads[k].bytes || FAILED(ID3D12Resource_Map(uploads[k].r, 0, NULL, (void **)&at))) continue;
        at += (a - uploads[k].at) / 4;
        for (int n = i == 1 ? 12 : i == 0 ? 20 : 0; n < (i == 0 ? 36 : 16); ++n) fprintf(trace, " %.6g", at[n]);
        break;
    }
    fputs("\n", trace);
}
static void STDMETHODCALLTYPE t_cbv(CL *l, UINT i, D3D12_GPU_VIRTUAL_ADDRESS a) { trace_constants(i, a); was.SetGraphicsRootConstantBufferView(l, i, a); }
static void STDMETHODCALLTYPE t_barrier(CL *l, UINT n, const D3D12_RESOURCE_BARRIER *b) {
    for (UINT i = 0; trace && i < n; ++i) if (b[i].Type == 0) trace_flush(), fputs("barrier ", trace), describe(b[i].Transition.pResource),
        fprintf(trace, " %x->%x\n", b[i].Transition.StateBefore, b[i].Transition.StateAfter);
    was.ResourceBarrier(l, n, b);
}
static HRESULT STDMETHODCALLTYPE t_close(CL *l) { SAY("close list=%p\n", (void *)l); return was.Close(l); }
static HRESULT STDMETHODCALLTYPE t_reset(CL *l, ID3D12CommandAllocator *a, ID3D12PipelineState *p) { SAY("reset list=%p\n", (void *)l); return was.Reset(l, a, p); }

static void trace_hook(CL *list) {
    ID3D12GraphicsCommandListVtbl *t = list->lpVtbl;
    DWORD old;
    if (was.Close || !VirtualProtect(t, sizeof *t, PAGE_EXECUTE_READWRITE, &old)) return;
    was = *t;
    t->DrawInstanced = t_draw, t->DrawIndexedInstanced = t_drawi, t->OMSetRenderTargets = t_targets, t->ClearDepthStencilView = t_cleard;
    t->ClearRenderTargetView = t_clearc, t->ResolveSubresource = t_resolve, t->CopyResource = t_copy, t->RSSetViewports = t_viewport;
    t->SetPipelineState = t_pipe, t->ResourceBarrier = t_barrier, t->Close = t_close, t->Reset = t_reset, t->SetGraphicsRootSignature = t_root;
    t->SetDescriptorHeaps = t_heaps, t->SetGraphicsRootConstantBufferView = t_cbv;
}
// Called at every Present.
static void trace_frame(void *list) {
    static int left;
    if (list) trace_hook(list);
    if (trace) {
        SAY("=== present\n");
        if (--left <= 0) fclose(trace), trace = NULL;
    } else if (GetFileAttributesA("frame-trace.now") != INVALID_FILE_ATTRIBUTES) {
        DeleteFileA("frame-trace.now");
        trace = fopen("frame-trace.txt", "w"), left = 2;
    }
}
