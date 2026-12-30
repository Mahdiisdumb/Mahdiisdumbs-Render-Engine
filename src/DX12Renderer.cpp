#include "DX12Renderer.h"
#include "ImguiWrapper.h"

#include <d3dcompiler.h>
#include <Windows.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>
#include <cstring>
#include <cstdio>
#include <iterator>
#include <algorithm>
#include <cmath>

#pragma comment(lib, "d3dcompiler.lib")

using Microsoft::WRL::ComPtr;

static_assert(sizeof(Vertex) == 36, "Vertex input layout offsets assume a 36-byte vertex.");
static_assert(sizeof(Model::MeshVertex) == sizeof(Vertex), "Imported model vertex layout must match the pipeline.");
static_assert(sizeof(TransformData) <= 256, "Transform constant data must fit in one aligned CBV allocation.");

namespace {
void ThrowIfFailed(HRESULT hr, const char* operation) {
    if (FAILED(hr)) {
        char message[256]{};
        sprintf_s(message, sizeof(message), "%s failed (HRESULT 0x%08lX).", operation, static_cast<unsigned long>(hr));
        throw std::runtime_error(message);
    }
}

std::string ReadShader(const wchar_t* filename) {
    std::vector<std::filesystem::path> candidates;
    candidates.emplace_back(std::filesystem::current_path() / L"shaders" / filename);

    wchar_t executablePath[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, executablePath, MAX_PATH);
    if (length > 0 && length < MAX_PATH) {
        const std::filesystem::path executableDirectory =
            std::filesystem::path(executablePath).parent_path();
        candidates.emplace_back(executableDirectory / L"shaders" / filename);
        candidates.emplace_back(executableDirectory / L".." / L"shaders" / filename);
    }

    for (const auto& candidate : candidates) {
        std::ifstream file(candidate, std::ios::binary);
        if (file) {
            return std::string(
                std::istreambuf_iterator<char>(file),
                std::istreambuf_iterator<char>());
        }
    }

    throw std::runtime_error(
        "Could not find shader file. Expected it in the working directory's shaders folder "
        "or beside the executable.");
}

ComPtr<ID3DBlob> CompileShader(const std::string& source, const char* target, const char* label) {
    ComPtr<ID3DBlob> shader;
    ComPtr<ID3DBlob> errors;

#if defined(_DEBUG)
    const UINT flags = D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#else
    const UINT flags = D3DCOMPILE_OPTIMIZATION_LEVEL3;
#endif

    const HRESULT hr = D3DCompile(
        source.data(), source.size(), label, nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
        "main", target, flags, 0, &shader, &errors);

    if (FAILED(hr)) {
        std::string message = std::string(label) + " compilation failed:\n";
        if (errors && errors->GetBufferPointer()) {
            message.append(
                static_cast<const char*>(errors->GetBufferPointer()),
                errors->GetBufferSize());
        }
        throw std::runtime_error(message);
    }
    return shader;
}
}

DX12Renderer::~DX12Renderer() {
    if (cmdQueue && fence)
        WaitForGpu();

    if (constantBuffer && pCbData) {
        constantBuffer->Unmap(0, nullptr);
        pCbData = nullptr;
    }
}

bool DX12Renderer::LoadModel(const std::string& path) {
    if (!device || !cmdList) {
        std::cerr << "Cannot load a model before renderer initialization.\n";
        return false;
    }

    if (!model.LoadFBX(path, device.Get(), cmdList.Get()))
        return false;

    hasTexture = false;
    if (!model.GetPendingTexturePath().empty()) {
        hasTexture = LoadTexture(model.GetPendingTexturePath());
        if (!hasTexture)
            std::cerr << "Model geometry loaded, but its diffuse texture could not be loaded.\n";
    }
    return true;
}

bool DX12Renderer::LoadTexture(const std::string& path) {
    if (!device || !cmdQueue || !srvHeap) {
        std::cerr << "Cannot load a texture before renderer initialization.\n";
        return false;
    }

    hasTexture = model.LoadTexture(
        path, device.Get(), cmdQueue.Get(), srvHeap.Get(), 0, srvDescriptorSize);
    return hasTexture;
}

void DX12Renderer::UpdateCamera(float dt) {
    static bool mouseCaptured = false;
    static POINT screenCenter{};

    dt = std::clamp(dt, 0.0f, 0.1f);

    const bool shiftDown = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    const float speed = 3.0f * (shiftDown ? 3.0f : 1.0f);

    if (GetAsyncKeyState(VK_RBUTTON) & 0x8000) {
        if (!mouseCaptured) {
            RECT client{};
            GetClientRect(mHwnd, &client);
            POINT center{
                (client.left + client.right) / 2,
                (client.top + client.bottom) / 2
            };
            ClientToScreen(mHwnd, &center);
            screenCenter = center;
            SetCapture(mHwnd);
            SetCursorPos(screenCenter.x, screenCenter.y);
            mouseCaptured = true;
        } else {
            POINT current{};
            GetCursorPos(&current);
            constexpr float sensitivity = 0.0025f;
            camera.rotation.y += static_cast<float>(current.x - screenCenter.x) * sensitivity;
            camera.rotation.x += static_cast<float>(current.y - screenCenter.y) * sensitivity;
            camera.rotation.x = std::clamp(camera.rotation.x, -1.5f, 1.5f);
            SetCursorPos(screenCenter.x, screenCenter.y);
        }
    } else if (mouseCaptured) {
        ReleaseCapture();
        mouseCaptured = false;
    }

    using namespace DirectX;
    const XMMATRIX rotation = XMMatrixRotationRollPitchYaw(
        camera.rotation.x, camera.rotation.y, camera.rotation.z);
    const XMVECTOR forward = XMVector3Normalize(
        XMVector3TransformNormal(XMVectorSet(0, 0, 1, 0), rotation));
    const XMVECTOR right = XMVector3Normalize(
        XMVector3TransformNormal(XMVectorSet(1, 0, 0, 0), rotation));

    XMVECTOR position = XMLoadFloat3(&camera.position);
    const float distance = speed * dt;

    if (GetAsyncKeyState('W') & 0x8000) position = XMVectorAdd(position, XMVectorScale(forward, distance));
    if (GetAsyncKeyState('S') & 0x8000) position = XMVectorSubtract(position, XMVectorScale(forward, distance));
    if (GetAsyncKeyState('A') & 0x8000) position = XMVectorSubtract(position, XMVectorScale(right, distance));
    if (GetAsyncKeyState('D') & 0x8000) position = XMVectorAdd(position, XMVectorScale(right, distance));

    XMStoreFloat3(&camera.position, position);
}

bool DX12Renderer::Init(HWND hwnd) {
    if (!hwnd)
        return false;

    mHwnd = hwnd;

#if defined(_DEBUG)
    {
        ComPtr<ID3D12Debug> debugController;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debugController))))
            debugController->EnableDebugLayer();
    }
#endif

    RECT clientRect{};
    GetClientRect(hwnd, &clientRect);
    width = static_cast<UINT>(std::max<LONG>(1, clientRect.right - clientRect.left));
    height = static_cast<UINT>(std::max<LONG>(1, clientRect.bottom - clientRect.top));

    ThrowIfFailed(
        D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)),
        "D3D12CreateDevice");

    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ThrowIfFailed(device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&cmdQueue)),
                  "CreateCommandQueue");

    DXGI_SWAP_CHAIN_DESC1 swapDesc{};
    swapDesc.Width = width;
    swapDesc.Height = height;
    swapDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swapDesc.SampleDesc.Count = 1;
    swapDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swapDesc.BufferCount = 2;
    swapDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

    ComPtr<IDXGIFactory6> factory;
    ThrowIfFailed(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1");

    ComPtr<IDXGISwapChain1> swapChain1;
    ThrowIfFailed(
        factory->CreateSwapChainForHwnd(
            cmdQueue.Get(), hwnd, &swapDesc, nullptr, nullptr, &swapChain1),
        "CreateSwapChainForHwnd");
    ThrowIfFailed(swapChain1.As(&swapChain), "Query IDXGISwapChain3");
    frameIndex = swapChain->GetCurrentBackBufferIndex();

    D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc{};
    rtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtvHeapDesc.NumDescriptors = 2;
    ThrowIfFailed(device->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&rtvHeap)),
                  "Create RTV descriptor heap");
    rtvDescriptorSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    auto rtvHandle = CD3DX12_CPU_DESCRIPTOR_HANDLE(rtvHeap->GetCPUDescriptorHandleForHeapStart());
    for (UINT i = 0; i < 2; ++i) {
        ComPtr<ID3D12Resource> backBuffer;
        ThrowIfFailed(swapChain->GetBuffer(i, IID_PPV_ARGS(&backBuffer)), "Get swap-chain buffer");
        device->CreateRenderTargetView(backBuffer.Get(), nullptr, rtvHandle);
        rtvHandle.Offset(1, rtvDescriptorSize);
    }

    D3D12_DESCRIPTOR_HEAP_DESC dsvHeapDesc{};
    dsvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    dsvHeapDesc.NumDescriptors = 1;
    ThrowIfFailed(device->CreateDescriptorHeap(&dsvHeapDesc, IID_PPV_ARGS(&dsvHeap)),
                  "Create DSV descriptor heap");
    dsvDescriptorSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);

    D3D12_CLEAR_VALUE depthClear{};
    depthClear.Format = DXGI_FORMAT_D32_FLOAT;
    depthClear.DepthStencil.Depth = 1.0f;
    depthClear.DepthStencil.Stencil = 0;
    const D3D12_HEAP_PROPERTIES defaultHeap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);
    const D3D12_RESOURCE_DESC depthDesc = CD3DX12_RESOURCE_DESC::Tex2D(
        DXGI_FORMAT_D32_FLOAT, width, height, 1, 1, 1, 0, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
    ThrowIfFailed(
        device->CreateCommittedResource(
            &defaultHeap, D3D12_HEAP_FLAG_NONE, &depthDesc,
            D3D12_RESOURCE_STATE_DEPTH_WRITE, &depthClear, IID_PPV_ARGS(&depthBuffer)),
        "Create depth buffer");

    D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc{};
    dsvDesc.Format = DXGI_FORMAT_D32_FLOAT;
    dsvDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    device->CreateDepthStencilView(
        depthBuffer.Get(), &dsvDesc, dsvHeap->GetCPUDescriptorHandleForHeapStart());

    D3D12_DESCRIPTOR_HEAP_DESC srvHeapDesc{};
    srvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srvHeapDesc.NumDescriptors = 16;
    srvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    ThrowIfFailed(device->CreateDescriptorHeap(&srvHeapDesc, IID_PPV_ARGS(&srvHeap)),
                  "Create SRV descriptor heap");
    srvDescriptorSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    ThrowIfFailed(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)),
                  "Create fence");
    fenceValue = 1;

    ThrowIfFailed(
        device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&cmdAllocator)),
        "Create command allocator");
    ThrowIfFailed(
        device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                  cmdAllocator.Get(), nullptr, IID_PPV_ARGS(&cmdList)),
        "Create command list");
    ThrowIfFailed(cmdList->Close(), "Close initial command list");

    // Root parameter 0: per-draw constants. Root parameter 1: pixel-shader texture.
    D3D12_DESCRIPTOR_RANGE srvRange{};
    srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srvRange.NumDescriptors = 1;
    srvRange.BaseShaderRegister = 0;
    srvRange.RegisterSpace = 0;
    srvRange.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    D3D12_ROOT_PARAMETER rootParameters[2]{};
    rootParameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    rootParameters[0].Descriptor.ShaderRegister = 0;
    rootParameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    rootParameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rootParameters[1].DescriptorTable.NumDescriptorRanges = 1;
    rootParameters[1].DescriptorTable.pDescriptorRanges = &srvRange;
    rootParameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    sampler.ShaderRegister = 0;
    sampler.RegisterSpace = 0;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    sampler.MipLODBias = 0.0f;
    sampler.MaxAnisotropy = 1;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    sampler.BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
    sampler.MinLOD = 0.0f;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;

    D3D12_ROOT_SIGNATURE_DESC rootDesc{};
    rootDesc.NumParameters = _countof(rootParameters);
    rootDesc.pParameters = rootParameters;
    rootDesc.NumStaticSamplers = 1;
    rootDesc.pStaticSamplers = &sampler;
    rootDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ComPtr<ID3DBlob> rootBlob;
    ComPtr<ID3DBlob> rootErrors;
    ThrowIfFailed(
        D3D12SerializeRootSignature(
            &rootDesc, D3D_ROOT_SIGNATURE_VERSION_1, &rootBlob, &rootErrors),
        "Serialize root signature");
    ThrowIfFailed(
        device->CreateRootSignature(
            0, rootBlob->GetBufferPointer(), rootBlob->GetBufferSize(),
            IID_PPV_ARGS(&rootSignature)),
        "Create root signature");

    const std::string vertexSource = ReadShader(L"BasicVS.hlsl");
    const std::string pixelSource = ReadShader(L"BasicPS.hlsl");
    const ComPtr<ID3DBlob> vertexShader = CompileShader(vertexSource, "vs_5_0", "BasicVS.hlsl");
    const ComPtr<ID3DBlob> pixelShader = CompileShader(pixelSource, "ps_5_0", "BasicPS.hlsl");

    D3D12_INPUT_ELEMENT_DESC inputLayout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12,
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 28,
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}
    };

    D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
    psoDesc.pRootSignature = rootSignature.Get();
    psoDesc.VS = {vertexShader->GetBufferPointer(), vertexShader->GetBufferSize()};
    psoDesc.PS = {pixelShader->GetBufferPointer(), pixelShader->GetBufferSize()};
    psoDesc.BlendState = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
    psoDesc.SampleMask = UINT_MAX;
    psoDesc.RasterizerState = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
    psoDesc.DepthStencilState = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
    psoDesc.DepthStencilState.DepthEnable = TRUE;
    psoDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    psoDesc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
    psoDesc.InputLayout = {inputLayout, _countof(inputLayout)};
    psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    psoDesc.NumRenderTargets = 1;
    psoDesc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    psoDesc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    psoDesc.SampleDesc.Count = 1;
    ThrowIfFailed(
        device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&pipelineState)),
        "Create graphics pipeline state");

    CreateCubeMesh();

    const D3D12_HEAP_PROPERTIES uploadHeap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_UPLOAD);
    const D3D12_RESOURCE_DESC cbDesc =
        CD3DX12_RESOURCE_DESC::Buffer((sizeof(TransformData) + 255u) & ~255u);
    ThrowIfFailed(
        device->CreateCommittedResource(
            &uploadHeap, D3D12_HEAP_FLAG_NONE, &cbDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&constantBuffer)),
        "Create constant buffer");

    ThrowIfFailed(constantBuffer->Map(0, nullptr, reinterpret_cast<void**>(&pCbData)),
                  "Map constant buffer");

    // Slot zero always contains a valid texture, even when texture sampling is disabled.
    if (!model.texture.CreateSolidColor(
            255, 255, 255, 255, device.Get(), cmdQueue.Get(), srvHeap.Get(), 0, srvDescriptorSize)) {
        throw std::runtime_error("Failed to create fallback white texture.");
    }

    return true;
}


bool DX12Renderer::Resize(UINT newWidth, UINT newHeight) {
    if (!swapChain || newWidth == 0 || newHeight == 0)
        return false;
    if (newWidth == width && newHeight == height)
        return true;

    WaitForGpu();
    depthBuffer.Reset();

    HRESULT hr = swapChain->ResizeBuffers(2, newWidth, newHeight,
                                          DXGI_FORMAT_R8G8B8A8_UNORM, 0);
    if (FAILED(hr)) {
        std::cerr << "ResizeBuffers failed (HRESULT 0x"
                  << std::hex << static_cast<unsigned long>(hr) << std::dec << ").\n";
        return false;
    }

    width = newWidth;
    height = newHeight;

    auto rtvHandle = CD3DX12_CPU_DESCRIPTOR_HANDLE(rtvHeap->GetCPUDescriptorHandleForHeapStart());
    for (UINT index = 0; index < 2; ++index) {
        ComPtr<ID3D12Resource> backBuffer;
        hr = swapChain->GetBuffer(index, IID_PPV_ARGS(&backBuffer));
        if (FAILED(hr))
            return false;
        device->CreateRenderTargetView(backBuffer.Get(), nullptr, rtvHandle);
        rtvHandle.Offset(1, rtvDescriptorSize);
    }

    D3D12_CLEAR_VALUE depthClear{};
    depthClear.Format = DXGI_FORMAT_D32_FLOAT;
    depthClear.DepthStencil.Depth = 1.0f;
    depthClear.DepthStencil.Stencil = 0;

    const D3D12_HEAP_PROPERTIES defaultHeap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);
    const D3D12_RESOURCE_DESC depthDesc = CD3DX12_RESOURCE_DESC::Tex2D(
        DXGI_FORMAT_D32_FLOAT, width, height, 1, 1, 1, 0,
        D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);

    hr = device->CreateCommittedResource(
        &defaultHeap, D3D12_HEAP_FLAG_NONE, &depthDesc,
        D3D12_RESOURCE_STATE_DEPTH_WRITE, &depthClear, IID_PPV_ARGS(&depthBuffer));
    if (FAILED(hr))
        return false;

    D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc{};
    dsvDesc.Format = DXGI_FORMAT_D32_FLOAT;
    dsvDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    device->CreateDepthStencilView(
        depthBuffer.Get(), &dsvDesc, dsvHeap->GetCPUDescriptorHandleForHeapStart());

    frameIndex = swapChain->GetCurrentBackBufferIndex();
    return true;
}

void DX12Renderer::Render(float deltaTime) {
    if (!device || !cmdList || !swapChain || !pCbData)
        return;

    deltaTime = std::clamp(deltaTime, 0.0f, 0.1f);
    rotationY = std::fmod(rotationY + deltaTime * 0.8f, DirectX::XM_2PI);

    using namespace DirectX;
    const XMMATRIX world = XMMatrixRotationY(rotationY);
    const XMMATRIX view = camera.GetViewMatrix();
    const XMMATRIX projection = XMMatrixPerspectiveFovLH(
        XM_PIDIV4, static_cast<float>(width) / static_cast<float>(height), 0.1f, 1000.0f);
    const XMMATRIX worldViewProjection = XMMatrixTranspose(world * view * projection);
    XMStoreFloat4x4(&pCbData->worldViewProj, worldViewProjection);
    pCbData->materialFlags = {hasTexture ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
    float selectedColor[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    ImGuiWrapper::GetSelectedColor(selectedColor);
    pCbData->tint = {
        selectedColor[0], selectedColor[1], selectedColor[2], selectedColor[3]
    };

    ThrowIfFailed(cmdAllocator->Reset(), "Reset command allocator");
    ThrowIfFailed(cmdList->Reset(cmdAllocator.Get(), pipelineState.Get()), "Reset command list");

    frameIndex = swapChain->GetCurrentBackBufferIndex();
    ComPtr<ID3D12Resource> backBuffer;
    ThrowIfFailed(swapChain->GetBuffer(frameIndex, IID_PPV_ARGS(&backBuffer)),
                  "Get current back buffer");

    const CD3DX12_CPU_DESCRIPTOR_HANDLE rtvHandle(
        rtvHeap->GetCPUDescriptorHandleForHeapStart(), frameIndex, rtvDescriptorSize);
    const D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle = dsvHeap->GetCPUDescriptorHandleForHeapStart();

    const auto toRenderTarget = CD3DX12_RESOURCE_BARRIER::Transition(
        backBuffer.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    cmdList->ResourceBarrier(1, &toRenderTarget);

    constexpr FLOAT clearColor[] = {0.035f, 0.035f, 0.045f, 1.0f};
    cmdList->ClearRenderTargetView(rtvHandle, clearColor, 0, nullptr);
    cmdList->ClearDepthStencilView(dsvHandle, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

    cmdList->OMSetRenderTargets(1, &rtvHandle, FALSE, &dsvHandle);

    const D3D12_VIEWPORT viewport{
        0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f
    };
    const D3D12_RECT scissor{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    cmdList->RSSetViewports(1, &viewport);
    cmdList->RSSetScissorRects(1, &scissor);

    cmdList->SetGraphicsRootSignature(rootSignature.Get());
    cmdList->SetPipelineState(pipelineState.Get());
    ID3D12DescriptorHeap* heaps[] = {srvHeap.Get()};
    cmdList->SetDescriptorHeaps(1, heaps);
    cmdList->SetGraphicsRootConstantBufferView(0, constantBuffer->GetGPUVirtualAddress());
    cmdList->SetGraphicsRootDescriptorTable(1, srvHeap->GetGPUDescriptorHandleForHeapStart());

    if (model.IsLoaded()) {
        model.Draw(cmdList.Get());
    } else {
        cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmdList->IASetVertexBuffers(0, 1, &vertexBufferView);
        cmdList->IASetIndexBuffer(&indexBufferView);
        cmdList->DrawIndexedInstanced(indexCount, 1, 0, 0, 0);
    }

    ImGuiWrapper::Render(cmdList.Get());

    const auto toPresent = CD3DX12_RESOURCE_BARRIER::Transition(
        backBuffer.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    cmdList->ResourceBarrier(1, &toPresent);
    ThrowIfFailed(cmdList->Close(), "Close render command list");

    ID3D12CommandList* commandLists[] = {cmdList.Get()};
    cmdQueue->ExecuteCommandLists(1, commandLists);
    ThrowIfFailed(swapChain->Present(1, 0), "Present");

    const UINT64 submittedFenceValue = fenceValue++;
    ThrowIfFailed(cmdQueue->Signal(fence.Get(), submittedFenceValue), "Signal frame fence");

    if (fence->GetCompletedValue() < submittedFenceValue) {
        HANDLE eventHandle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!eventHandle)
            throw std::runtime_error("Failed to create frame fence event.");

        const HRESULT waitResult = fence->SetEventOnCompletion(submittedFenceValue, eventHandle);
        if (SUCCEEDED(waitResult))
            WaitForSingleObject(eventHandle, INFINITE);
        CloseHandle(eventHandle);
        ThrowIfFailed(waitResult, "Wait for frame fence");
    }
}

void DX12Renderer::WaitForGpu() {
    if (!cmdQueue || !fence)
        return;

    const UINT64 value = fenceValue++;
    if (FAILED(cmdQueue->Signal(fence.Get(), value)))
        return;

    if (fence->GetCompletedValue() >= value)
        return;

    HANDLE eventHandle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!eventHandle)
        return;

    if (SUCCEEDED(fence->SetEventOnCompletion(value, eventHandle)))
        WaitForSingleObject(eventHandle, INFINITE);
    CloseHandle(eventHandle);
}

void DX12Renderer::CreateCubeMesh() {
    // Create cube vertices (pink color)
    Vertex cubeVertices[] = {
        // Front face
        {{-0.5f, -0.5f, -0.5f}, {1.0f, 0.75f, 0.8f, 1.0f}, {0.0f,0.0f}},  // Pink
        {{-0.5f,  0.5f, -0.5f}, {1.0f, 0.75f, 0.8f, 1.0f}, {0.0f,1.0f}},
        {{ 0.5f,  0.5f, -0.5f}, {1.0f, 0.75f, 0.8f, 1.0f}, {1.0f,1.0f}},
        {{ 0.5f, -0.5f, -0.5f}, {1.0f, 0.75f, 0.8f, 1.0f}, {1.0f,0.0f}},
        // Back face
        {{-0.5f, -0.5f,  0.5f}, {1.0f, 0.75f, 0.8f, 1.0f}, {1.0f,0.0f}},
        {{-0.5f,  0.5f,  0.5f}, {1.0f, 0.75f, 0.8f, 1.0f}, {1.0f,1.0f}},
        {{ 0.5f,  0.5f,  0.5f}, {1.0f, 0.75f, 0.8f, 1.0f}, {0.0f,1.0f}},
        {{ 0.5f, -0.5f,  0.5f}, {1.0f, 0.75f, 0.8f, 1.0f}, {0.0f,0.0f}},
    };

    // Create cube indices
    UINT16 cubeIndices[] = {
        // Front
        0, 1, 2,  0, 2, 3,
        // Right
        3, 2, 6,  3, 6, 7,
        // Back
        7, 6, 5,  7, 5, 4,
        // Left
        4, 5, 1,  4, 1, 0,
        // Top
        1, 5, 6,  1, 6, 2,
        // Bottom
        4, 0, 3,  4, 3, 7,
    };

    indexCount = _countof(cubeIndices);

    // Create vertex buffer
    D3D12_HEAP_PROPERTIES heapProps = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);
    D3D12_RESOURCE_DESC resourceDesc = CD3DX12_RESOURCE_DESC::Buffer(sizeof(cubeVertices));

    if (FAILED(device->CreateCommittedResource(
        &heapProps,
        D3D12_HEAP_FLAG_NONE,
        &resourceDesc,
        D3D12_RESOURCE_STATE_COPY_DEST,
        nullptr,
        IID_PPV_ARGS(&vertexBuffer)))) {
        throw std::runtime_error("Failed to create vertex buffer");
    }

    // Create index buffer
    resourceDesc = CD3DX12_RESOURCE_DESC::Buffer(sizeof(cubeIndices));
    if (FAILED(device->CreateCommittedResource(
        &heapProps,
        D3D12_HEAP_FLAG_NONE,
        &resourceDesc,
        D3D12_RESOURCE_STATE_COPY_DEST,
        nullptr,
        IID_PPV_ARGS(&indexBuffer)))) {
        throw std::runtime_error("Failed to create index buffer");
    }

    // Upload data using a temporary upload buffer
    ComPtr<ID3D12Resource> vertexUploadBuffer;
    D3D12_HEAP_PROPERTIES uploadHeapProps = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_UPLOAD);
    D3D12_RESOURCE_DESC uploadDesc = CD3DX12_RESOURCE_DESC::Buffer(sizeof(cubeVertices));

    if (FAILED(device->CreateCommittedResource(
        &uploadHeapProps,
        D3D12_HEAP_FLAG_NONE,
        &uploadDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ,
        nullptr,
        IID_PPV_ARGS(&vertexUploadBuffer)))) {
        throw std::runtime_error("Failed to create vertex upload buffer");
    }

    ComPtr<ID3D12Resource> indexUploadBuffer;
    uploadDesc = CD3DX12_RESOURCE_DESC::Buffer(sizeof(cubeIndices));
    if (FAILED(device->CreateCommittedResource(
        &uploadHeapProps,
        D3D12_HEAP_FLAG_NONE,
        &uploadDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ,
        nullptr,
        IID_PPV_ARGS(&indexUploadBuffer)))) {
        throw std::runtime_error("Failed to create index upload buffer");
    }

    // Copy CPU mesh data into temporary upload resources.
    void* mappedData = nullptr;
    ThrowIfFailed(vertexUploadBuffer->Map(0, nullptr, &mappedData), "Map cube vertex upload buffer");
    std::memcpy(mappedData, cubeVertices, sizeof(cubeVertices));
    vertexUploadBuffer->Unmap(0, nullptr);

    mappedData = nullptr;
    ThrowIfFailed(indexUploadBuffer->Map(0, nullptr, &mappedData), "Map cube index upload buffer");
    std::memcpy(mappedData, cubeIndices, sizeof(cubeIndices));
    indexUploadBuffer->Unmap(0, nullptr);

    // Record copy commands
    ComPtr<ID3D12CommandAllocator> uploadAllocator;
    if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&uploadAllocator)))) {
        throw std::runtime_error("Failed to create upload allocator");
    }

    ComPtr<ID3D12GraphicsCommandList> uploadCmdList;
    if (FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, uploadAllocator.Get(), nullptr, IID_PPV_ARGS(&uploadCmdList)))) {
        throw std::runtime_error("Failed to create upload command list");
    }

    uploadCmdList->CopyBufferRegion(vertexBuffer.Get(), 0, vertexUploadBuffer.Get(), 0, sizeof(cubeVertices));
    uploadCmdList->CopyBufferRegion(indexBuffer.Get(), 0, indexUploadBuffer.Get(), 0, sizeof(cubeIndices));

    // Transition to vertex/index buffer state
    CD3DX12_RESOURCE_BARRIER vertexBarrier = CD3DX12_RESOURCE_BARRIER::Transition(
        vertexBuffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
    uploadCmdList->ResourceBarrier(1, &vertexBarrier);

    CD3DX12_RESOURCE_BARRIER indexBarrier = CD3DX12_RESOURCE_BARRIER::Transition(
        indexBuffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_INDEX_BUFFER);
    uploadCmdList->ResourceBarrier(1, &indexBarrier);

    if (FAILED(uploadCmdList->Close())) {
        throw std::runtime_error("Failed to close upload command list");
    }

    // Create synchronization before submitting work so temporary upload resources
    // remain alive until the GPU has definitely finished reading them.
    ComPtr<ID3D12Fence> uploadFence;
    ThrowIfFailed(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&uploadFence)),
                  "Create cube upload fence");

    ID3D12CommandList* lists[] = {uploadCmdList.Get()};
    cmdQueue->ExecuteCommandLists(_countof(lists), lists);
    ThrowIfFailed(cmdQueue->Signal(uploadFence.Get(), 1), "Signal cube upload fence");

    if (uploadFence->GetCompletedValue() < 1) {
        HANDLE eventHandle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!eventHandle)
            throw std::runtime_error("Failed to create cube upload fence event.");

        const HRESULT waitResult = uploadFence->SetEventOnCompletion(1, eventHandle);
        if (SUCCEEDED(waitResult))
            WaitForSingleObject(eventHandle, INFINITE);
        CloseHandle(eventHandle);
        ThrowIfFailed(waitResult, "Wait for cube upload fence");
    }

    // Set up views
    vertexBufferView.BufferLocation = vertexBuffer->GetGPUVirtualAddress();
    vertexBufferView.StrideInBytes = sizeof(Vertex);
    vertexBufferView.SizeInBytes = sizeof(cubeVertices);

    indexBufferView.BufferLocation = indexBuffer->GetGPUVirtualAddress();
    indexBufferView.Format = DXGI_FORMAT_R16_UINT;
    indexBufferView.SizeInBytes = sizeof(cubeIndices);
}

