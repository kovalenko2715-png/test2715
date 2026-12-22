// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef CAMERA_H
#define CAMERA_H

#include "GameObject.h"
#include "math/Ray.h"
#include "camera/CameraType.h"

namespace jasperengine{

    struct CameraComponent;
    enum class TransparencyMode : int; // render/OrderIndependentTransparency.h

    class JASPERENGINE_API Camera: public GameObject{

    private:
        static constexpr float ELEVATION_DOT_LIMIT = 0.9998477f; // sin(89 degrees)

        void applyOrthoDefaults(CameraComponent& cameraComponent);
        void applyPerspectiveDefaults(CameraComponent& cameraComponent);

    public:

        // component checkbox (Unity Behaviour.enabled): a disabled Camera renders nothing (the
        // scene's camera then gives the display its UI only: No cameras rendering)
        void setEnabled(bool enabled);
        bool isEnabled() const;
        // renders this frame: enabled, its GameObject active in the hierarchy, and a render-to-texture
        // camera (into its texture) or the scene's camera (to the display: Scene::drawsWorldThrough)
        bool isRendering() const;
        Camera(Scene* scene);
        Camera(Scene* scene, Entity entity);
        virtual ~Camera();

        Camera(const Camera& rhs);
        Camera& operator=(const Camera& rhs);
        Camera(Camera&& rhs) noexcept;
        Camera& operator=(Camera&& rhs) noexcept;

        void activate();

        void setOrtho(float left, float right, float bottom, float top, float nearValue, float farValue);
        // yfov: the vertical field of view in the default angle unit (degrees unless changed)
        void setPerspective(float yfov, float aspect, float nearValue, float farValue);

        void setAutoResize(bool autoResize);
        bool isAutoResize() const;

        // Unity's orthographic Size (S94 F28): half the view's height in world units, the width
        // following the aspect; 0 turns it off (the clips stay as set)
        void setOrthographicSize(float size);
        float getOrthographicSize() const;

        void setNearClip(float nearValue);
        float getNearClip() const;

        void setFarClip(float farValue);
        float getFarClip() const;

        void setLeftClip(float left);
        float getLeftClip() const;

        void setRightClip(float right);
        float getRightClip() const;

        void setBottomClip(float bottom);
        float getBottomClip() const;

        void setTopClip(float top);
        float getTopClip() const;

        void setAspect(float aspect);
        float getAspect() const;

        // the vertical field of view in the default angle unit (degrees unless changed); the
        // component, the Inspector and MCP's camera.yfov hold radians
        void setYFov(float yfov);
        float getYFov() const;

        void setType(CameraType type);
        CameraType getType() const;

        // Target mode is ON for a Camera(scene) (C++ and Lua: old scripts look at the origin) and
        // OFF for the editor's GameObject > Camera and MCP create_entity, which aim with the
        // Transform rotation as Unity does; setTarget() turns it back on. While it is on the
        // view matrix is lookAt(worldPosition, worldTarget, worldUp) and the entity's Transform
        // rotation is ignored, so setRotation() followed by setTarget() leaves the rotation with
        // no effect on the view.
        void setTarget(Vector3 target);
        void setTarget(const float x, const float y, const float z);
        Vector3 getTarget() const;

        // Orient the camera from its Transform rotation instead of a target point:
        // forward becomes rotation * Vector3(0, 0, -1).
        void disableTarget();
        // true: a look-at of the target, the rotation ignored (a Camera(scene) starts so); false:
        // aimed with the Transform rotation (a camera made in the editor or by MCP starts so)
        void setUseTarget(bool useTarget);
        bool isUsingTarget() const;

        void setUp(Vector3 up);
        void setUp(const float x, const float y, const float z);
        Vector3 getUp() const;

        // the camera's +Z axis, local: it points BACK, out of the view (OpenGL's convention; the view
        // looks down -Z)
        Vector3 getDirection() const;
        Vector3 getRight() const;

        Vector3 getWorldTarget() const;

        // the view's +Z axis in the world: it points BACK, out of the view, towards the eye; the
        // way the camera looks is getWorldForward()
        Vector3 getWorldDirection() const;
        // the way the camera looks in the world (Unity's transform.forward), -getWorldDirection()
        Vector3 getWorldForward() const;
        Vector3 getWorldUp() const;
        Vector3 getWorldRight() const;

        // the matrices of the camera's last update (what the last frame drew): a move of the
        // camera or a parent since then is not in them; worldToScreenPoint, screenToWorldPoint and
        // screenToRay use the current pose
        Matrix4 getViewMatrix() const;
        Matrix4 getProjectionMatrix() const;
        Matrix4 getViewProjectionMatrix() const;
        // the view and projection now: the last update's while neither the camera nor its
        // Transform chain changed since, else composed from the current settings and world pose
        void getCurrentMatrices(Matrix4& view, Matrix4& projection) const;

        void rotateView(float angle);
        void rotatePosition(float angle);

        void elevateView(float angle);
        void elevatePosition(float angle);

        void walkForward(float distance);
        void zoom(float distance);

        void slide(float distance);
        void slideForward(float distance);
        void slideUp(float distance);

        void setRenderToTexture(bool renderToTexture);
        bool isRenderToTexture() const;

        Framebuffer* getFramebuffer();
        void setFramebufferSize(int width, int height);
        void setFramebufferFilter(TextureFilter filter);

        // a render-to-texture camera's Update Mode: Every Frame, When Visible (something drawn
        // shows its texture), Interval (every updateInterval seconds of scene time) or Via
        // Scripting (only after render()); a skipped frame keeps its last image
        void setUpdateMode(CameraUpdateMode mode);
        CameraUpdateMode getUpdateMode() const;
        void setUpdateInterval(float seconds);
        float getUpdateInterval() const;
        // off: it draws without shadows and makes no shadow map of its own
        void setRenderShadows(bool renderShadows);
        bool isRenderShadows() const;
        // renders a render-to-texture camera in the next frame, whatever its Update Mode (several
        // calls before it: one render)
        void render();

        void setTransparentSort(bool transparentSort);
        bool isTransparentSort() const;

        // Sorted, or Order Independent (weighted blended OIT for alpha-blended materials, Sorted
        // where the device cannot); the OIT depth weight's scale of view distances
        void setTransparencyMode(TransparencyMode mode);
        TransparencyMode getTransparencyMode() const;
        void setOitWeightScale(float scale);
        float getOitWeightScale() const;

        void setDepthTest(bool depthTest);
        bool isDepthTest() const;

        // Unity Camera.cullingMask: layers this camera draws (LAYER_MASK_EVERYTHING by default)
        void setCullingMask(uint32_t cullingMask);
        uint32_t getCullingMask() const;

        // Unity's WorldToScreenPoint from the camera's current pose: x, y in canvas pixels from
        // the top-left (screenToRay's and Input's), z the distance in front of the camera along
        // its view in world units (negative behind it, where x and y mean nothing)
        Vector3 worldToScreenPoint(Vector3 world) const;
        // the point in the camera's view space from its current pose (x right, y up, -z forward):
        // the side a point behind the camera is on, where worldToScreenPoint's x and y mean nothing
        Vector3 worldToViewPoint(Vector3 world) const;
        // the camera draws with an orthographic (or UI) projection
        bool isOrthographicProjection() const;
        // Unity's ScreenToWorldPoint: the world point at canvas pixel (x, y), z world units in
        // front of the camera along its view
        Vector3 screenToWorldPoint(Vector3 screen) const;
        // the ray through canvas pixel (x, y) from the near plane, from the current pose
        Ray screenToRay(float x, float y);

        float getDistanceFromTarget() const;

        void updateCamera();
    };

}

#endif //CAMERA_H
