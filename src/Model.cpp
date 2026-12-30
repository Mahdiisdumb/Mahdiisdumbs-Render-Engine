#include "Model.h"

#include <cstring>
#include <iostream>
#include <limits>
#include <utility>

using Microsoft::WRL::ComPtr;

bool Model::LoadFBX(const std::string& path, ID3D12Device* device, ID3D12GraphicsCommandList* /*cmdList*/) {
#ifndef USE_ASSIMP
    (void)path;
    (void)device;
    std::cerr << "Assimp support is disabled in this build.\n";
    return false;
#else
    if (!device) {
        std::cerr << "Cannot load model: D3D12 device is null.\n";
        return false;
    }

    // Discard stale GPU geometry before attempting a replacement import.
    vertexBuffer.Reset();
    indexBuffer.Reset();
    indexCount = 0;
    vertices.clear();
    indices.clear();
    bones.clear();
    pendingTexturePath.clear();

    Assimp::Importer importer;
    const aiScene* scene = importer.ReadFile(
        path,
        aiProcess_Triangulate |
        aiProcess_GenSmoothNormals |
        aiProcess_JoinIdenticalVertices |
        aiProcess_FlipUVs |
        aiProcess_ImproveCacheLocality |
        aiProcess_PreTransformVertices);

    if (!scene || !scene->HasMeshes()) {
        std::cerr << "Assimp failed to load '" << path << "': "
                  << importer.GetErrorString() << '\n';
        return false;
    }

    std::vector<MeshVertex> newVertices;
    std::vector<std::uint32_t> newIndices;
    std::string newTexturePath;

    for (unsigned int meshIndex = 0; meshIndex < scene->mNumMeshes; ++meshIndex) {
        const aiMesh* mesh = scene->mMeshes[meshIndex];
        if (!mesh || !mesh->HasPositions())
            continue;

        if (newVertices.size() > std::numeric_limits<std::uint32_t>::max()) {
            std::cerr << "Model is too large for 32-bit indices.\n";
            return false;
        }
        const std::uint32_t baseVertex = static_cast<std::uint32_t>(newVertices.size());

        if (mesh->mNumVertices > std::numeric_limits<std::uint32_t>::max() - baseVertex) {
            std::cerr << "Model is too large for 32-bit indices.\n";
            return false;
        }

        newVertices.reserve(newVertices.size() + mesh->mNumVertices);
        for (unsigned int i = 0; i < mesh->mNumVertices; ++i) {
            MeshVertex vertex{};
            vertex.position = {
                mesh->mVertices[i].x,
                mesh->mVertices[i].y,
                mesh->mVertices[i].z
            };
            vertex.color = {1.0f, 1.0f, 1.0f, 1.0f};

            if (mesh->HasTextureCoords(0)) {
                vertex.uv = {
                    mesh->mTextureCoords[0][i].x,
                    mesh->mTextureCoords[0][i].y
                };
            } else {
                vertex.uv = {0.0f, 0.0f};
            }
            newVertices.push_back(vertex);
        }

        for (unsigned int faceIndex = 0; faceIndex < mesh->mNumFaces; ++faceIndex) {
            const aiFace& face = mesh->mFaces[faceIndex];
            for (unsigned int index = 0; index < face.mNumIndices; ++index) {
                const std::uint64_t adjusted = static_cast<std::uint64_t>(baseVertex) + face.mIndices[index];
                if (adjusted > std::numeric_limits<std::uint32_t>::max()) {
                    std::cerr << "Model index exceeds 32-bit range.\n";
                    return false;
                }
                newIndices.push_back(static_cast<std::uint32_t>(adjusted));
            }
        }

        if (scene->HasMaterials() && mesh->mMaterialIndex < scene->mNumMaterials && newTexturePath.empty()) {
            const aiMaterial* material = scene->mMaterials[mesh->mMaterialIndex];
            aiString texturePath;
            aiTextureType textureType = aiTextureType_DIFFUSE;
            if (material->GetTextureCount(textureType) == 0 &&
                material->GetTextureCount(aiTextureType_BASE_COLOR) > 0) {
                textureType = aiTextureType_BASE_COLOR;
            }
            if (material->GetTextureCount(textureType) > 0 &&
                material->GetTexture(textureType, 0, &texturePath) == AI_SUCCESS) {
                const std::string candidate = texturePath.C_Str();

                // Embedded Assimp textures use names such as "*0"; this basic file loader
                // deliberately leaves those for a future embedded-texture implementation.
                if (!candidate.empty() && candidate[0] != '*') {
                    const bool absolute = candidate[0] == '/' || candidate[0] == '\\' ||
                        (candidate.size() > 1 && candidate[1] == ':');
                    if (absolute) {
                        newTexturePath = candidate;
                    } else {
                        const std::size_t separator = path.find_last_of("/\\");
                        const std::string directory = separator == std::string::npos
                            ? std::string()
                            : path.substr(0, separator + 1);
                        newTexturePath = directory + candidate;
                    }
                }
            }
        }
    }

    if (newVertices.empty() || newIndices.empty()) {
        std::cerr << "Model contains no renderable triangle geometry: " << path << '\n';
        return false;
    }

    vertices = std::move(newVertices);
    indices = std::move(newIndices);
    pendingTexturePath = std::move(newTexturePath);

    if (!UploadMesh(device)) {
        vertices.clear();
        indices.clear();
        pendingTexturePath.clear();
        return false;
    }

    std::cout << "Loaded model '" << path << "' ("
              << vertices.size() << " vertices, " << indices.size() << " indices).\n";
    return true;
#endif
}

bool Model::UploadMesh(ID3D12Device* device) {
    if (!device || vertices.empty() || indices.empty())
        return false;

    const UINT64 vertexBytes = static_cast<UINT64>(vertices.size() * sizeof(MeshVertex));
    const UINT64 indexBytes = static_cast<UINT64>(indices.size() * sizeof(std::uint32_t));
    if (vertexBytes > std::numeric_limits<UINT>::max() ||
        indexBytes > std::numeric_limits<UINT>::max() ||
        indices.size() > std::numeric_limits<UINT>::max()) {
        std::cerr << "Model exceeds the D3D12 buffer-view size supported by this loader.\n";
        return false;
    }

    const D3D12_HEAP_PROPERTIES uploadHeap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_UPLOAD);
    const D3D12_RESOURCE_DESC vertexDesc = CD3DX12_RESOURCE_DESC::Buffer(vertexBytes);
    const D3D12_RESOURCE_DESC indexDesc = CD3DX12_RESOURCE_DESC::Buffer(indexBytes);

    ComPtr<ID3D12Resource> newVertexBuffer;
    ComPtr<ID3D12Resource> newIndexBuffer;

    HRESULT hr = device->CreateCommittedResource(
        &uploadHeap, D3D12_HEAP_FLAG_NONE, &vertexDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
        IID_PPV_ARGS(&newVertexBuffer));
    if (FAILED(hr)) {
        std::cerr << "Failed to allocate model vertex buffer (HRESULT 0x"
                  << std::hex << static_cast<unsigned long>(hr) << std::dec << ").\n";
        return false;
    }

    hr = device->CreateCommittedResource(
        &uploadHeap, D3D12_HEAP_FLAG_NONE, &indexDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
        IID_PPV_ARGS(&newIndexBuffer));
    if (FAILED(hr)) {
        std::cerr << "Failed to allocate model index buffer.\n";
        return false;
    }

    void* mapped = nullptr;
    hr = newVertexBuffer->Map(0, nullptr, &mapped);
    if (FAILED(hr) || !mapped) {
        std::cerr << "Failed to map model vertex buffer.\n";
        return false;
    }
    std::memcpy(mapped, vertices.data(), static_cast<std::size_t>(vertexBytes));
    newVertexBuffer->Unmap(0, nullptr);

    mapped = nullptr;
    hr = newIndexBuffer->Map(0, nullptr, &mapped);
    if (FAILED(hr) || !mapped) {
        std::cerr << "Failed to map model index buffer.\n";
        return false;
    }
    std::memcpy(mapped, indices.data(), static_cast<std::size_t>(indexBytes));
    newIndexBuffer->Unmap(0, nullptr);

    vertexBuffer = std::move(newVertexBuffer);
    indexBuffer = std::move(newIndexBuffer);

    vertexBufferView.BufferLocation = vertexBuffer->GetGPUVirtualAddress();
    vertexBufferView.StrideInBytes = sizeof(MeshVertex);
    vertexBufferView.SizeInBytes = static_cast<UINT>(vertexBytes);

    indexBufferView.BufferLocation = indexBuffer->GetGPUVirtualAddress();
    indexBufferView.Format = DXGI_FORMAT_R32_UINT;
    indexBufferView.SizeInBytes = static_cast<UINT>(indexBytes);
    indexCount = static_cast<UINT>(indices.size());
    return true;
}

bool Model::LoadTexture(const std::string& path, ID3D12Device* device, ID3D12CommandQueue* queue,
                        ID3D12DescriptorHeap* srvHeap, UINT descriptorIndex, UINT descriptorSize) {
    return texture.LoadFromFile(path, device, queue, srvHeap, descriptorIndex, descriptorSize);
}

void Model::Draw(ID3D12GraphicsCommandList* cmdList) const {
    if (!cmdList || !IsLoaded())
        return;

    cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmdList->IASetVertexBuffers(0, 1, &vertexBufferView);
    cmdList->IASetIndexBuffer(&indexBufferView);
    cmdList->DrawIndexedInstanced(indexCount, 1, 0, 0, 0);
}

void Model::ApplyBoneTransform(int boneIndex, const math::vec3& pos, const math::quat& rot) {
    if (boneIndex < 0 || static_cast<std::size_t>(boneIndex) >= bones.size())
        return;

    bones[static_cast<std::size_t>(boneIndex)].position = pos;
    bones[static_cast<std::size_t>(boneIndex)].rotation = rot;
}
