#pragma once

#include "Math.h"

struct Bone {
    math::vec3 position{0.0f, 0.0f, 0.0f};
    math::quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
    DirectX::XMFLOAT4X4 globalTransform{};

    void UpdateGlobal() {
        using namespace DirectX;
        const XMMATRIX rotationMatrix = XMMatrixRotationQuaternion(XMLoadFloat4(&rotation));
        const XMMATRIX translationMatrix = XMMatrixTranslation(position.x, position.y, position.z);
        XMStoreFloat4x4(&globalTransform, rotationMatrix * translationMatrix);
    }
};
