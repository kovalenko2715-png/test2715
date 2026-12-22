// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef POSTPROCESSINGVOLUME_H
#define POSTPROCESSINGVOLUME_H

#include "object/GameObject.h"
#include "component/PostProcessingVolumeComponent.h"

#include <string>

namespace jasperengine{

    // A GameObject holding a Post-processing Volume (see PostProcessingVolumeComponent): its
    // profile's ticked fields blend over the scene's Post-processing settings by where the main
    // camera is (docs/specs/scene-rendering-controls.md R13)
    class JASPERENGINE_API PostProcessingVolume: public GameObject{

    public:
        PostProcessingVolume(Scene* scene);
        PostProcessingVolume(Scene* scene, Entity entity);
        virtual ~PostProcessingVolume();

        PostProcessingVolume(const PostProcessingVolume& rhs);
        PostProcessingVolume& operator=(const PostProcessingVolume& rhs);
        PostProcessingVolume(PostProcessingVolume&& rhs) noexcept;
        PostProcessingVolume& operator=(PostProcessingVolume&& rhs) noexcept;

        void setShape(PostProcessingVolumeShape shape);
        PostProcessingVolumeShape getShape() const;

        void setSize(Vector3 size);
        void setSize(const float x, const float y, const float z);
        Vector3 getSize() const;

        // metres, >= 0
        void setBlendDistance(float blendDistance);
        float getBlendDistance() const;

        void setPriority(int priority);
        int getPriority() const;

        // 0..1
        void setWeight(float weight);
        float getWeight() const;

        // a .postprofile path (assets-relative), or "" for none
        void setProfile(const std::string& profile);
        std::string getProfile() const;

        // the weight it blends with at the scene's camera now (0 without a readable profile)
        float getCurrentWeight() const;
    };
}

#endif //POSTPROCESSINGVOLUME_H
