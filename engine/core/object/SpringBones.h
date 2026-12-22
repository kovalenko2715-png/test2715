// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Spring Bones of a GameObject (docs/specs/skeleton-sharing-spring-bones-variations.md R39):
// Lua `SpringBones(scene, entity)` and `go:getComponent("SpringBones")`, and C++ scripts. It ADDS
// the component when the GameObject has none. Main thread only (ECS).

#ifndef SPRINGBONES_H
#define SPRINGBONES_H

#include "object/EntityHandle.h"
#include "component/SpringBonesComponent.h"
#include "math/Vector3.h"

#include <string>

namespace jasperengine{

    class JASPERENGINE_API SpringBones: public EntityHandle{

    public:
        SpringBones(Scene* scene, Entity entity);
        virtual ~SpringBones();

        SpringBones(const SpringBones& rhs);
        SpringBones& operator=(const SpringBones& rhs);
        SpringBones(SpringBones&& rhs) noexcept = default;
        SpringBones& operator=(SpringBones&& rhs) noexcept = default;

        void setEnabled(bool enabled);
        bool isEnabled() const;
        // every chain back to the animated pose, at rest (next update)
        void reset();
        int getChainCount() const;
        // the chain's index by name, -1 when none
        int findChain(const std::string& name) const;
        // a chain by index (0-based); an unknown index logs an error and gives a default chain
        SpringBoneChain getChain(int index) const;
        // a chain's settings (clamped to their ranges); an unknown index logs an error
        void setChain(int index, const SpringBoneChain& chain);
        // a world velocity (m/s) added to every simulated bone once, at the next update
        void addImpulse(Vector3 velocity);
    };

}

#endif //SPRINGBONES_H
