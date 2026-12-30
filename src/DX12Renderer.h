#pragma once

#include <Windows.h>
#include <dxgi1_6.h>
#include <directx/d3d12.h>
#include <wrl.h>
#include <DirectXMath.h>
#include <string>

#include "directx/d3dx12.h"
#include "Camera.h"
#include "Model.h"

struct Vertex {
    DirectX::XMFLOAT3 position;
    DirectX::XMFLOAT4 color;
    DirectX::XMFLOAT2 uv;
};

struct TransformData {
    DirectX::XMFLOAT4X4 worldViewProj;
    DirectX::XMFLOAT4 materialFlags;
    DirectX::XMFLOAT4 tint;
};

class DX12Renderer {
public:
    DX12Renderer() = default;
    ~DX12Renderer();

    bool Init(HWND hwnd);
    void Render(float deltaTime);
    bool Resize(UINT newWidth, UINT newHeight);
    void UpdateCamera(float deltaTime);

    ID3D12Device* GetDevice() const { return device.Get(); }
    ID3D12GraphicsCommandList* GetCommandList() const { return cmdList.Get(); }
    ID3D12CommandQueue* GetCommandQueue() const { return cmdQueue.Get(); }

    bool LoadModel(const std::string& path);
    bool LoadTexture(const std::string& path);

    Camera camera;
    Model model;

private:
    void CreateCubeMesh();
    void WaitForGpu();

    HWND mHwnd = nullptr;
    UINT width = 800;
    UINT height = 600;

    Microsoft::WRL::ComPtr<ID3D12Device> device;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> cmdQueue;
    Microsoft::WRL::ComPtr<IDXGISwapChain3> swapChain;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> rtvHeap;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> dsvHeap;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> srvHeap;
    Microsoft::WRL::ComPtr<ID3D12Resource> depthBuffer;
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> cmdAllocator;
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> cmdList;
    Microsoft::WRL::ComPtr<ID3D12Fence> fence;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pipelineState;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSignature;

    Microsoft::WRL::ComPtr<ID3D12Resource> vertexBuffer;
    Microsoft::WRL::ComPtr<ID3D12Resource> indexBuffer;
    Microsoft::WRL::ComPtr<ID3D12Resource> constantBuffer;

    D3D12_VERTEX_BUFFER_VIEW vertexBufferView{};
    D3D12_INDEX_BUFFER_VIEW indexBufferView{};
    TransformData* pCbData = nullptr;

    UINT indexCount = 0;
    UINT rtvDescriptorSize = 0;
    UINT dsvDescriptorSize = 0;
    UINT srvDescriptorSize = 0;
    UINT frameIndex = 0;
    UINT64 fenceValue = 1;
    float rotationY = 0.0f;
    bool hasTexture = false;
};
