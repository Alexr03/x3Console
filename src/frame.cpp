// The console drawn inside the game's frames, by a hook of our own on the frame's presentation.
//
// How: the DXGI factory's CreateSwapChainForHwnd is replaced in the factory's function table (one table
// for every factory of the process, so patching a factory of ours catches the runner's, and Streamline's
// own call beneath its wrapper). The swap chain it returns gets Present, Present1, ResizeBuffers and
// ResizeBuffers1 replaced the same way. In Present, while the console is up, its picture is copied to a
// texture and drawn as one rectangle over the top of the back buffer, on the queue the swap chain
// presents on. Every Direct3D 12 swap chain that presents is drawn into: with frame generation the
// runner makes more than one, and which of them shows is not ours to guess. Other mods that hook the
// same slots (x3Vice) chain: each calls what it found there.
//
// shortcut: a 10-bit back buffer is taken to be HDR10 (the runner's is); an SDR 10-bit one would show
// the console too dark. Read the swap chain's colour space if that ever happens.
#include "frame.hpp"

#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

namespace {

constexpr float kOpacity = 0.92f;
constexpr int kSlots[] = {8, 13, 22, 39}; // IDXGISwapChain's Present, ResizeBuffers; Present1; ResizeBuffers1
constexpr GUID kStreamlineInner = {0xADEC44E2, 0x61F0, 0x45C3, {0xAD, 0x9F, 0x1B, 0x37, 0x37, 0x92, 0x84, 0xFF}};
const char kShader[] = "Texture2D t : register(t0); SamplerState s : register(s0);"
                       "struct V { float4 p : SV_Position; float2 uv : TEXCOORD; };"
                       "V vs(uint id : SV_VertexID) { V o; o.uv = float2((id << 1) & 2, id & 2);"
                       " o.p = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1); return o; }"
                       "float4 ps(V i) : SV_Target { return float4(t.Sample(s, i.uv).rgb, 1); }"
                       // HDR10: sRGB to linear, to the Rec. 2020 colours, white at 200 nits, then the PQ curve.
                       "float4 ps_hdr(V i) : SV_Target { float3 c = pow(abs(t.Sample(s, i.uv).rgb), 2.2);"
                       " c = float3(dot(c, float3(0.6274, 0.3293, 0.0433)), dot(c, float3(0.0691, 0.9195, 0.0114)), dot(c, float3(0.0164, 0.0880, 0.8956))) * 0.02;"
                       " float3 p = pow(c, 0.1593017578); return float4(pow((0.8359375 + 18.8515625 * p) / (1 + 18.6875 * p), 78.84375), 1); }";

// A swap chain function table we have patched, and what was in each slot.
struct Table {
    void** table;
    void* was[4];
};
Table g_tables[8];
void* g_create_was = nullptr;

// The picture, from the console's thread.
std::mutex g_picture_lock;
std::vector<unsigned> g_picture;
int g_width = 0, g_height = 0, g_game_height = 0;
bool g_fresh = false;

// The swap chains seen and everything made to draw into one. All under g_gpu_lock.
std::mutex g_gpu_lock;
struct Chain {
    IDXGISwapChain* chain; // not held: a key to know it by
    ID3D12CommandQueue* queue;
    unsigned drawn;
};
Chain g_chains[4];
unsigned g_next_chain = 0;
ID3D12CommandQueue* g_queue = nullptr; // the one `g` was made on; held by its Chain
bool g_failed = false;
std::atomic<ULONGLONG> g_last_drawn{0}; // GetTickCount64 of the last frame the console was drawn in
std::atomic<unsigned> g_frames{0};      // drawn since the console came up
struct Gpu {
    ID3D12Device* device;
    ID3D12CommandAllocator* allocator;
    ID3D12GraphicsCommandList* list;
    ID3D12Fence* fence;
    HANDLE done;
    UINT64 sent;
    ID3D12DescriptorHeap *rtv, *srv;
    ID3D12RootSignature* root;
    ID3DBlob *vs, *ps, *ps_hdr;
    ID3D12PipelineState* pipeline;
    DXGI_FORMAT pipeline_format;
    ID3D12Resource *texture, *upload;
    int texture_width, texture_height;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT foot;
} g{};

template <class T>
void drop(T*& held)
{
    if (held)
        held->Release();
    held = nullptr;
}

bool fail(const char* what, HRESULT result)
{
    char text[160];
    std::snprintf(text, sizeof text, "drawing in the game stopped: %s gave 0x%08lX; the console goes back to its own window", what, static_cast<unsigned long>(result));
    console_log(text);
    g_failed = true;
    return false;
}
#define TRY(call)                \
    if (FAILED(result = (call))) \
        return fail(#call, result)

// Replaces a slot of a function table; returns what was there, or null if it could not be written.
void* patch(void** table, int slot, void* ours)
{
    DWORD old = 0;
    if (table[slot] == ours || !VirtualProtect(table + slot, sizeof(void*), PAGE_READWRITE, &old))
        return nullptr;
    void* const was = table[slot];
    table[slot] = ours;
    VirtualProtect(table + slot, sizeof(void*), old, &old);
    return was;
}

void* was(void* object, int which)
{
    void** const table = *static_cast<void***>(object);
    for (const Table& t : g_tables)
        if (t.table == table)
            return t.was[which];
    return nullptr;
}

// Waits until the queue has finished what we last gave it. With g_gpu_lock held.
void idle()
{
    if (g.fence && g.fence->GetCompletedValue() < g.sent && SUCCEEDED(g.fence->SetEventOnCompletion(g.sent, g.done)))
        WaitForSingleObject(g.done, 2000);
}

void drop_all()
{
    idle();
    drop(g.texture);
    drop(g.upload);
    drop(g.pipeline);
    drop(g.vs);
    drop(g.ps);
    drop(g.ps_hdr);
    drop(g.root);
    drop(g.rtv);
    drop(g.srv);
    drop(g.fence);
    drop(g.list);
    drop(g.allocator);
    drop(g.device);
    if (g.done)
        CloseHandle(g.done);
    g = {};
}

// What does not depend on the picture or the back buffer.
bool make_base()
{
    if (g.root)
        return true;
    HRESULT result;
    TRY(g_queue->GetDevice(IID_PPV_ARGS(&g.device)));
    TRY(g.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g.allocator)));
    TRY(g.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.allocator, nullptr, IID_PPV_ARGS(&g.list)));
    g.list->Close();
    TRY(g.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g.fence)));
    g.done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    TRY(g.device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&g.rtv)));
    heap = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    TRY(g.device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&g.srv)));
    TRY(D3DCompile(kShader, sizeof kShader - 1, nullptr, nullptr, nullptr, "vs", "vs_5_0", 0, 0, &g.vs, nullptr));
    TRY(D3DCompile(kShader, sizeof kShader - 1, nullptr, nullptr, nullptr, "ps", "ps_5_0", 0, 0, &g.ps, nullptr));
    TRY(D3DCompile(kShader, sizeof kShader - 1, nullptr, nullptr, nullptr, "ps_hdr", "ps_5_0", 0, 0, &g.ps_hdr, nullptr));

    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
    D3D12_ROOT_PARAMETER parameter{};
    parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameter.DescriptorTable = {1, &range};
    parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    const D3D12_ROOT_SIGNATURE_DESC signature{1, &parameter, 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ID3DBlob* blob = nullptr;
    TRY(D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr));
    result = g.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&g.root));
    blob->Release();
    return SUCCEEDED(result) || fail("CreateRootSignature", result);
}

// The texture the picture is copied to, and the buffer it is copied through, at the picture's size.
bool make_texture()
{
    if (g.texture && g.texture_width == g_width && g.texture_height == g_height)
        return true;
    drop(g.texture);
    drop(g.upload);
    HRESULT result;
    D3D12_RESOURCE_DESC texture{};
    texture.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    texture.Width = static_cast<UINT64>(g_width);
    texture.Height = static_cast<UINT>(g_height);
    texture.DepthOrArraySize = texture.MipLevels = 1;
    texture.Format = DXGI_FORMAT_B8G8R8A8_TYPELESS; // read as sRGB or not, by the back buffer
    texture.SampleDesc.Count = 1;
    D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    TRY(g.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &texture, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&g.texture)));
    UINT64 bytes = 0;
    g.device->GetCopyableFootprints(&texture, 0, 1, 0, &g.foot, nullptr, nullptr, &bytes);
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = bytes;
    buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1;
    buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    heap.Type = D3D12_HEAP_TYPE_UPLOAD;
    TRY(g.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&g.upload)));
    g.texture_width = g_width;
    g.texture_height = g_height;
    g_fresh = true;
    return true;
}

bool make_pipeline(DXGI_FORMAT format)
{
    if (g.pipeline && g.pipeline_format == format)
        return true;
    drop(g.pipeline);
    HRESULT result;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
    d.pRootSignature = g.root;
    d.VS = {g.vs->GetBufferPointer(), g.vs->GetBufferSize()};
    ID3DBlob* const ps = format == DXGI_FORMAT_R10G10B10A2_UNORM ? g.ps_hdr : g.ps;
    d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    // The picture has no transparency of its own (GDI leaves none), so one opacity is used for all of it.
    d.BlendState.RenderTarget[0] = {TRUE, FALSE, D3D12_BLEND_BLEND_FACTOR, D3D12_BLEND_INV_BLEND_FACTOR, D3D12_BLEND_OP_ADD, D3D12_BLEND_BLEND_FACTOR,
                                    D3D12_BLEND_INV_BLEND_FACTOR, D3D12_BLEND_OP_ADD, D3D12_LOGIC_OP_NOOP, D3D12_COLOR_WRITE_ENABLE_ALL};
    d.SampleMask = UINT_MAX;
    d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    d.RasterizerState.DepthClipEnable = TRUE;
    d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    d.NumRenderTargets = 1;
    d.RTVFormats[0] = format;
    d.SampleDesc.Count = 1;
    TRY(g.device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&g.pipeline)));
    g.pipeline_format = format;
    return true;
}

D3D12_RESOURCE_BARRIER turn(ID3D12Resource* what, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {what, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
    return barrier;
}

// Draws the picture over the top of the back buffer about to be shown. With g_gpu_lock and g_picture_lock held.
bool draw(Chain& chain, ID3D12Resource* target)
{
    HRESULT result;
    if (!make_base())
        return false;
    idle(); // the last frame's work is done before its memory is used again
    D3D12_RESOURCE_DESC shape = target->GetDesc();
    DXGI_FORMAT format = shape.Format; // a typeless buffer is drawn to as its plain kind
    format = format == DXGI_FORMAT_R8G8B8A8_TYPELESS       ? DXGI_FORMAT_R8G8B8A8_UNORM
             : format == DXGI_FORMAT_B8G8R8A8_TYPELESS     ? DXGI_FORMAT_B8G8R8A8_UNORM
             : format == DXGI_FORMAT_R10G10B10A2_TYPELESS  ? DXGI_FORMAT_R10G10B10A2_UNORM
             : format == DXGI_FORMAT_R16G16B16A16_TYPELESS ? DXGI_FORMAT_R16G16B16A16_FLOAT
                                                           : format;
    if (shape.SampleDesc.Count != 1 || !make_texture() || !make_pipeline(format))
        return false;

    TRY(g.allocator->Reset());
    TRY(g.list->Reset(g.allocator, g.pipeline));
    if (g_fresh) {
        unsigned char* to = nullptr;
        const D3D12_RANGE none{};
        TRY(g.upload->Map(0, &none, reinterpret_cast<void**>(&to)));
        for (int y = 0; y < g_height; ++y)
            std::memcpy(to + g.foot.Offset + static_cast<std::size_t>(y) * g.foot.Footprint.RowPitch, g_picture.data() + static_cast<std::size_t>(y) * g_width,
                        static_cast<std::size_t>(g_width) * 4);
        g.upload->Unmap(0, nullptr);
        D3D12_TEXTURE_COPY_LOCATION from{g.upload, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT}, into{g.texture, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        from.PlacedFootprint = g.foot;
        D3D12_RESOURCE_BARRIER barrier = turn(g.texture, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
        g.list->ResourceBarrier(1, &barrier);
        g.list->CopyTextureRegion(&into, 0, 0, 0, &from, nullptr);
        barrier = turn(g.texture, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        g.list->ResourceBarrier(1, &barrier);
        g_fresh = false;
    }

    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = format == DXGI_FORMAT_R16G16B16A16_FLOAT ? DXGI_FORMAT_B8G8R8A8_UNORM_SRGB : DXGI_FORMAT_B8G8R8A8_UNORM; // scRGB is linear
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Texture2D.MipLevels = 1;
    g.device->CreateShaderResourceView(g.texture, &view, g.srv->GetCPUDescriptorHandleForHeapStart());
    D3D12_RENDER_TARGET_VIEW_DESC onto{};
    onto.Format = format;
    onto.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = g.rtv->GetCPUDescriptorHandleForHeapStart();
    g.device->CreateRenderTargetView(target, &onto, rtv);

    // The picture is the game window's width; its height keeps its share of the window's.
    const LONG high = static_cast<LONG>(shape.Height * static_cast<UINT64>(g_height) / static_cast<UINT64>(g_game_height > 0 ? g_game_height : g_height));
    const D3D12_VIEWPORT port{0, 0, static_cast<float>(shape.Width), static_cast<float>(high), 0, 1};
    const D3D12_RECT cut{0, 0, static_cast<LONG>(shape.Width), high};
    const float opacity[] = {kOpacity, kOpacity, kOpacity, kOpacity};
    D3D12_RESOURCE_BARRIER barrier = turn(target, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    g.list->ResourceBarrier(1, &barrier);
    g.list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    g.list->RSSetViewports(1, &port);
    g.list->RSSetScissorRects(1, &cut);
    g.list->SetGraphicsRootSignature(g.root);
    g.list->SetDescriptorHeaps(1, &g.srv);
    g.list->SetGraphicsRootDescriptorTable(0, g.srv->GetGPUDescriptorHandleForHeapStart());
    g.list->OMSetBlendFactor(opacity);
    g.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g.list->DrawInstanced(3, 1, 0, 0);
    barrier = turn(target, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    g.list->ResourceBarrier(1, &barrier);
    TRY(g.list->Close());
    ID3D12CommandList* const lists[] = {g.list};
    g_queue->ExecuteCommandLists(1, lists);
    TRY(g_queue->Signal(g.fence, ++g.sent));
    if (!chain.drawn++) {
        char text[160];
        std::snprintf(text, sizeof text, "drawing in the game: first frame drawn on swap chain %p, %llux%u, format %d", static_cast<void*>(chain.chain), shape.Width, shape.Height,
                      static_cast<int>(shape.Format));
        console_log(text);
    }
    g_last_drawn = GetTickCount64();
    ++g_frames;
    return true;
}

// The swap chain's entry, or null. With g_gpu_lock held.
Chain* know(IDXGISwapChain* chain)
{
    for (Chain& c : g_chains)
        if (c.chain == chain)
            return &c;
    return nullptr;
}

// A swap chain was made, by `maker`: the queue it presents on, when it is Direct3D 12's (the chain cannot be asked).
void remember(IDXGISwapChain* chain, IUnknown* maker)
{
    IUnknown* inner = nullptr; // Streamline wraps the queue; this asks its wrapper for the real one
    // shortcut: whether that query adds a reference is not documented, so the inner pointer is never released: at most one reference lost per swap chain.
    if (FAILED(maker->QueryInterface(kStreamlineInner, reinterpret_cast<void**>(&inner))) || !inner)
        inner = maker;
    ID3D12CommandQueue* queue = nullptr;
    if (FAILED(inner->QueryInterface(IID_PPV_ARGS(&queue))))
        return; // Direct3D 11 or other: not the game's
    if (queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT) {
        queue->Release();
        return;
    }
    Chain* found = know(chain); // an old entry at this address was another's
    if (!found)
        found = &g_chains[g_next_chain++ % 4];
    if (found->queue && found->queue == g_queue) {
        drop_all();
        g_queue = nullptr;
    }
    drop(found->queue);
    *found = {chain, queue, 0};
    DXGI_SWAP_CHAIN_DESC shape{};
    chain->GetDesc(&shape);
    char text[200];
    std::snprintf(text, sizeof text, "drawing in the game: swap chain %p, %ux%u, format %d, %u buffers, queue %p", static_cast<void*>(chain), shape.BufferDesc.Width,
                  shape.BufferDesc.Height, static_cast<int>(shape.BufferDesc.Format), shape.BufferCount, static_cast<void*>(queue));
    console_log(text);
}

// Before a frame of a swap chain is shown.
void before_present(IDXGISwapChain* chain)
{
    std::lock_guard gpu(g_gpu_lock);
    if (g_failed)
        return;
    std::lock_guard picture(g_picture_lock);
    if (g_width <= 0 || g_height <= 0)
        return; // the console is not up: the frame is left alone
    Chain* const known = know(chain);
    if (!known)
        return;
    if (known->queue != g_queue) { // what was made belongs to another queue's device
        drop_all();
        g_queue = known->queue;
    }
    IDXGISwapChain3* chain3 = nullptr;
    ID3D12Resource* target = nullptr; // not kept past this frame: the runner resizes only when no buffer is held
    if (SUCCEEDED(chain->QueryInterface(IID_PPV_ARGS(&chain3)))) {
        if (SUCCEEDED(chain3->GetBuffer(chain3->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&target)))) {
            draw(*known, target);
            target->Release();
        }
        chain3->Release();
    }
}

HRESULT STDMETHODCALLTYPE hook_present(IDXGISwapChain* self, UINT sync, UINT flags)
{
    if (!(flags & DXGI_PRESENT_TEST))
        before_present(self);
    return static_cast<HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT)>(was(self, 0))(self, sync, flags);
}

HRESULT STDMETHODCALLTYPE hook_present1(IDXGISwapChain1* self, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters)
{
    if (!(flags & DXGI_PRESENT_TEST))
        before_present(self);
    return static_cast<HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*)>(was(self, 2))(self, sync, flags, parameters);
}

// The buffers are about to be replaced: nothing of ours may still be using them.
void before_resize(IDXGISwapChain* chain)
{
    std::lock_guard gpu(g_gpu_lock);
    (void)chain;
    idle();
}

HRESULT STDMETHODCALLTYPE hook_resize(IDXGISwapChain* self, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags)
{
    before_resize(self);
    return static_cast<HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT)>(was(self, 1))(self, count, width, height, format, flags);
}

HRESULT STDMETHODCALLTYPE hook_resize1(IDXGISwapChain3* self, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags, const UINT* masks, IUnknown* const* queues)
{
    before_resize(self);
    return static_cast<HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*, IUnknown* const*)>(was(self, 3))(
        self, count, width, height, format, flags, masks, queues);
}

// A swap chain was made: its Present and ResizeBuffers become ours.
void adopt(IDXGISwapChain1* chain, IUnknown* maker)
{
    std::lock_guard gpu(g_gpu_lock);
    g_failed = false;
    remember(chain, maker);

    void** const table = *reinterpret_cast<void***>(chain);
    void* const ours[] = {&hook_present, &hook_resize, &hook_present1, &hook_resize1};
    for (Table& t : g_tables) {
        if (t.table == table)
            break; // patched already
        if (!t.table) {
            // The slots are filled before the table is known by, so a hook never finds its slot empty.
            for (int i = 0; i < 4; ++i)
                t.was[i] = table[kSlots[i]];
            t.table = table;
            for (int i = 0; i < 4; ++i)
                patch(table, kSlots[i], ours[i]);
            break;
        }
    }
}

HRESULT STDMETHODCALLTYPE hook_create(IDXGIFactory2* self, IUnknown* maker, HWND window, const DXGI_SWAP_CHAIN_DESC1* shape, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* full,
                                      IDXGIOutput* output, IDXGISwapChain1** out)
{
    const HRESULT result =
        static_cast<HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**)>(
            g_create_was)(self, maker, window, shape, full, output, out);
    if (SUCCEEDED(result) && out && *out && maker)
        adopt(*out, maker);
    return result;
}

} // namespace

void frame_install()
{
    IDXGIFactory2* factory = nullptr;
    if (g_create_was || FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))))
        return;
    g_create_was = patch(*reinterpret_cast<void***>(factory), 15, &hook_create); // IDXGIFactory2::CreateSwapChainForHwnd
    factory->Release();
    console_log(g_create_was ? "drawing in the game: waiting for the game's swap chain" : "drawing in the game: could not hook the making of swap chains");
}

void frame_show(const void* pixels, int width, int height, int game_height)
{
    std::lock_guard picture(g_picture_lock);
    if (!pixels || width <= 0 || height <= 0) {
        if (g_width > 0) // how many frames it was in tells a console that was up and not seen from one never drawn
            console_log("drawing in the game: the console was drawn in " + std::to_string(g_frames.exchange(0)) + " frames while it was up");
        g_width = g_height = 0;
        return;
    }
    const auto* from = static_cast<const unsigned*>(pixels);
    g_picture.assign(from, from + static_cast<std::size_t>(width) * height);
    g_width = width;
    g_height = height;
    g_game_height = game_height;
    g_fresh = true;
}

bool frame_ready() { return GetTickCount64() - g_last_drawn < 400; }
