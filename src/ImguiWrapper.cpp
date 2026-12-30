#define USE_IMGUI
#include "ImguiWrapper.h"
#include "DX12Renderer.h"

#include <commdlg.h>
#include <wrl.h>

bool ImGuiWrapper::g_showImportWindow = false;
bool ImGuiWrapper::g_showColorPicker = false;
bool ImGuiWrapper::g_showControlsWindow = false;
bool g_uiMode = false;

#ifdef USE_IMGUI
#include "imgui/imgui.h"
#include "imgui/backends/imgui_impl_win32.h"
#include "imgui/backends/imgui_impl_dx12.h"

#include "imgui/imgui.cpp"
#include "imgui/imgui_draw.cpp"
#include "imgui/imgui_tables.cpp"
#include "imgui/imgui_widgets.cpp"
#include "imgui/backends/imgui_impl_win32.cpp"
#include "imgui/backends/imgui_impl_dx12.cpp"

using Microsoft::WRL::ComPtr;

namespace {
ComPtr<ID3D12DescriptorHeap> g_srvHeap;
bool g_initialized = false;
float g_color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
}

bool ImGuiWrapper::Init(HWND hwnd, ID3D12Device* device, ID3D12CommandQueue* queue,
                        DXGI_FORMAT rtvFormat, int numFramesInFlight) {
    if (g_initialized)
        return true;
    if (!hwnd || !device || !queue)
        return false;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();

    D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heapDesc.NumDescriptors = 1;
    heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;

    if (FAILED(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&g_srvHeap)))) {
        ImGui::DestroyContext();
        return false;
    }

    if (!ImGui_ImplWin32_Init(hwnd)) {
        g_srvHeap.Reset();
        ImGui::DestroyContext();
        return false;
    }

    ImGui_ImplDX12_InitInfo initInfo{};
    initInfo.Device = device;
    initInfo.CommandQueue = queue;
    initInfo.NumFramesInFlight = numFramesInFlight;
    initInfo.RTVFormat = rtvFormat;
    initInfo.DSVFormat = DXGI_FORMAT_UNKNOWN;
    initInfo.SrvDescriptorHeap = g_srvHeap.Get();
    initInfo.SrvDescriptorAllocFn = [](ImGui_ImplDX12_InitInfo* info,
                                       D3D12_CPU_DESCRIPTOR_HANDLE* cpu,
                                       D3D12_GPU_DESCRIPTOR_HANDLE* gpu) {
        ID3D12DescriptorHeap* heap = info->SrvDescriptorHeap;
        *cpu = heap->GetCPUDescriptorHandleForHeapStart();
        *gpu = heap->GetGPUDescriptorHandleForHeapStart();
    };
    initInfo.SrvDescriptorFreeFn = [](ImGui_ImplDX12_InitInfo*,
                                      D3D12_CPU_DESCRIPTOR_HANDLE,
                                      D3D12_GPU_DESCRIPTOR_HANDLE) {};

    if (!ImGui_ImplDX12_Init(&initInfo)) {
        ImGui_ImplWin32_Shutdown();
        g_srvHeap.Reset();
        ImGui::DestroyContext();
        return false;
    }

    g_uiMode = false;
    g_initialized = true;
    return true;
}

void ImGuiWrapper::NewFrame() {
    if (!g_initialized)
        return;
    ImGui_ImplDX12_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
}

void ImGuiWrapper::Render(ID3D12GraphicsCommandList* cmdList) {
    if (!g_initialized || !cmdList)
        return;

    ImGui::Render();
    ID3D12DescriptorHeap* heaps[] = {g_srvHeap.Get()};
    cmdList->SetDescriptorHeaps(1, heaps);
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), cmdList);
}

void ImGuiWrapper::Shutdown() {
    if (!g_initialized)
        return;
    ImGui_ImplDX12_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    g_srvHeap.Reset();
    g_initialized = false;
}

void ImGuiWrapper::BeginWindow(const char* title) {
    if (g_initialized)
        ImGui::Begin(title);
}

void ImGuiWrapper::Text(const char* text) {
    if (g_initialized)
        ImGui::Text("%s", text ? text : "");
}

void ImGuiWrapper::EndWindow() {
    if (g_initialized)
        ImGui::End();
}

void ImGuiWrapper::RenderControlsWindow() {
    if (!g_initialized || !g_showControlsWindow)
        return;

    ImGui::Begin("Controls", &g_showControlsWindow);
    ImGui::Text("Camera Movement:");
    ImGui::Text("  W/A/S/D - Move");
    ImGui::Text("  RMB + Move Mouse - Look Around");
    ImGui::Text("  Shift - Sprint");
    ImGui::Separator();
    ImGui::Text("Hotkeys:");
    ImGui::Text("  F1 - Toggle this controls window");
    ImGui::Text("  Ctrl+O - Open Model");
    ImGui::Text("  Ctrl+T - Open Texture");
    ImGui::Text("  Ctrl+I - Toggle Importer window");
    ImGui::Text("  Ctrl+Alt+C - Toggle Color Picker");
    ImGui::Text("  U - Toggle UI input mode");
    ImGui::End();
}

void ImGuiWrapper::RenderImportUI(DX12Renderer* renderer) {
    if (!g_initialized || !g_showImportWindow)
        return;

    ImGui::Begin("Importer", &g_showImportWindow);
#ifdef USE_ASSIMP
    ImGui::Text("Assimp: Enabled");
#else
    ImGui::Text("Assimp: Disabled in this build");
#endif
    ImGui::Text("Ctrl+O: Open model | Ctrl+T: Open texture");

    if (ImGui::Button("Load Model")) {
        OPENFILENAMEA dialog{};
        CHAR fileName[MAX_PATH]{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = GetActiveWindow();
        dialog.lpstrFile = fileName;
        dialog.nMaxFile = MAX_PATH;
        dialog.lpstrFilter = "Model Files\0*.fbx;*.obj;*.gltf;*.glb\0All Files\0*.*\0";
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (GetOpenFileNameA(&dialog) && renderer)
            renderer->LoadModel(fileName);
    }

    if (ImGui::Button("Load Texture")) {
        OPENFILENAMEA dialog{};
        CHAR fileName[MAX_PATH]{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = GetActiveWindow();
        dialog.lpstrFile = fileName;
        dialog.nMaxFile = MAX_PATH;
        dialog.lpstrFilter = "Image Files\0*.png;*.jpg;*.jpeg;*.bmp;*.tga\0All Files\0*.*\0";
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (GetOpenFileNameA(&dialog) && renderer)
            renderer->LoadTexture(fileName);
    }
    ImGui::End();
}

void ImGuiWrapper::GetSelectedColor(float outColor[4]) {
    if (!outColor)
        return;
    for (int index = 0; index < 4; ++index)
        outColor[index] = g_initialized ? g_color[index] : 1.0f;
}

void ImGuiWrapper::RenderColorPicker() {
    if (!g_initialized || !g_showColorPicker)
        return;
    ImGui::Begin("Color Picker", &g_showColorPicker);
    ImGui::ColorEdit4("Color", g_color);
    ImGui::End();
}

#else
bool ImGuiWrapper::Init(HWND, ID3D12Device*, ID3D12CommandQueue*, DXGI_FORMAT, int) { return false; }
void ImGuiWrapper::NewFrame() {}
void ImGuiWrapper::Render(ID3D12GraphicsCommandList*) {}
void ImGuiWrapper::Shutdown() {}
void ImGuiWrapper::BeginWindow(const char*) {}
void ImGuiWrapper::Text(const char*) {}
void ImGuiWrapper::EndWindow() {}
void ImGuiWrapper::RenderImportUI(DX12Renderer*) {}
void ImGuiWrapper::RenderColorPicker() {}
void ImGuiWrapper::RenderControlsWindow() {}
void ImGuiWrapper::GetSelectedColor(float outColor[4]) {
    if (outColor) {
        outColor[0] = 1.0f;
        outColor[1] = 1.0f;
        outColor[2] = 1.0f;
        outColor[3] = 1.0f;
    }
}
#endif
