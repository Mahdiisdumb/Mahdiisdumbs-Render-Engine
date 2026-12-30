#pragma once

#include <string>
#include <wrl.h>
#include <directx/d3d12.h>

class Texture {
public:
    bool LoadFromFile(const std::string& path, ID3D12Device* device, ID3D12CommandQueue* queue,
                      ID3D12DescriptorHeap* srvHeap, UINT descriptorIndex, UINT descriptorSize);
    bool CreateSolidColor(unsigned char red, unsigned char green, unsigned char blue, unsigned char alpha,
                          ID3D12Device* device, ID3D12CommandQueue* queue,
                          ID3D12DescriptorHeap* srvHeap, UINT descriptorIndex, UINT descriptorSize);

    ID3D12Resource* GetResource() const { return texture.Get(); }

private:
    bool CreateFromRGBA(const unsigned char* pixels, int width, int height,
                        ID3D12Device* device, ID3D12CommandQueue* queue,
                        ID3D12DescriptorHeap* srvHeap, UINT descriptorIndex, UINT descriptorSize);

    Microsoft::WRL::ComPtr<ID3D12Resource> texture;
};
