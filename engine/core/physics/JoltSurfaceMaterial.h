// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The surface of one collider of a 3D body as Jolt sees it (physics-3d 6.1.4): one per collider,
// and one per part with a material of its own (docs/specs/physics-gameplay-volumes.md R22),
// set on its leaf shape (ConvexShape::SetMaterial, the mesh and heightfield material lists), so
// the contact listener and the combine functions find it from a contact's sub-shape id.
// - friction / restitution / the combine modes: the collider's resolved PhysicsMaterial (its own,
//   else the body's); NONE modes = no material, the body's legacy friction and restitution apply.
// - isTrigger: contacts with this collider are sensor contacts (Unity Collider.isTrigger).
// - Written only on the main thread between steps; Jolt's job threads read it during a step.

#ifndef JOLT_SURFACE_MATERIAL_H
#define JOLT_SURFACE_MATERIAL_H

#ifdef JASPERENGINE_PHYSICS_3D

#include "component/PhysicsCommon.h"

#include "Jolt/Jolt.h"
#include "Jolt/Physics/Collision/PhysicsMaterial.h"

#include <cstdint>
#include <cstring>
#include <memory>
#include <atomic>
#include <string>

namespace jasperengine{

    class PhysicsMaterialRuntime;

    class JoltSurfaceMaterial : public JPH::PhysicsMaterial{
    public:
        // its debug name, by its text: what tells it from Jolt's own materials (one virtual call,
        // no JPH RTTI to register). Not by the name's address: the optimiser reads a literal's
        // address straight into each unit, and a build that does not merge equal literals across
        // units (AddressSanitizer, MSVC without /GF) or a second module (a DLL) has its own copy,
        // so rays read in one unit missed every part. Another material's name differs at once
        // ("Default", "Unknown"), ours is 20 bytes: nothing beside a narrow-phase hit
        static inline constexpr char typeName[] = "JoltSurfaceMaterial";

        float friction = 0.0f;
        float restitution = 0.0f;
        PhysicsMaterialCombine frictionCombine = PhysicsMaterialCombine::NONE;
        PhysicsMaterialCombine bounceCombine = PhysicsMaterialCombine::NONE;
        bool isTrigger = false;
        uint32_t colliderIndex = 0;
        // docs/specs/physics-gameplay-volumes.md R22: the part of the collider it is the surface of
        // (a submesh slot, a terrain layer), -1 for the collider's own; set with setPart
        int part = -1;
        // a part's own .physicsmaterial (resolved again whenever the materials are)
        std::string partPath;
        // the material it was resolved from (null: none), what hits and contacts report
        std::shared_ptr<PhysicsMaterialRuntime> resolved;

        virtual const char* GetDebugName() const override { return typeName; }

        ~JoltSurfaceMaterial() override{
            if (part >= 0) liveParts.fetch_sub(1, std::memory_order_relaxed);
        }

        void setPart(int value){
            if (part < 0 && value >= 0) liveParts.fetch_add(1, std::memory_order_relaxed);
            if (part >= 0 && value < 0) liveParts.fetch_sub(1, std::memory_order_relaxed);
            part = value;
        }

        // some shape has parts: without any, hits and contacts skip the sub-shape material lookup
        // (R35: the feature off costs nothing)
        static bool anyParts(){
            return liveParts.load(std::memory_order_relaxed) > 0;
        }

        bool hasMaterial() const { return frictionCombine != PhysicsMaterialCombine::NONE; }

        // the surface of a sub-shape of a body, null when the leaf has none of ours
        static const JoltSurfaceMaterial* of(const JPH::PhysicsMaterial* material){
            const char* name = material ? material->GetDebugName() : nullptr;
            // our own name object (always, inside one module) needs no compare of the text
            return (name && (name == typeName || std::strcmp(name, typeName) == 0)) ? static_cast<const JoltSurfaceMaterial*>(material) : nullptr;
        }

        // the part of a hit or contact's sub-shape, -1 for a collider's own surface
        static int partOf(const JPH::PhysicsMaterial* material){
            const JoltSurfaceMaterial* surface = of(material);
            return surface ? surface->part : -1;
        }

    private:
        static inline std::atomic<int> liveParts{0};
    };

}

#endif

#endif //JOLT_SURFACE_MATERIAL_H
