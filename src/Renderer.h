#pragma once

#include <Windows.h>
#include "Scene.h"
#include "Camera.h"
#include <wrl.h>
#include <directx/d3d12.h>
#include <dxgi1_6.h>
#include <directx/d3dx12.h>

class Renderer {
public:
    bool Init(HWND hwnd);
    void RenderScene(Scene& scene, Camera& camera);
    void Shutdown();

    ID3D12Device* GetDevice() const { return device.Get(); }
    ID3D12CommandQueue* GetCommandQueue() const { return commandQueue.Get(); }

private:
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> commandQueue;
    Microsoft::WRL::ComPtr<IDXGISwapChain3> swapChain;
};
