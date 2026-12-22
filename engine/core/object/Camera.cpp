// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "Camera.h"
#include <cmath>
#include <algorithm>

#include "util/Angle.h"
#include "Engine.h"
#include "subsystem/RenderSystem.h"
#include "subsystem/TransformPropagation.h"
#include "component/CameraComponent.h"
#include "component/PixelPerfectCameraComponent.h"
#include "component/Transform.h"
#include "Log.h"
#include "Scene.h"

using namespace jasperengine;

namespace {

    // whether the Transform of `entity` or one of its parents moved since the last transform pass
    bool cameraTransformChanged(Scene& scene, Entity entity){
        const Transform* transform = scene.findComponent<Transform>(entity);
        while (transform){
            if (transform->needUpdate)
                return true;
            if (transform->parent == NULL_ENTITY)
                break;
            transform = scene.findComponent<Transform>(transform->parent);
        }
        return false;
    }

}

Camera::Camera(Scene* scene): GameObject(scene){
    addComponent<CameraComponent>();

    CameraComponent& cameraComponent = getComponent<CameraComponent>();
    applyPerspectiveDefaults(cameraComponent);
    // default CameraComponent is CAMERA_UI
    cameraComponent.type = CameraType::CAMERA_PERSPECTIVE;

    Transform& transform = getComponent<Transform>();
    transform.position = Vector3(0.0, 0.0, 1.0);
}

Camera::Camera(Scene* scene, Entity entity): GameObject(scene, entity){
}

Camera::~Camera(){
}

Camera::Camera(const Camera& rhs) = default;
Camera& Camera::operator=(const Camera& rhs) = default;
Camera::Camera(Camera&& rhs) noexcept = default;
Camera& Camera::operator=(Camera&& rhs) noexcept = default;

void Camera::applyOrthoDefaults(CameraComponent& cameraComponent){
    cameraComponent.leftClip = 0;
    cameraComponent.rightClip = Engine::getCanvasWidth();
    cameraComponent.bottomClip = 0;
    cameraComponent.topClip = Engine::getCanvasHeight();
    cameraComponent.nearClip = DEFAULT_ORTHO_NEAR;
    cameraComponent.farClip = DEFAULT_ORTHO_FAR;
}

void Camera::applyPerspectiveDefaults(CameraComponent& cameraComponent){
    cameraComponent.yfov = 0.75;

    if (Engine::getCanvasWidth() != 0 && Engine::getCanvasHeight() != 0) {
        cameraComponent.aspect = (float) Engine::getCanvasWidth() / (float) Engine::getCanvasHeight();
    }else{
        cameraComponent.aspect = 1.0;
    }

    cameraComponent.nearClip = DEFAULT_PERSPECTIVE_NEAR;
    cameraComponent.farClip = DEFAULT_PERSPECTIVE_FAR;
}

void Camera::activate(){
    scene->setCamera(entity);
}

void Camera::setOrtho(float left, float right, float bottom, float top, float nearValue, float farValue){
    CameraComponent& camera = getComponent<CameraComponent>();

    camera.type = CameraType::CAMERA_ORTHO;

    camera.leftClip = left;
    camera.rightClip = right;
    camera.bottomClip = bottom;
    camera.topClip = top;
    camera.nearClip = nearValue;
    camera.farClip = farValue;
    
    camera.autoResize = false;

    camera.needUpdate = true;
    markChanged<CameraComponent>();
}

void Camera::setPerspective(float yfov, float aspect, float nearValue, float farValue){
    CameraComponent& camera = getComponent<CameraComponent>();

    camera.type = CameraType::CAMERA_PERSPECTIVE;

    camera.yfov = Angle::defaultToRad(yfov);
    camera.aspect = aspect;
    camera.nearClip = nearValue;
    camera.farClip = farValue;
    
    camera.autoResize = false;

    camera.needUpdate = true;
    markChanged<CameraComponent>();
}

void Camera::setAutoResize(bool autoResize){
    CameraComponent& camera = getComponent<CameraComponent>();

    if (camera.autoResize != autoResize){
        camera.autoResize = autoResize;

        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

bool Camera::isAutoResize() const{
    CameraComponent& camera = getComponent<CameraComponent>();

    return camera.autoResize;
}

void Camera::setOrthographicSize(float size){
    CameraComponent& camera = getComponent<CameraComponent>();

    if (!std::isfinite(size) || size < 0.0f){
        Log::error("Camera orthographicSize must be 0 (off) or more, not %f", size);
        return;
    }
    if (camera.orthographicSize != size){
        camera.orthographicSize = size;

        // the aspect of what it draws into now (the clips follow it from the next update)
        if (size > 0.0f){
            if (camera.renderToTexture)
                scene->getSystem<RenderSystem>()->updateCameraSize(entity);
            else if (scene->getCamera() == entity)
                scene->updateCameraSize();
        }

        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

float Camera::getOrthographicSize() const{
    CameraComponent& camera = getComponent<CameraComponent>();

    return camera.orthographicSize;
}

void Camera::setNearClip(float nearValue){
    CameraComponent& camera = getComponent<CameraComponent>();

    if (camera.nearClip != nearValue){
        camera.nearClip = nearValue;

        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

float Camera::getNearClip() const{
    CameraComponent& camera = getComponent<CameraComponent>();

    return camera.nearClip;
}

void Camera::setFarClip(float farValue){
    CameraComponent& camera = getComponent<CameraComponent>();

    if (camera.farClip != farValue){
        camera.farClip = farValue;

        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

float Camera::getFarClip() const{
    CameraComponent& camera = getComponent<CameraComponent>();

    return camera.farClip;
}

void Camera::setLeftClip(float left){
    CameraComponent& camera = getComponent<CameraComponent>();

    if (camera.leftClip != left){
        camera.leftClip = left;

        // bounds set by hand: neither the canvas nor an Orthographic Size overwrites them
        camera.autoResize = false;
        camera.orthographicSize = 0.0f;

        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

float Camera::getLeftClip() const{
    CameraComponent& camera = getComponent<CameraComponent>();

    return camera.leftClip;
}

void Camera::setRightClip(float right){
    CameraComponent& camera = getComponent<CameraComponent>();

    if (camera.rightClip != right){
        camera.rightClip = right;

        // bounds set by hand: neither the canvas nor an Orthographic Size overwrites them
        camera.autoResize = false;
        camera.orthographicSize = 0.0f;

        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

float Camera::getRightClip() const{
    CameraComponent& camera = getComponent<CameraComponent>();

    return camera.rightClip;
}

void Camera::setBottomClip(float bottom){
    CameraComponent& camera = getComponent<CameraComponent>();

    if (camera.bottomClip != bottom){
        camera.bottomClip = bottom;

        // bounds set by hand: neither the canvas nor an Orthographic Size overwrites them
        camera.autoResize = false;
        camera.orthographicSize = 0.0f;

        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

float Camera::getBottomClip() const{
    CameraComponent& camera = getComponent<CameraComponent>();

    return camera.bottomClip;
}

void Camera::setTopClip(float top){
    CameraComponent& camera = getComponent<CameraComponent>();

    if (camera.topClip != top){
        camera.topClip = top;

        // bounds set by hand: neither the canvas nor an Orthographic Size overwrites them
        camera.autoResize = false;
        camera.orthographicSize = 0.0f;

        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

float Camera::getTopClip() const{
    CameraComponent& camera = getComponent<CameraComponent>();

    return camera.topClip;
}

void Camera::setAspect(float aspect){
    CameraComponent& camera = getComponent<CameraComponent>();

    if (camera.aspect != aspect){
        camera.aspect = aspect;

        camera.autoResize = false;

        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

float Camera::getAspect() const{
    CameraComponent& camera = getComponent<CameraComponent>();

    return camera.aspect;
}

void Camera::setYFov(float yfov){
    CameraComponent& camera = getComponent<CameraComponent>();

    if (camera.yfov != Angle::defaultToRad(yfov)){
        camera.yfov = Angle::defaultToRad(yfov);

        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

float Camera::getYFov() const{
    CameraComponent& camera = getComponent<CameraComponent>();

    return Angle::radToDefault(camera.yfov);
}

void Camera::setType(CameraType type){
    CameraComponent& camera = getComponent<CameraComponent>();
    
    if (camera.type != type){
        camera.type = type;

        if (camera.type == CameraType::CAMERA_PERSPECTIVE){
            applyPerspectiveDefaults(camera);
        }else{
            applyOrthoDefaults(camera);
        }

        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

CameraType Camera::getType() const{
    CameraComponent& camera = getComponent<CameraComponent>();
    
    return camera.type;
}

void Camera::setTarget(Vector3 target){
    CameraComponent& camera = getComponent<CameraComponent>();

    if (camera.target != target){
        camera.target = target;

        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
    camera.useTarget = true;
}

void Camera::setTarget(const float x, const float y, const float z){
    setTarget(Vector3(x,y,z));
}

Vector3 Camera::getTarget() const{
    CameraComponent& camera = getComponent<CameraComponent>();
    return camera.target;
}

void Camera::disableTarget(){
    setUseTarget(false);
}

void Camera::setUseTarget(bool useTarget){
    CameraComponent& camera = getComponent<CameraComponent>();
    if (camera.useTarget != useTarget){
        camera.useTarget = useTarget;
        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

bool Camera::isUsingTarget() const{
    CameraComponent& camera = getComponent<CameraComponent>();
    return camera.useTarget;
}

void Camera::setUp(Vector3 up){
    CameraComponent& camera = getComponent<CameraComponent>();
    
    if (camera.up != up){
        camera.up = up;

        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

void Camera::setUp(const float x, const float y, const float z){
    setUp(Vector3(x,y,z));
}

Vector3 Camera::getUp() const{
    CameraComponent& camera = getComponent<CameraComponent>();
    return camera.up;
}

Vector3 Camera::getDirection() const{
    CameraComponent& camera = getComponent<CameraComponent>();
    return camera.direction;
}

Vector3 Camera::getRight() const{
    CameraComponent& camera = getComponent<CameraComponent>();
    return camera.right;
}

Vector3 Camera::getWorldTarget() const{
    CameraComponent& camera = getComponent<CameraComponent>();
    return camera.worldTarget;
}

Vector3 Camera::getWorldDirection() const{
    CameraComponent& camera = getComponent<CameraComponent>();
    return camera.worldDirection;
}

Vector3 Camera::getWorldForward() const{
    CameraComponent& camera = getComponent<CameraComponent>();
    return -camera.worldDirection;
}

Vector3 Camera::getWorldUp() const{
    CameraComponent& camera = getComponent<CameraComponent>();
    return camera.worldUp;
}

Vector3 Camera::getWorldRight() const{
    CameraComponent& camera = getComponent<CameraComponent>();
    return camera.worldRight;
}

Matrix4 Camera::getViewMatrix() const{
    CameraComponent& camera = getComponent<CameraComponent>();
    return camera.viewMatrix;
}

Matrix4 Camera::getProjectionMatrix() const{
    CameraComponent& camera = getComponent<CameraComponent>();
    return camera.projectionMatrix;
}

Matrix4 Camera::getViewProjectionMatrix() const{
    CameraComponent& camera = getComponent<CameraComponent>();
    return camera.viewProjectionMatrix;
}

void Camera::rotateView(float angle){
    if (angle != 0){
        CameraComponent& camera = getComponent<CameraComponent>();
        Transform& transf = getComponent<Transform>();

        if (camera.useTarget){
            Vector3 viewCenter = camera.target - transf.position;

            Matrix4 rotation;
            rotation = Matrix4::rotateMatrix(angle, camera.up);
            viewCenter = rotation * viewCenter;

            camera.target = viewCenter + transf.position;
        }else{
            Quaternion rotation;
            rotation.fromAngleAxis(angle, camera.up);
            transf.rotation = rotation * transf.rotation;
            transf.needUpdate = true;
            markChanged<Transform>();
        }

        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

void Camera::rotatePosition(float angle){
    if (angle != 0){
        CameraComponent& camera = getComponent<CameraComponent>();
        Transform& transf = getComponent<Transform>();

        Vector3 positionCenter = transf.position - camera.target;

        Matrix4 rotation;
        rotation = Matrix4::rotateMatrix(angle, camera.up);
        positionCenter = rotation * positionCenter;

        transf.position = positionCenter + camera.target;

        transf.needUpdate = true;
        markChanged<Transform>();
        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

void Camera::elevateView(float angle){
    if (angle != 0){
        CameraComponent& camera = getComponent<CameraComponent>();
        Transform& transf = getComponent<Transform>();

        if (camera.useTarget){
            Vector3 viewCenter = camera.target - transf.position;
            Vector3 dirNorm = viewCenter.normalized();

            // Clamp elevation to prevent flipping over the poles (~89 degrees)
            float dotUp = dirNorm.dotProduct(camera.up);
            if (dotUp < -ELEVATION_DOT_LIMIT && angle < 0) return;
            if (dotUp >  ELEVATION_DOT_LIMIT && angle > 0) return;

            Matrix4 rotation;
            rotation = Matrix4::rotateMatrix(angle, viewCenter.crossProduct(camera.up));
            viewCenter = rotation * viewCenter;

            camera.target = viewCenter + transf.position;
        }else{
            Quaternion rotation;
            rotation.fromAngleAxis(angle, camera.right);
            transf.rotation = rotation * transf.rotation;
            transf.needUpdate = true;
            markChanged<Transform>();
        }

        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

void Camera::elevatePosition(float angle){
    if (angle != 0){
        CameraComponent& camera = getComponent<CameraComponent>();
        Transform& transf = getComponent<Transform>();

        Vector3 positionCenter = transf.position - camera.target;
        Vector3 dirNorm = (-positionCenter).normalize();

        // Clamp elevation to prevent flipping over the poles (~89 degrees)
        float dotUp = dirNorm.dotProduct(camera.up);
        if (dotUp < -ELEVATION_DOT_LIMIT && angle > 0) return;
        if (dotUp >  ELEVATION_DOT_LIMIT && angle < 0) return;

        Matrix4 rotation;
        rotation = Matrix4::rotateMatrix(angle, positionCenter.crossProduct(camera.up));
        positionCenter = rotation * positionCenter;

        transf.position = positionCenter + camera.target;

        transf.needUpdate = true;
        markChanged<Transform>();
        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

void Camera::walkForward(float distance){
    if (distance != 0){
        CameraComponent& camera = getComponent<CameraComponent>();
        Transform& transf = getComponent<Transform>();

        Vector3 walkVector = camera.up.crossProduct(camera.right);
        walkVector.normalize();

        camera.target = camera.target + (walkVector * distance);
        transf.position = transf.position + (walkVector * distance);

        transf.needUpdate = true;
        markChanged<Transform>();
        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

void Camera::zoom(float distance){
    if (distance != 0){
        CameraComponent& camera = getComponent<CameraComponent>();
        Transform& transf = getComponent<Transform>();

        transf.position = transf.position - (camera.direction * distance);

        transf.needUpdate = true;
        markChanged<Transform>();
    }
}

void Camera::slide(float distance){
    if (distance != 0){
        CameraComponent& camera = getComponent<CameraComponent>();
        Transform& transf = getComponent<Transform>();

        camera.target = camera.target + (camera.right * distance);
        transf.position = transf.position + (camera.right * distance);

        transf.needUpdate = true;
        markChanged<Transform>();
        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

void Camera::slideForward(float distance){
    if (distance != 0){
        CameraComponent& camera = getComponent<CameraComponent>();
        Transform& transf = getComponent<Transform>();

        camera.target = camera.target - (camera.direction * distance);
        transf.position = transf.position - (camera.direction * distance);

        transf.needUpdate = true;
        markChanged<Transform>();
        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

void Camera::slideUp(float distance){
    if (distance != 0){
        CameraComponent& camera = getComponent<CameraComponent>();
        Transform& transf = getComponent<Transform>();

        Vector3 slideVector = camera.direction.crossProduct(camera.right);
        slideVector.normalize();

        camera.target = camera.target + (slideVector * distance);
        transf.position = transf.position + (slideVector * distance);

        transf.needUpdate = true;
        markChanged<Transform>();
        camera.needUpdate = true;
        markChanged<CameraComponent>();
    }
}

void Camera::setRenderToTexture(bool renderToTexture){
    CameraComponent& camera = getComponent<CameraComponent>();

	if (camera.renderToTexture != renderToTexture){
		camera.renderToTexture = renderToTexture;
		camera.needUpdate = true; // render target orientation can differ (GL)
		markChanged<CameraComponent>();
	}
}

bool Camera::isRenderToTexture() const{
    CameraComponent& camera = getComponent<CameraComponent>();

	return camera.renderToTexture;
}

Framebuffer* Camera::getFramebuffer(){
    CameraComponent& camera = getComponent<CameraComponent>();

	return camera.framebuffer;
}

void Camera::setFramebufferSize(int width, int height){
    CameraComponent& camera = getComponent<CameraComponent>();

    if ((camera.framebufferWidth != (unsigned int)width) || (camera.framebufferHeight != (unsigned int)height)){
        camera.framebufferWidth = width;
        camera.framebufferHeight = height;

        camera.framebuffer->setWidth(width);
        camera.framebuffer->setHeight(height);

        if (camera.renderToTexture){
            scene->getSystem<RenderSystem>()->updateFramebuffer(camera);
            scene->getSystem<RenderSystem>()->updateCameraSize(entity);
        }
    }
}

void Camera::setFramebufferFilter(TextureFilter filter){
    CameraComponent& camera = getComponent<CameraComponent>();

	camera.framebufferFilter = filter;

	camera.framebuffer->setMinFilter(filter);
	camera.framebuffer->setMagFilter(filter);

	if (camera.renderToTexture){
		scene->getSystem<RenderSystem>()->updateFramebuffer(camera);
	}
}

void Camera::setUpdateMode(CameraUpdateMode mode){
    getComponent<CameraComponent>().updateMode = mode;
}

CameraUpdateMode Camera::getUpdateMode() const{
    return getComponent<CameraComponent>().updateMode;
}

void Camera::setUpdateInterval(float seconds){
    if (std::isfinite(seconds))
        getComponent<CameraComponent>().updateInterval = std::max(seconds, 0.001f);
}

float Camera::getUpdateInterval() const{
    return getComponent<CameraComponent>().updateInterval;
}

void Camera::setRenderShadows(bool renderShadows){
    getComponent<CameraComponent>().renderShadows = renderShadows;
}

bool Camera::isRenderShadows() const{
    return getComponent<CameraComponent>().renderShadows;
}

void Camera::render(){
    if (std::shared_ptr<RenderSystem> renderSystem = scene->getSystem<RenderSystem>())
        renderSystem->requestCameraRender(entity);
}

void Camera::setTransparencyMode(TransparencyMode mode){
    getComponent<CameraComponent>().transparencyMode = mode;
}

TransparencyMode Camera::getTransparencyMode() const{
    return getComponent<CameraComponent>().transparencyMode;
}

void Camera::setOitWeightScale(float scale){
    if (std::isfinite(scale))
        getComponent<CameraComponent>().oitWeightScale = std::max(scale, 0.0001f);
}

float Camera::getOitWeightScale() const{
    return getComponent<CameraComponent>().oitWeightScale;
}

void Camera::setTransparentSort(bool transparentSort){
    CameraComponent& camera = getComponent<CameraComponent>();

    camera.transparentSort = transparentSort;
}

bool Camera::isTransparentSort() const{
    CameraComponent& camera = getComponent<CameraComponent>();

    return camera.transparentSort;
}

void Camera::setDepthTest(bool depthTest){
    CameraComponent& camera = getComponent<CameraComponent>();

    camera.depthTest = depthTest;
}

bool Camera::isDepthTest() const{
    CameraComponent& camera = getComponent<CameraComponent>();

    return camera.depthTest;
}

void Camera::setCullingMask(uint32_t cullingMask){
    getComponent<CameraComponent>().cullingMask = cullingMask;
}

uint32_t Camera::getCullingMask() const{
    return getComponent<CameraComponent>().cullingMask;
}

void Camera::getCurrentMatrices(Matrix4& view, Matrix4& projection) const{
    CameraComponent& camera = getComponent<CameraComponent>();
    Transform& transform = getComponent<Transform>();

    // unchanged since its update: what was drawn (a Pixel Perfect Camera's snap included)
    if (!camera.needUpdate && !cameraTransformChanged(*scene, entity)){
        view = camera.viewMatrix;
        projection = camera.projectionMatrix;
        return;
    }

    // RenderSystem::updateCameraView sizes an Orthographic Size's clips before it composes,
    // unless a Pixel Perfect Camera drives them
    float clips[4] = {camera.leftClip, camera.rightClip, camera.bottomClip, camera.topClip};
    if (RenderSystem::usesOrthographicSize(camera) && !scene->findComponent<PixelPerfectCameraComponent>(entity)){
        const float aspect = (std::isfinite(camera.aspect) && camera.aspect > 0.0f) ? camera.aspect : 1.0f;
        clips[0] = -camera.orthographicSize * aspect;
        clips[1] = camera.orthographicSize * aspect;
        clips[2] = -camera.orthographicSize;
        clips[3] = camera.orthographicSize;
    }
    RenderSystem::CameraMatrices matrices;
    RenderSystem::composeCameraMatrices(camera, transform, computeWorldPose(*scene, entity), matrices, clips);
    view = matrices.view;
    projection = matrices.projection;
}

Vector3 Camera::worldToScreenPoint(Vector3 world) const{
    Matrix4 view;
    Matrix4 projection;
    getCurrentMatrices(view, projection);

    const Vector3 eye = view * world;
    const Vector4 clip = projection * Vector4(eye.x, eye.y, eye.z, 1.0f);
    float x = 0.0f;
    float y = 0.0f;
    if (clip.w != 0.0f){
        // NDC to canvas pixels from the top-left, as screenToRay reads them
        x = (clip.x / clip.w + 1.0f) * 0.5f * Engine::getCanvasWidth();
        y = (1.0f - clip.y / clip.w) * 0.5f * Engine::getCanvasHeight();
    }
    // the distance in front of the camera along its view (Unity's z): negative behind it
    return Vector3(x, y, -eye.z);
}

Vector3 Camera::worldToViewPoint(Vector3 world) const{
    Matrix4 view;
    Matrix4 projection;
    getCurrentMatrices(view, projection);
    return view * world;
}

bool Camera::isOrthographicProjection() const{
    const CameraType type = getComponent<CameraComponent>().type;
    return type == CameraType::CAMERA_ORTHO || type == CameraType::CAMERA_UI;
}

Vector3 Camera::screenToWorldPoint(Vector3 screen) const{
    Matrix4 view;
    Matrix4 projection;
    getCurrentMatrices(view, projection);

    const float ndcX = (2.0f * screen.x) / Engine::getCanvasWidth() - 1.0f;
    const float ndcY = 1.0f - (2.0f * screen.y) / Engine::getCanvasHeight();
    // the pixel's line in view space, from the near plane to the far one; the point on it at
    // distance screen.z in front of the camera
    const Matrix4 inverseProjection = projection.inverse();
    Vector4 nearPoint = inverseProjection * Vector4(ndcX, ndcY, -1.0f, 1.0f);
    Vector4 farPoint = inverseProjection * Vector4(ndcX, ndcY, 1.0f, 1.0f);
    nearPoint.divideByW();
    farPoint.divideByW();
    const Vector3 nearEye(nearPoint.x, nearPoint.y, nearPoint.z);
    const Vector3 farEye(farPoint.x, farPoint.y, farPoint.z);
    const float span = nearEye.z - farEye.z;
    const float t = span != 0.0f ? (screen.z + nearEye.z) / span : 0.0f;
    const Vector3 eye = nearEye + (farEye - nearEye) * t;
    return view.inverse() * eye;
}

Ray Camera::screenToRay(float x, float y){
    CameraComponent& camera = getComponent<CameraComponent>();
    Matrix4 view;
    Matrix4 projection;
    getCurrentMatrices(view, projection);

    // Calculate normalized screen coordinates [-1, 1]
    float normalized_x = ((2.0f * x) / Engine::getCanvasWidth()) - 1.0f;
    float normalized_y = -(((2.0f * y) / Engine::getCanvasHeight()) - 1.0f);

    // Points in NDC space
    Vector4 near_point_ndc = {normalized_x, normalized_y, -1.0f, 1.0f};
    Vector4 far_point_ndc = {normalized_x, normalized_y, 1.0f, 1.0f};

    // Transform from NDC to world space using inverse view-projection matrix
    Matrix4 inverseViewProjection = (projection * view).inverse();
    Vector4 near_point_world = inverseViewProjection * near_point_ndc;
    Vector4 far_point_world = inverseViewProjection * far_point_ndc;

    // Perspective division
    near_point_world.divideByW();
    far_point_world.divideByW();

    Vector3 ray_origin = {near_point_world[0], near_point_world[1], near_point_world[2]};
    Vector3 ray_end = {far_point_world[0], far_point_world[1], far_point_world[2]};

    Vector3 ray_direction = ray_end - ray_origin;

    // For orthographic cameras, ensure the ray length is appropriate
    if (camera.type == CameraType::CAMERA_ORTHO) {
        // Scale the direction to match the far-near distance
        float length = camera.farClip - camera.nearClip;
        ray_direction = ray_direction.normalize() * length;
    }

    return Ray(ray_origin, ray_direction);
}

float Camera::getDistanceFromTarget() const {
    Transform& transform = getComponent<Transform>();
    CameraComponent& camera = getComponent<CameraComponent>();

    return (transform.position - camera.target).length();
}

void Camera::updateCamera(){
    Transform& transform = getComponent<Transform>();
    CameraComponent& camera = getComponent<CameraComponent>();

    scene->getSystem<RenderSystem>()->updateCamera(camera, transform);
}

void Camera::setEnabled(bool enabled){
    getComponent<CameraComponent>().enabled = enabled;
}

bool Camera::isEnabled() const{
    return getComponent<CameraComponent>().enabled;
}

bool Camera::isRendering() const{
    const CameraComponent& camera = getComponent<CameraComponent>();
    if (camera.renderToTexture)
        return camera.enabled && scene->isEntityActiveInHierarchy(entity);
    return scene->getCamera() == entity && scene->drawsWorldThrough(entity);
}
