// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Decal Projector of a GameObject (docs/specs/decal-projector.md): Lua `DecalProjector(scene,
// entity)` and C++ scripts. It ADDS a Decal Projector when the GameObject has none, and the Mesh it
// draws with (defaultMaterial) when it has no Mesh. Main thread only (ECS).

#ifndef DECAL_PROJECTOR_H
#define DECAL_PROJECTOR_H

#include "object/EntityHandle.h"
#include "component/DecalProjectorComponent.h"
#include "math/Vector3.h"
#include "texture/Material.h"

#include <string>

namespace jasperengine{

    class JASPERENGINE_API DecalProjector: public EntityHandle{

    public:
        DecalProjector(Scene* scene, Entity entity);
        virtual ~DecalProjector();

        DecalProjector(const DecalProjector& rhs);
        DecalProjector& operator=(const DecalProjector& rhs);
        DecalProjector(DecalProjector&& rhs) noexcept = default;
        DecalProjector& operator=(DecalProjector&& rhs) noexcept = default;

        // the material a new projector's Mesh draws with: the built-in Lit, alpha blended (the
        // texture's alpha cuts the decal's shape), so it takes the scene's lights and shadows
        static Material defaultMaterial();

        void setEnabled(bool enabled);
        bool isEnabled() const;
        // width, height and projection depth of the box; a component that is not finite or not
        // above 0 logs an error and changes nothing
        void setSize(Vector3 size);
        Vector3 getSize() const;
        // 0..90 degrees
        void setMaxAngle(float degrees);
        float getMaxAngle() const;
        // 0 or more, world units
        void setSurfaceOffset(float offset);
        float getSurfaceOffset() const;
        // 0 or more
        void setDepthBias(float bias);
        float getDepthBias() const;
        // the decal's image: the Mesh material's main texture, as Mesh:setTexture ("" none)
        void setTexture(const std::string& path);

        // triangles in the Mesh as last built (0: the box covers no surface)
        int getTriangles() const;
        // builds the Mesh again on the next update (after moving a surface in the box)
        void rebuild();
    };

}

#endif //DECAL_PROJECTOR_H
