// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/skeleton-sharing-spring-bones-variations.md Part B, R21-R32, D4-D6)
// - Purpose: the one late pass of Spring Bones. Registered right before RenderSystem, so it runs
//   after every other bone driver of the frame (the Animation Player, the Animator and its IK, the
//   Pose Animator, the lattices, the Vertex Animator, a ragdoll's interpolation, the scripts'
//   update) and before the world matrices and palettes are built.
// - Each chain reads its bones' local pose as the drivers left it (a bone whose rotation is still
//   what the spring wrote last frame was not written: its last animated rotation is used), steps
//   the kernel (anim::SpringChainSim) and writes the bones' local rotations. A skin whose palette
//   an Animator writes gets its simulated joints' matrices written here too.
// - Nothing runs while the system is paused (edit mode), the component or its chain is disabled,
//   the Device Tier turns Spring Bones off, a Ragdoll above it is simulated, or the Animator above
//   it culls; the bones are given back their animated rotation then, and the chains reset when
//   they run again.

#ifndef SPRINGBONESSYSTEM_H
#define SPRINGBONESSYSTEM_H

#include "SubSystem.h"

#include <string>

namespace jasperengine{

    struct SpringBonesComponent;

    class JASPERENGINE_API SpringBonesSystem : public SubSystem {
    public:
        SpringBonesSystem(Scene* scene);
        virtual ~SpringBonesSystem();

        void load() override;
        void draw() override;
        void destroy() override;
        void update(double dt) override;

        // why the component does not run now ("" when it runs): disabled, the tier, a ragdoll,
        // culled
        std::string pausedReason(Entity entity) const;
        // chains bound again at the next update, from the animated pose
        void reset(Entity entity);

    private:
        void bind(Entity entity, SpringBonesComponent& springs);
        void stop(SpringBonesComponent& springs);
        void simulate(Entity entity, SpringBonesComponent& springs, float dt);
        bool ragdollSimulated(Entity entity) const;
        bool animatorCulled(Entity entity) const;
    };

}

#endif //SPRINGBONESSYSTEM_H
