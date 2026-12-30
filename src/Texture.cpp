#define STB_IMAGE_IMPLEMENTATION
#include "Texture.h"

#include <stb_image.h>
#include <directx/d3dx12.h>
#include <iostream>
#include <utility>

using Microsoft::WRL::ComPtr;

bool Texture::LoadFromFile(const std::string& path, ID3D12Device* device, ID3D12CommandQueue* queue,
                           ID3D12DescriptorHeap* srvHeap, UINT descriptorIndex, UINT descriptorSize) {
    int width = 0;
    int height = 0;
    int channels = 0;
    unsigned char* pixels = stbi_load(path.c_str(), &width, &height, &channels, STBI_rgb_alpha);
    if (!pixels) {
        std::cerr << "Failed to decode texture '" << path << "': " << stbi_failure_reason() << '\n';
        return false;
    }

    const bool result = CreateFromRGBA(
        pixels, width, height, device, queue, srvHeap, descriptorIndex, descriptorSize);
    stbi_image_free(pixels);
    return result;
}

bool Texture::CreateSolidColor(unsigned char red, unsigned char green, unsigned char blue, unsigned char alpha,
                               ID3D12Device* device, ID3D12CommandQueue* queue,
                               ID3D12DescriptorHeap* srvHeap, UINT descriptorIndex, UINT descriptorSize) {
    const unsigned char pixel[4] = {red, green, blue, alpha};
    return CreateFromRGBA(pixel, 1, 1, device, queue, srvHeap, descriptorIndex, descriptorSize);
}

bool Texture::CreateFromRGBA(const unsigned char* pixels, int width, int height,
                             ID3D12Device* device, ID3D12CommandQueue* queue,
                             ID3D12DescriptorHeap* srvHeap, UINT descriptorIndex, UINT descriptorSize) {
    if (!pixels || width <= 0 || height <= 0 || !device || !queue || !srvHeap || descriptorSize == 0) {
        std::cerr << "Invalid arguments supplied while creating a D3D12 texture.\n";
        return false;
    }

    const D3D12_RESOURCE_DESC textureDesc = CD3DX12_RESOURCE_DESC::Tex2D(
        DXGI_FORMAT_R8G8B8A8_UNORM,
        static_cast<UINT64>(width),
        static_cast<UINT>(height),
        1, 1);

    const D3D12_HEAP_PROPERTIES defaultHeap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);
    ComPtr<ID3D12Resource> newTexture;
    HRESULT hr = device->CreateCommittedResource(
        &defaultHeap,
        D3D12_HEAP_FLAG_NONE,
        &textureDesc,
        D3D12_RESOURCE_STATE_COPY_DEST,
        nullptr,
        IID_PPV_ARGS(&newTexture));
    if (FAILED(hr)) {
        std::cerr << "Failed to create D3D12 texture resource.\n";
        return false;
    }

    const UINT64 uploadSize = GetRequiredIntermediateSize(newTexture.Get(), 0, 1);
    const D3D12_HEAP_PROPERTIES uploadHeap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_UPLOAD);
    const D3D12_RESOURCE_DESC uploadDesc = CD3DX12_RESOURCE_DESC::Buffer(uploadSize);

    ComPtr<ID3D12Resource> uploadBuffer;
    hr = device->CreateCommittedResource(
        &uploadHeap,
        D3D12_HEAP_FLAG_NONE,
        &uploadDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ,
        nullptr,
        IID_PPV_ARGS(&uploadBuffer));
    if (FAILED(hr)) {
        std::cerr << "Failed to create texture upload buffer.\n";
        return false;
    }

    D3D12_SUBRESOURCE_DATA subresource{};
    subresource.pData = pixels;
    subresource.RowPitch = static_cast<LONG_PTR>(width) * 4;
    subresource.SlicePitch = subresource.RowPitch * height;

    ComPtr<ID3D12CommandAllocator> allocator;
    hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
    if (FAILED(hr)) {
        std::cerr << "Failed to create texture command allocator.\n";
        return false;
    }

    ComPtr<ID3D12GraphicsCommandList> commandList;
    hr = device->CreateCommandList(
        0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&commandList));
    if (FAILED(hr)) {
        std::cerr << "Failed to create texture command list.\n";
        return false;
    }

    if (UpdateSubresources(
            commandList.Get(), newTexture.Get(), uploadBuffer.Get(), 0, 0, 1, &subresource) == 0) {
        std::cerr << "Failed to stage texture pixel data.\n";
        return false;
    }
    const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(
        newTexture.Get(),
        D3D12_RESOURCE_STATE_COPY_DEST,
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    commandList->ResourceBarrier(1, &barrier);

    hr = commandList->Close();
    if (FAILED(hr)) {
        std::cerr << "Failed to close texture command list.\n";
        return false;
    }

    ComPtr<ID3D12Fence> fence;
    hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    if (FAILED(hr)) {
        std::cerr << "Failed to create texture upload fence.\n";
        return false;
    }

    ID3D12CommandList* commandLists[] = {commandList.Get()};
    queue->ExecuteCommandLists(1, commandLists);

    constexpr UINT64 fenceValue = 1;
    hr = queue->Signal(fence.Get(), fenceValue);
    if (FAILED(hr)) {
        std::cerr << "Failed to signal texture upload fence.\n";
        return false;
    }

    if (fence->GetCompletedValue() < fenceValue) {
        HANDLE eventHandle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!eventHandle) {
            std::cerr << "Failed to create texture fence event.\n";
            return false;
        }

        hr = fence->SetEventOnCompletion(fenceValue, eventHandle);
        if (SUCCEEDED(hr))
            WaitForSingleObject(eventHandle, INFINITE);
        CloseHandle(eventHandle);

        if (FAILED(hr)) {
            std::cerr << "Failed waiting for texture upload.\n";
            return false;
        }
    }

    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;

    D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle = srvHeap->GetCPUDescriptorHandleForHeapStart();
    cpuHandle.ptr += static_cast<SIZE_T>(descriptorIndex) * descriptorSize;
    device->CreateShaderResourceView(newTexture.Get(), &srvDesc, cpuHandle);

    texture = std::move(newTexture);
    return true;
}
