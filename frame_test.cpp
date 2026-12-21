// The frame hook without the game: a Direct3D 12 swap chain of our own, cleared to red and presented
// with x3Console loaded. The console must be in the presented frame, the frame below it untouched, and
// Direct3D's own checking (when the debug layer is installed) must have nothing to say.
#include <windows.h>

#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_4.h>

#include <cstdio>
#include <cstdlib>

#define CHECK(what)                                           \
    if (!(what)) {                                            \
        std::printf("FAILED line %d: %s\n", __LINE__, #what); \
        std::exit(1);                                         \
    }

static ID3D12Device* device;
static ID3D12CommandQueue* queue;
static ID3D12CommandAllocator* allocator;
static ID3D12GraphicsCommandList* list;
static ID3D12Fence* fence;
static UINT64 sent;

static void run()
{
    CHECK(SUCCEEDED(list->Close()));
    ID3D12CommandList* const lists[] = {list};
    queue->ExecuteCommandLists(1, lists);
}

static void wait()
{
    const HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    CHECK(SUCCEEDED(queue->Signal(fence, ++sent)) && SUCCEEDED(fence->SetEventOnCompletion(sent, done)));
    CHECK(WaitForSingleObject(done, 5000) == WAIT_OBJECT_0);
    CloseHandle(done);
    CHECK(SUCCEEDED(allocator->Reset()) && SUCCEEDED(list->Reset(allocator, nullptr)));
}

static D3D12_RESOURCE_BARRIER turn(ID3D12Resource* what, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Transition = {what, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
    return barrier;
}

int main()
{
    constexpr int kWide = 800, kHigh = 600, kPanel = 270; // the console at its default 45% of the "game"
    SetEnvironmentVariableW(L"X3CONSOLE_DRAW_IN_GAME", L"1");
    ID3D12Debug* debug = nullptr;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
        debug->EnableDebugLayer();
    std::printf("debug layer: %s\n", debug ? "on" : "not installed");
    CHECK(LoadLibraryW(L"x3Console.dll"));
    Sleep(800); // its thread hooks the making of swap chains

    WNDCLASSW type{};
    type.lpfnWndProc = &DefWindowProcW;
    type.lpszClassName = L"x3ConsoleFrameTest";
    RegisterClassW(&type);
    const HWND window = CreateWindowExW(0, type.lpszClassName, L"", WS_POPUP, 0, 0, kWide, kHigh, nullptr, nullptr, nullptr, nullptr);
    CHECK(window);

    CHECK(SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))));
    const D3D12_COMMAND_QUEUE_DESC direct{D3D12_COMMAND_LIST_TYPE_DIRECT};
    CHECK(SUCCEEDED(device->CreateCommandQueue(&direct, IID_PPV_ARGS(&queue))));
    CHECK(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))));
    CHECK(SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, nullptr, IID_PPV_ARGS(&list))));
    CHECK(SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))));

    IDXGIFactory2* factory = nullptr;
    CHECK(SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))));
    DXGI_SWAP_CHAIN_DESC1 shape{};
    shape.Width = kWide;
    shape.Height = kHigh;
    shape.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    shape.SampleDesc.Count = 1;
    shape.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    shape.BufferCount = 2;
    shape.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL; // a presented buffer keeps its picture, to be read back
    IDXGISwapChain1* chain1 = nullptr;
    IDXGISwapChain3* chain = nullptr;
    CHECK(SUCCEEDED(factory->CreateSwapChainForHwnd(queue, window, &shape, nullptr, nullptr, &chain1)));
    CHECK(SUCCEEDED(chain1->QueryInterface(IID_PPV_ARGS(&chain))));

    // The console's panel in this process, sized as over the "game" and asked to draw: its picture goes to the hook.
    HWND panel = nullptr;
    DWORD process = 0;
    while ((panel = FindWindowExW(nullptr, panel, L"x3Console", nullptr)) != nullptr && (GetWindowThreadProcessId(panel, &process), process != GetCurrentProcessId()))
        ;
    CHECK(panel);
    SetWindowPos(panel, nullptr, 0, 0, kWide, kPanel, SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOMOVE);
    const HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    SelectObject(dc, CreateCompatibleBitmap(screen, kWide, kPanel));
    SendMessageW(panel, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);

    D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1};
    ID3D12DescriptorHeap* views = nullptr;
    CHECK(SUCCEEDED(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&views))));
    ID3D12Resource* shown = nullptr;
    for (int frame = 0; frame < 3; ++frame) { // red, then presented: the hook draws in between
        if (shown)
            shown->Release();
        CHECK(SUCCEEDED(chain->GetBuffer(chain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&shown))));
        const float red[] = {1, 0, 0, 1};
        D3D12_RESOURCE_BARRIER barrier = turn(shown, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        list->ResourceBarrier(1, &barrier);
        device->CreateRenderTargetView(shown, nullptr, views->GetCPUDescriptorHandleForHeapStart());
        list->ClearRenderTargetView(views->GetCPUDescriptorHandleForHeapStart(), red, 0, nullptr);
        barrier = turn(shown, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        list->ResourceBarrier(1, &barrier);
        run();
        const DXGI_PRESENT_PARAMETERS whole{};
        CHECK(SUCCEEDED(frame == 1 ? chain->Present1(0, 0, &whole) : chain->Present(0, 0)));
        wait();
    }

    // Read the last presented buffer back.
    D3D12_RESOURCE_DESC texture = shown->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT foot{};
    UINT64 bytes = 0;
    device->GetCopyableFootprints(&texture, 0, 1, 0, &foot, nullptr, nullptr, &bytes);
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = bytes;
    buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1;
    buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    const D3D12_HEAP_PROPERTIES readback{D3D12_HEAP_TYPE_READBACK};
    ID3D12Resource* copy = nullptr;
    CHECK(SUCCEEDED(device->CreateCommittedResource(&readback, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&copy))));
    D3D12_TEXTURE_COPY_LOCATION from{shown, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX}, into{copy, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    into.PlacedFootprint = foot;
    D3D12_RESOURCE_BARRIER barrier = turn(shown, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    list->ResourceBarrier(1, &barrier);
    list->CopyTextureRegion(&into, 0, 0, 0, &from, nullptr);
    barrier = turn(shown, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
    list->ResourceBarrier(1, &barrier);
    run();
    wait();
    const unsigned char* pixels = nullptr;
    CHECK(SUCCEEDED(copy->Map(0, nullptr, reinterpret_cast<void**>(const_cast<unsigned char**>(&pixels)))));
    auto at = [&](int x, int y) { return pixels + foot.Offset + static_cast<std::size_t>(y) * foot.Footprint.RowPitch + x * 4; };
    const unsigned char *in = at(3, 150), *bar = at(3, 2), *below = at(3, 500);
    std::printf("in the console's log %d,%d,%d; in its bar %d,%d,%d; below it %d,%d,%d\n", in[0], in[1], in[2], bar[0], bar[1], bar[2], below[0], below[1], below[2]);
    CHECK(below[0] == 255 && below[1] == 0 && below[2] == 0); // the game's own picture
    CHECK(in[0] > 15 && in[0] < 45 && in[1] < 20 && in[2] < 25); // the console's black, 92% over red
    CHECK(bar[1] > in[1]);                                       // the bar's strip is lighter than the log's black

    // A resize must go through with our hook in the way, and the console be drawn again after it.
    shown->Release();
    chain1->Release();
    CHECK(SUCCEEDED(chain->ResizeBuffers(2, 640, 480, DXGI_FORMAT_UNKNOWN, 0)));
    CHECK(SUCCEEDED(chain->Present(0, 0)));
    run(); // the list is open since the last wait
    wait();

    int complaints = 0;
    ID3D12InfoQueue* said = nullptr;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&said)))) {
        for (UINT64 i = 0; i < said->GetNumStoredMessages(); ++i) {
            SIZE_T size = 0;
            said->GetMessage(i, nullptr, &size);
            auto* message = static_cast<D3D12_MESSAGE*>(std::malloc(size));
            if (SUCCEEDED(said->GetMessage(i, message, &size)) && message->Severity <= D3D12_MESSAGE_SEVERITY_WARNING) {
                std::printf("Direct3D: %s\n", message->pDescription);
                ++complaints;
            }
            std::free(message);
        }
    }
    CHECK(complaints == 0);
    std::puts("ok");
    return 0;
}
