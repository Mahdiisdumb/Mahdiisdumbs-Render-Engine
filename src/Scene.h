#pragma once

#include <vector>
#include "Model.h"

class Scene {
public:
    void AddModel(Model* model) {
        if (model)
            models.push_back(model);
    }

    void UpdateBones() {
        for (Model* model : models) {
            if (!model)
                continue;
            for (Bone& bone : model->bones)
                bone.UpdateGlobal();
        }
    }

    std::vector<Model*> models;
};
