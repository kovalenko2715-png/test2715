// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The World Markers of a scene (docs/specs/indicators-camera-avoidance-stick-response.md R8-R13):
// a Rect Transform placed each frame of Play where its world target is on the screen, clamped to
// the Safe Area's edge or hidden when it is not, with an Arrow child, a distance fade and a Lifetime.

#include "UISystem.h"

#include "Engine.h"
#include "Log.h"
#include "Scene.h"
#include "Screen.h"
#include "component/CameraComponent.h"
#include "component/CanvasGroupComponent.h"
#include "component/RectTransformComponent.h"
#include "component/Transform.h"
#include "component/WorldMarkerComponent.h"
#include "manager/ObjectManager.h"
#include "object/Camera.h"
#include "subsystem/RenderSystem.h"
#include "subsystem/TransformPropagation.h"
#include "util/OffscreenIndicator.h"

#include <algorithm>
#include <cmath>

using namespace jasperengine;

namespace {

    // the scene and entity a marker's target and camera are in (R9)
    struct MarkerWorld {
        Scene* scene = nullptr;
        Vector3 point;
        Scene* cameraScene = nullptr;
        Entity camera = NULL_ENTITY;
    };

    // another scene is read only while the engine runs it: a level unloaded under a HUD's marker
    // (a ping spawned into it) is a pointer that is only compared, never followed
    bool sceneReadable(Scene* own, Scene* other){
        return other && (other == own || Engine::isSceneRunning(other));
    }

    bool resolveMarker(Scene* own, const WorldMarkerComponent& marker, MarkerWorld& world){
        Scene* targetScene = marker.target != NULL_ENTITY ? (marker.targetScene ? marker.targetScene : own) : nullptr;
        if (marker.target != NULL_ENTITY){
            if (!sceneReadable(own, targetScene) || !targetScene->isEntityCreated(marker.target) ||
                !targetScene->isEntityActiveInHierarchy(marker.target) || !targetScene->findComponent<Transform>(marker.target))
                return false;
            world.point = computeWorldPose(*targetScene, marker.target).position + marker.worldOffset;
        }else{
            world.point = marker.targetPoint + marker.worldOffset;
        }
        // the camera: the one set (this scene's, or Lua's of another), else the world scene's main one
        if (marker.camera != NULL_ENTITY){
            world.cameraScene = marker.cameraScene ? marker.cameraScene : own;
            world.camera = marker.camera;
        }else{
            world.cameraScene = targetScene ? targetScene : (marker.cameraScene ? marker.cameraScene : Engine::getMainScene());
            if (!world.cameraScene) world.cameraScene = own;
            if (!sceneReadable(own, world.cameraScene))
                return false;
            world.camera = world.cameraScene->getCamera();
        }
        world.scene = targetScene ? targetScene : world.cameraScene;
        Scene* cameraScene = world.cameraScene;
        return sceneReadable(own, cameraScene) && world.camera != NULL_ENTITY && cameraScene->isEntityCreated(world.camera) &&
               cameraScene->findComponent<CameraComponent>(world.camera) && cameraScene->findComponent<Transform>(world.camera);
    }

}

// a marker's branch hidden or shown again: hiding records what it hid, showing gives back only
// those, so a child the game hid itself stays hidden
void UISystem::setMarkerBranchVisible(Entity root, bool visible){
    if (!scene->findComponent<Transform>(root))
        return;
    auto transforms = scene->getComponentArray<Transform>();
    if (!visible){
        std::vector<Entity>& hidden = markerHidden[root];
        const size_t first = transforms->getIndex(root);
        const size_t last = scene->findBranchLastIndex(root);
        for (size_t k = first; k <= last && k < transforms->size(); k++){
            Transform& transform = transforms->getComponentFromIndex(k);
            if (transform.visible){
                transform.visible = false;
                transform.needUpdate = true;
                hidden.push_back(transforms->getEntity(k));
            }
        }
        return;
    }
    auto it = markerHidden.find(root);
    if (it == markerHidden.end())
        return;
    for (Entity entity : it->second){
        if (Transform* transform = scene->findComponent<Transform>(entity)){
            transform->visible = true;
            transform->needUpdate = true;
        }
    }
    markerHidden.erase(it);
}

// what the marker wrote this frame in the matrices the draw uses: the world matrices of its branch
// are composed again now, after the late transform pass that has already run (R10)
void UISystem::propagateMarkerBranch(Entity root){
    auto transforms = scene->getComponentArray<Transform>();
    if (!scene->findComponent<Transform>(root))
        return;
    std::shared_ptr<RenderSystem> render = scene->getSystem<RenderSystem>();
    const size_t first = transforms->getIndex(root);
    const size_t last = scene->findBranchLastIndex(root);
    for (size_t k = first; k <= last && k < transforms->size(); k++){
        const Entity entity = transforms->getEntity(k);
        render->updateTransform(transforms->getComponentFromIndex(k), entity);
        scene->markChanged<Transform>(entity);
    }
}

void UISystem::updateWorldMarkers(float dt){
    auto markers = scene->getComponentArray<WorldMarkerComponent>();
    if (markers->size() == 0 || paused || editMode)
        return;

    // the screen of this scene's UI: its display camera maps canvas px to where its elements are
    const Entity ownCameraEntity = scene->getDisplayCamera();
    const CameraComponent* ownCamera = ownCameraEntity != NULL_ENTITY ? scene->findComponent<CameraComponent>(ownCameraEntity) : nullptr;
    const bool screenSpace = ownCamera && (ownCamera->type == CameraType::CAMERA_UI || ownCamera->type == CameraType::CAMERA_ORTHO) &&
                             scene->findComponent<Transform>(ownCameraEntity);

    // the Safe Area in canvas px, and canvas px per UI unit (the Canvas Scaler)
    const float canvasWidth = (float)Engine::getCanvasWidth();
    const float canvasHeight = (float)Engine::getCanvasHeight();
    const Rect safe = Screen::getSafeArea();
    const float sx = Screen::getSafeAreaCanvasWidth() > 0.0f ? canvasWidth / Screen::getSafeAreaCanvasWidth() : 1.0f;
    const float sy = Screen::getSafeAreaCanvasHeight() > 0.0f ? canvasHeight / Screen::getSafeAreaCanvasHeight() : 1.0f;
    const Vector2 uiSize = getCanvasSize();
    const float pixelsPerUnit = uiSize.x > 0.0f ? canvasWidth / uiSize.x : 1.0f;

    for (size_t i = 0; i < markers->size(); i++){
        WorldMarkerComponent& marker = markers->getComponentFromIndex(i);
        const Entity entity = markers->getEntity(i);
        if (!marker.enabled || marker.expired || !scene->isEntityActiveInHierarchy(entity))
            continue;
        Transform* transform = scene->findComponent<Transform>(entity);
        RectTransformComponent* layout = scene->findComponent<RectTransformComponent>(entity);
        if (!transform || !layout)
            continue;

        // a ping's life (game time): the GameObject goes when it ends
        if (marker.lifetime > 0.0f){
            marker.age += std::max(0.0f, dt);
            if (marker.age >= marker.lifetime){
                marker.expired = true;
                ObjectManager::destroy(scene, entity, 0.0f);
                continue;
            }
        }

        if (!screenSpace){
            if (!marker.warnedPerspective){
                marker.warnedPerspective = true;
                Log::warn("World Marker on '%s': its scene draws through a perspective camera, so its UI is not on the screen; put it "
                          "in a UI scene (or a scene with a UI or orthographic camera)", scene->getEntityName(entity).c_str());
            }
            continue;
        }

        MarkerWorld world;
        marker.resolved = resolveMarker(scene, marker, world);
        if (!marker.resolved){
            marker.onScreen = false;
            marker.clamped = false;
            if (marker.shown){
                setMarkerBranchVisible(entity, false);
                marker.shown = false;
                propagateMarkerBranch(entity);
            }
            continue;
        }

        const Camera eye(world.cameraScene, world.camera);
        const Vector3 canvas = eye.worldToScreenPoint(world.point);
        const Vector3 view = eye.worldToViewPoint(world.point);
        const Vector3 cameraPosition = computeWorldPose(*world.cameraScene, world.camera).position;
        marker.distance = (world.point - cameraPosition).length();

        const IndicatorClamp clamp = marker.offscreen == WorldMarkerOffscreen::ClampToEdge ? IndicatorClamp::Rect
                                   : marker.offscreen == WorldMarkerOffscreen::ClampToEllipse ? IndicatorClamp::Ellipse
                                   : IndicatorClamp::None;
        // Padding is where a clamped marker waits; a marker that only follows (Hide) shows on the whole Safe Area
        const float padding = clamp == IndicatorClamp::None ? 0.0f : std::max(0.0f, marker.padding) * pixelsPerUnit;
        const float left = safe.getX() * sx + padding;
        const float top = safe.getY() * sy + padding;
        const Rect area(left, top, std::max(0.0f, safe.getWidth() * sx - 2.0f * padding), std::max(0.0f, safe.getHeight() * sy - 2.0f * padding));
        const IndicatorResult result = computeIndicator(view, Vector2(canvas.x, canvas.y), eye.isOrthographicProjection(), area, clamp);
        marker.onScreen = result.inside;
        marker.clamped = result.clamped;
        marker.behind = !result.front;
        marker.arrowAngle = result.angle;
        marker.screenPosition = result.point;

        const bool show = result.inside || clamp != IndicatorClamp::None;
        if (show != marker.shown){
            // the Arrow's own hide is given back first, so the branch's comes back whole
            if (show) setMarkerBranchVisible(entity, true);
            else{
                setMarkerBranchVisible(marker.arrow, true);
                setMarkerBranchVisible(entity, false);
            }
            marker.shown = show;
            marker.arrowShown = true;
        }

        if (show){
            // the pivot on the point: the screen point in this scene's world, then in the parent's space
            const Camera own(scene, ownCameraEntity);
            const Vector3 pointWorld = own.screenToWorldPoint(Vector3(result.point.x, result.point.y, 1.0f));
            Vector3 local = pointWorld;
            if (transform->parent != NULL_ENTITY && scene->findComponent<Transform>(transform->parent))
                local = computeWorldPose(*scene, transform->parent).modelMatrix.inverse() * pointWorld;
            // the marker drives its position: its anchors are off while it does (as Safe Area drives them)
            if (layout->usingAnchors){
                layout->usingAnchors = false;
                layout->anchorPreset = AnchorPreset::NONE;
            }
            const Vector3 position(local.x - layout->pivot.x * (float)layout->width, local.y - layout->pivot.y * (float)layout->height,
                                   transform->position.z);
            if (transform->position.x != position.x || transform->position.y != position.y){
                transform->position = position;
                transform->needUpdate = true;
            }
        }

        // the Arrow: shown while clamped, turned so its art's up points at the target on the screen
        if (marker.arrow != NULL_ENTITY && marker.arrow != entity){
            if (Transform* arrow = scene->findComponent<Transform>(marker.arrow)){
                const bool arrowShown = show && result.clamped;
                if (show && arrowShown != marker.arrowShown){
                    setMarkerBranchVisible(marker.arrow, arrowShown);
                    marker.arrowShown = arrowShown;
                }
                if (arrowShown){
                    // the Arrow points the way it stands from the marker's pivot (its centre from its
                    // own pivot, the art's up when they meet); that direction is turned onto the
                    // target's: on the screen clockwise from up, in the world y down under a UI camera
                    // and y up under an orthographic one
                    const bool yUp = ownCamera->type != CameraType::CAMERA_UI;
                    const float radiansOnScreen = result.angle * 0.017453292519943295f;
                    const Vector2 toTarget(std::sin(radiansOnScreen), yUp ? std::cos(radiansOnScreen) : -std::cos(radiansOnScreen));
                    Vector2 rest(0.0f, yUp ? 1.0f : -1.0f);
                    if (const RectTransformComponent* arrowLayout = scene->findComponent<RectTransformComponent>(marker.arrow)){
                        const Vector2 offset((0.5f - arrowLayout->pivot.x) * (float)arrowLayout->width,
                                             (0.5f - arrowLayout->pivot.y) * (float)arrowLayout->height);
                        if (offset.x * offset.x + offset.y * offset.y > 1e-6f)
                            rest = offset;
                    }
                    const float radians = std::atan2(toTarget.y, toTarget.x) - std::atan2(rest.y, rest.x);
                    const Quaternion rotation(std::cos(radians * 0.5f), 0.0f, 0.0f, std::sin(radians * 0.5f));
                    if (arrow->rotation != rotation){
                        arrow->rotation = rotation;
                        arrow->needUpdate = true;
                    }
                }
            }
        }

        // drawn this frame where it was placed now
        propagateMarkerBranch(entity);

        // the distance fade, through the GameObject's Canvas Group
        float alpha = 1.0f;
        if (marker.fadeByDistance){
            const float start = std::max(0.0f, marker.fadeStart);
            const float end = std::max(start, marker.fadeEnd);
            alpha = end > start ? std::clamp(1.0f - (marker.distance - start) / (end - start), 0.0f, 1.0f) : (marker.distance <= start ? 1.0f : 0.0f);
            CanvasGroupComponent* group = scene->findComponent<CanvasGroupComponent>(entity);
            if (!group){
                scene->addComponent<CanvasGroupComponent>(entity, {});
                group = scene->findComponent<CanvasGroupComponent>(entity);
            }
            if (group && group->alpha != alpha)
                group->alpha = alpha;
        }
        marker.alpha = alpha;
    }
}
