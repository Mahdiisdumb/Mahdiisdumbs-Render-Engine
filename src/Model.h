#pragma once

#include "Math.h"
#include "Texture.h"
#include "Bone.h"

#include <cstdint>
#include <string>
#include <vector>
#include <wrl.h>
#include <directx/d3d12.h>
#include <directx/d3dx12.h>

#ifdef USE_ASSIMP
#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <assimp/postprocess.h>
#endif

class Model {
public:
    struct MeshVertex {
        DirectX::XMFLOAT3 position{};
        DirectX::XMFLOAT4 color{1.0f, 1.0f, 1.0f, 1.0f};
        DirectX::XMFLOAT2 uv{};
    };

    bool LoadFBX(const std::string& path, ID3D12Device* device, ID3D12GraphicsCommandList* cmdList);
    bool LoadTexture(const std::string& path, ID3D12Device* device, ID3D12CommandQueue* queue,
                     ID3D12DescriptorHeap* srvHeap, UINT descriptorIndex, UINT descriptorSize);
    void Draw(ID3D12GraphicsCommandList* cmdList) const;
    void ApplyBoneTransform(int boneIndex, const math::vec3& pos, const math::quat& rot);

    bool IsLoaded() const { return vertexBuffer != nullptr && indexBuffer != nullptr && indexCount > 0; }
    const std::string& GetPendingTexturePath() const { return pendingTexturePath; }

    std::vector<Bone> bones;
    Texture texture;
    std::vector<MeshVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::string pendingTexturePath;

private:
    Microsoft::WRL::ComPtr<ID3D12Resource> vertexBuffer;
    Microsoft::WRL::ComPtr<ID3D12Resource> indexBuffer;
    D3D12_VERTEX_BUFFER_VIEW vertexBufferView{};
    D3D12_INDEX_BUFFER_VIEW indexBufferView{};
    UINT indexCount = 0;

    bool UploadMesh(ID3D12Device* device);
};
