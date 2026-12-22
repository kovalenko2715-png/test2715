// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef MESH_H
#define MESH_H

#include "GameObject.h"
#include "buffer/InterleavedBuffer.h"
#include "buffer/IndexBuffer.h"
#include "ecs/ComponentFwd.h"
#include <vector>
#include "texture/Material.h"
#include "lighting/LightingTypes.h"

namespace jasperengine{

    struct InstanceData;

    enum class LodFadeMode;

    class JASPERENGINE_API Mesh: public GameObject{
    public:

        // component checkbox (Unity Behaviour.enabled): a disabled Mesh is skipped by its system
        void setEnabled(bool enabled);
        bool isEnabled() const;
        Mesh(Scene* scene);
        Mesh(Scene* scene, Entity entity);
        virtual ~Mesh();

        Mesh(const Mesh& rhs);
        Mesh& operator=(const Mesh& rhs);
        Mesh(Mesh&& rhs) noexcept;
        Mesh& operator=(Mesh&& rhs) noexcept;

        bool load();

        // Unity's Mesh.vertices / normals / uv / colors / triangles (MeshSystem::createMesh): the
        // mesh's geometry from per-vertex arrays, one triangle submesh; empty arrays take
        // computed normals, uv (0, 0), white, the vertices in order. False with `error` when they
        // do not fit together. Pass a reserve on each dynamic update to reuse GPU buffers while
        // the data fits and the index format stays the same. When data exceeds the capacity, the buffer
        // grows by half or enough to fit the data and reserve, whichever is larger.
        bool setGeometry(const std::vector<Vector3>& positions, const std::vector<Vector3>& normals, const std::vector<Vector2>& uvs,
                         const std::vector<Vector4>& colors, const std::vector<uint32_t>& indices, bool dynamic, std::string& error,
                         unsigned int reserveVertices = 0, unsigned int reserveIndices = 0);

        void setTexture(const std::string& path);
        void setTexture(const std::string& id, TextureData data);
        void setTexture(Framebuffer* framebuffer);
        // a Texture as it is (one a script writes: Texture::setPixel); its sampler with it
        void setTexture(const Texture& texture);
        // what submesh 0 shows as its main texture (setTexture's): the very image a Sprite draws, so
        // a script's pixel writes into it show (a file a Sprite shows is its alpha-border-fixed entry)
        Texture getTexture() const;

        // the normal map (tangent-space, OpenGL green up) of submesh 0 / of a submesh; "" removes
        // it. On sprites, tilemaps and polygons it answers Light 2Ds whose height is above 0;
        // same size and frame layout as the colour texture (a Tilemap: submesh i is the tileset
        // whose colour texture submesh i holds, one normal map per tileset texture, same size)
        void setNormalTexture(const std::string& path);
        void setNormalTexture(unsigned int submesh, const std::string& path);
        void setNormalTexture(const std::string& id, TextureData data);
        // submesh 0's path, "" when none (the id for a normal map set from data)
        std::string getNormalTexture() const;
        std::string getNormalTexture(unsigned int submesh) const;
        
        void setColor(Vector4 color);
        void setColor(const float red, const float green, const float blue, const float alpha);
        void setColor(const float red, const float green, const float blue);
        void setAlpha(const float alpha);
        Vector4 getColor() const;
        float getAlpha() const;

        void setMaterial(const Material& material);
        Material getMaterial() const;

        void setMaterial(unsigned int submesh, const Material& material);
        Material getMaterial(unsigned int submesh) const;

        void setPrimitiveType(PrimitiveType primitiveType);
        PrimitiveType getPrimitiveType() const;

        void setPrimitiveType(unsigned int submesh, PrimitiveType primitiveType);
        PrimitiveType getPrimitiveType(unsigned int submesh) const;

        void setFaceCulling(bool faceCulling);
        bool isFaceCulling() const;

        void setFaceCulling(unsigned int submesh, bool faceCulling);
        bool isFaceCulling(unsigned int submesh) const;

        void setCastShadowsWithTexture(bool castShadowsWithTexture);
        bool isCastShadowsWithTexture() const;

        void setCastShadowsWithTexture(unsigned int submesh, bool castShadowsWithTexture);
        bool isCastShadowsWithTexture(unsigned int submesh) const;

        void setCullingMode(CullingMode cullingMode);
        CullingMode getCullingMode() const;

        void setWindingOrder(WindingOrder windingOrder);
        WindingOrder getWindingOrder() const;

        AABB getAABB() const;
        AABB getVerticesAABB() const;
        AABB getWorldAABB() const;

        // on a model made of parts (its geometry on child entities, one per glTF mesh node):
        // the parts' submeshes, numbered part after part in node order
        unsigned int getNumSubmeshes() const;
        // Unity's Mesh.vertexCount (a model made of parts: all of them)
        unsigned int getVertexCount() const;

        void setReceiveLights(bool receiveLights);
        bool isReceiveLights() const;

        void setReceiveIBL(bool receiveIBL);
        bool isReceiveIBL() const;

        void setCastShadows(bool castShadows);
        bool isCastShadows() const;
        // cached in the static shadow layer: redrawn only when it changes (docs/rendering/shadows.md)
        void setStaticShadowCaster(bool staticShadowCaster);
        bool isStaticShadowCaster() const;

        void setReceiveShadows(bool receiveShadows);
        bool isReceiveShadows() const;
        // Baked dynamic lighting (docs/specs/S105-baked-dynamic-lighting.md R14), set in the
        // editor: a contributor to the scene's bake, and its Scale In Lightmap
        bool isContributeBakedLighting() const;
        float getLightmapScale() const;
        // Light Probes (docs/specs/baked-probes-and-indirect.md R16, R57): Blend Probes or Off; a
        // change picks the mesh's lights and ambient again
        void setLightProbeUsage(LightProbeUsage usage);
        LightProbeUsage getLightProbeUsage() const;

        void setLodEnabled(bool lodEnabled);
        bool isLodEnabled() const;

        void setLodBias(float lodBias);
        float getLodBias() const;

        // Allow GPU Instancing (spec S55): its draws may batch with those of its like
        void setAllowGpuInstancing(bool allow);
        bool isAllowGpuInstancing() const;
        // Render On Top (MeshComponent::renderOnTop)
        void setRenderOnTop(bool renderOnTop);
        bool isRenderOnTop() const;
        // spec S54 R9: Fade Mode, Animate Cross-fading, Fade Transition Width (0..1) and Cull
        // Below Screen Height (share of the view, 0..1; 0 never culls)
        void setLodFadeMode(LodFadeMode mode);
        LodFadeMode getLodFadeMode() const;
        void setLodAnimateCrossFading(bool animate);
        bool isLodAnimateCrossFading() const;
        void setLodFadeTransitionWidth(float width);
        float getLodFadeTransitionWidth() const;
        void setLodCullBelow(float share);
        float getLodCullBelow() const;
        // draws this level in every view (-1: automatic again); the level the main view drew
        // last (LOD_CULLED: culled for its size)
        void forceLod(int level);
        int getForcedLod() const;
        int getCurrentLod() const;

        void setRenderInReflectionProbes(bool renderInReflectionProbes);
        bool isRenderInReflectionProbes() const;

        void setShadowsBillboard(bool shadowsBillboard);
        bool isShadowsBillboard() const;

        void setTransparent(bool transparent);
        bool isTransparent() const;

        void setAutoTransparency(bool autoTransparency);
        bool isAutoTransparency() const;

        // the .mesh asset the geometry comes from (S98 F1), read at once; "" keeps the geometry
        // as the mesh's own
        void setMeshAsset(const std::string& path);
        std::string getMeshAsset() const;

        void setCustomShader(const std::string& path);
        std::string getCustomShader() const;

        void setCustomDepthShader(const std::string& path);
        std::string getCustomDepthShader() const;

        void setShaderUniform(const std::string& name, const Vector4& value);
        void setShaderUniform(const std::string& name, const Vector3& value);
        void setShaderUniform(const std::string& name, const Vector2& value);
        void setShaderUniform(const std::string& name, float value);
        Vector4 getShaderUniform(const std::string& name) const;
        bool removeShaderUniform(const std::string& name);

        // a @texture of the shader the submesh draws with, in its material (shaderTextures; "" the
        // shader's default again); submesh 0 when not given, as setTexture
        void setShaderTexture(const std::string& name, const std::string& path);
        void setShaderTexture(const std::string& name, const std::string& path, unsigned int submesh);
        // a framebuffer (a render target, a UI Document drawn to a texture) in a @texture slot:
        // runtime only, never saved; nil removes it
        void setShaderTexture(const std::string& name, Framebuffer* framebuffer);
        void setShaderTexture(const std::string& name, Framebuffer* framebuffer, unsigned int submesh);
        std::string getShaderTexture(const std::string& name) const;
        std::string getShaderTexture(const std::string& name, unsigned int submesh) const;
        // the texture setTexture writes on a submesh: its shader's main @texture (marked main,
        // else its first), "" for the built-in Lit's base colour (a shader without @texture)
        std::string getMainTextureName(unsigned int submesh = 0) const;

        // Property Overrides (Unity's MaterialPropertyBlock, saved with the mesh, S94 F7): values
        // and textures over its materials', for every submesh or one (which wins). An empty block
        // removes them.
        void setPropertyBlock(const ShaderPropertyOverrides& block);
        void setPropertyBlock(const ShaderPropertyOverrides& block, unsigned int submesh);
        ShaderPropertyOverrides getPropertyBlock() const;
        ShaderPropertyOverrides getPropertyBlock(unsigned int submesh) const;

        void setAsMirror();
        void setAsMirror(Vector3 normal);
        void removeMirror();
        bool isMirror() const;

        void createInstancedMesh();
        void removeInstancedMesh();
        bool hasInstancedMesh() const;

        void setInstancedBillboard(bool billboard, bool cylindrical);

        void setInstancedBillboard(bool billboard);
        bool isInstancedBillboard() const;

        void setInstancedCylindricalBillboard(bool cylindricalBillboard);
        bool isInstancedCylindricalBillboard() const;

        void setMaxInstances(unsigned int maxInstances);
        unsigned int getMaxInstances() const;

        // instances shrink to nothing between fadeStart and fadeEnd (model-space distances)
        void setDistanceFade(bool distanceFade);
        bool isDistanceFade() const;

        void setFadeRange(float fadeStart, float fadeEnd);
        void setFadeStart(float fadeStart);
        float getFadeStart() const;
        void setFadeEnd(float fadeEnd);
        float getFadeEnd() const;
        // instances grow from nothing at nearFadeStart to full size at nearFadeEnd (a far level of
        // detail's inner edge; needs distanceFade); an empty range turns it off
        void setNearFadeRange(float nearFadeStart, float nearFadeEnd);
        void setNearFadeStart(float nearFadeStart);
        float getNearFadeStart() const;
        void setNearFadeEnd(float nearFadeEnd);
        float getNearFadeEnd() const;

        void setCullInstances(bool cullInstances);
        bool isCullInstances() const;
        void setCullDistance(float distance);
        float getCullDistance() const;

        void addInstance(InstanceData instance);
        void addInstance(Vector3 position);
        void addInstance(float x, float y, float z);
        void addInstance(Vector3 position, Quaternion rotation, Vector3 scale);
        void addInstance(Vector3 position, Quaternion rotation, Vector3 scale, Vector4 color);
        void addInstance(Vector3 position, Quaternion rotation, Vector3 scale, Vector4 color, Rect textureRect);

        InstanceData& getInstance(size_t index);

        // writes everything but vat0/vat1 (the Vertex Animator's state of the instance)
        void updateInstance(size_t index, InstanceData instance);
        void updateInstance(size_t index, Vector3 position);
        void updateInstance(size_t index, float x, float y, float z);
        void updateInstance(size_t index, Vector3 position, Quaternion rotation, Vector3 scale);
        void updateInstance(size_t index, Vector3 position, Quaternion rotation, Vector3 scale, Vector4 color);
        void updateInstance(size_t index, Vector3 position, Quaternion rotation, Vector3 scale, Vector4 color, Rect textureRect);

        void removeInstance(size_t index);

        bool isInstanceVisible(size_t index);
        void setInstanceVisible(size_t index, bool visible) const;

        void updateInstances();
        size_t getNumInstances();

        void clearInstances();

        // A Mesh call on a model made of parts (MeshSystem::getModelParts) acts on its parts:
        // mesh-wide setters write every part, getters read the first; calls on "submesh 0"
        // act on each part's first submesh; a submesh index counts across the parts.
        struct MeshTarget{
            Entity entity;
            MeshComponent* mesh;
        };
        // the parts, empty when it is not a model made of parts
        std::vector<Entity> getModelParts() const;
        // what a setter writes: every part, else its own mesh
        std::vector<MeshTarget> getTargetMeshes() const;
        // what a getter reads: the first part, else its own mesh
        MeshTarget getFirstMesh() const;
        // the mesh holding a model-wide submesh index (made local to it); entity NULL_ENTITY
        // when out of range (logged with `what`)
        MeshTarget findSubmesh(unsigned int& submesh, const char* what) const;
        // refused on a model made of parts (logged once per GameObject)
        bool refuseOnParts(const char* what) const;
    };
}

#endif //MESH_H
