// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef POINTS_H
#define POINTS_H

#include "GameObject.h"
#include "buffer/ExternalBuffer.h"
#include "component/PointsComponent.h"
#include "ecs/ComponentFwd.h"
#include "texture/Material.h"

namespace jasperengine{

    class JASPERENGINE_API Points: public GameObject{
    private:
        // an old script's Points(scene, entity) on the GameObject of a migrated Particle System
        // (the migration removed its empty PointsComponent): the system its frame and blend
        // calls go to, with one deprecation note; null when the Points is its own
        ParticleSystemComponent* legacyParticles(const char* call) const;

    public:

        // component checkbox (Unity Behaviour.enabled): a disabled Points is skipped by its system
        void setEnabled(bool enabled);
        bool isEnabled() const;
        Points(Scene* scene);
        Points(Scene* scene, Entity entity);
        virtual ~Points();

        Points(const Points& rhs);
        Points& operator=(const Points& rhs);
        Points(Points&& rhs) noexcept;
        Points& operator=(Points&& rhs) noexcept;

        bool load();

        void setMaxPoints(unsigned int maxPoints);
        unsigned int getMaxPoints() const;

        void addPoint(PointData point);
        void addPoint(Vector3 position);
        void addPoint(float x, float y, float z);
        void addPoint(Vector3 position, Vector4 color);
        void addPoint(Vector3 position, Vector4 color, float size);
        void addPoint(Vector3 position, Vector4 color, float size, float rotation);
        void addPoint(Vector3 position, Vector4 color, float size, float rotation, Rect textureRect);

        // a copy: a reference into the points would dangle once addPoint grows them (a Lua script
        // keeps what it gets). A change goes back with updatePoint
        PointData getPoint(size_t index) const;

        void updatePoint(size_t index, PointData point);
        void updatePoint(size_t index, Vector3 position);
        void updatePoint(size_t index, float x, float y, float z);
        void updatePoint(size_t index, Vector3 position, Vector4 color);
        void updatePoint(size_t index, Vector3 position, Vector4 color, float size);
        void updatePoint(size_t index, Vector3 position, Vector4 color, float size, float rotation);
        void updatePoint(size_t index, Vector3 position, Vector4 color, float size, float rotation, Rect textureRect);

        void removePoint(size_t index);

        bool isPointVisible(size_t index);
        void setPointVisible(size_t index, bool visible) const;

        void updatePoints();
        size_t getNumPoints();

        void clearPoints();

        // frame rects are in UV units (0..1; a Sprite's frames are pixels): one outside them warns
        // once per Points. On an old system's target the frames are its Texture Sheet
        // Animation sprites (deprecated)
        void addSpriteFrame(int id, const std::string& name, Rect rect);
        void addSpriteFrame(const std::string& name, float x, float y, float width, float height);
        void addSpriteFrame(float x, float y, float width, float height);
        void addSpriteFrame(Rect rect);
        void removeSpriteFrame(int id);
        void removeSpriteFrame(const std::string& name);

        void setTexture(const std::string& path);
        void setTexture(const std::string& id, TextureData data);
        void setTexture(Framebuffer* framebuffer);

        void setTransparent(bool transparent);
        bool isTransparent() const;

        void setAutoTransparency(bool autoTransparency);
        bool isAutoTransparency() const;

        void setCustomShader(const std::string& path);
        std::string getCustomShader() const;

        void setShaderUniform(const std::string& name, const Vector4& value);
        void setShaderUniform(const std::string& name, const Vector3& value);
        void setShaderUniform(const std::string& name, const Vector2& value);
        void setShaderUniform(const std::string& name, float value);
        Vector4 getShaderUniform(const std::string& name) const;
        bool removeShaderUniform(const std::string& name);

        // shader library: a @property value (set with setShaderUniform), else the manifest
        // default; the @texture uniforms by path ("" removes one: its default binds); the
        // enabled @feature and chosen @keywords defines
        Vector4 getShaderParam(const std::string& name) const;
        // a custom-block member that follows a global shader value (Shader.setGlobal*) instead of
        // its shader uniform; "" unbinds (false when nothing changed)
        bool setShaderGlobalBinding(const std::string& member, const std::string& global);
        std::string getShaderGlobalBinding(const std::string& member) const;
        void setShaderTexture(const std::string& name, const std::string& path);
        std::string getShaderTexture(const std::string& name) const;
        void setShaderFeature(const std::string& define, bool enabled);
        bool isShaderFeatureEnabled(const std::string& define) const;
        // AUTO keeps the built-in state: alpha blending, depth writes on. On an old system's
        // target both are its Renderer module's (deprecated)
        void setBlendMode(MaterialBlendMode blendMode);
        MaterialBlendMode getBlendMode() const;
        void setDepthWrite(MaterialDepthWrite depthWrite);
        MaterialDepthWrite getDepthWrite() const;
        // stencil test/write and colour channels (MaterialColorWriteBits, -1 AUTO); AUTO takes
        // the shader's @state, else stencil off and every channel. getStencil gives a copy:
        // set it back after changing a field
        void setStencil(const MaterialStencil& stencil);
        MaterialStencil getStencil() const;
        void setColorWrite(int colorWrite);
        int getColorWrite() const;
    };
}

#endif //POINTS_H
