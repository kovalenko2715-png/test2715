// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The runtime collider, joint and contact lines of PhysicsSystem (Physics.debugDraw,
// physics-3d 6.1.12): a LineRenderer on a system entity of the scene (not in the Hierarchy,
// never saved), filled once a frame from the live bodies while the flag is on.

#include "PhysicsSystem.h"
#include "component/Joint3DComponent.h"
#include "Scene.h"
#include "component/LineRendererComponent.h"
#include "component/Transform.h"
#include "component/RigidbodyComponent.h"
#include "component/Rigidbody2DComponent.h"
#include "object/LineRenderer.h"
#include "physics/PhysicsDebugLines.h"
#include "physics/PhysicsQueryDebug.h"
#include "physics/PhysicsSurfaces.h"
#include "registry/PhysicsLayers.h"
#include "subsystem/VehicleSystem.h"
#include "Engine.h"

#include <algorithm>
#include <chrono>

#ifdef JASPERENGINE_PHYSICS_3D
#include "util/JoltPhysicsAux.h"
#include "physics/JoltSurfaceMaterial.h"
#include "Jolt/Physics/Collision/Shape/HeightFieldShape.h"
#endif

using namespace jasperengine;

namespace {

    const Vector4 colorDynamic(0.25f, 0.95f, 0.3f, 1.0f);
    const Vector4 colorSleeping(0.1f, 0.45f, 0.15f, 1.0f);
    const Vector4 colorKinematic(0.35f, 0.55f, 1.0f, 1.0f);
    const Vector4 colorStatic(0.6f, 0.6f, 0.6f, 1.0f);
    const Vector4 colorTrigger(1.0f, 0.9f, 0.15f, 1.0f);
    const Vector4 colorJoint(1.0f, 0.25f, 1.0f, 1.0f);
    const Vector4 colorJointLimit(1.0f, 0.55f, 1.0f, 1.0f);
    const Vector4 colorContact(1.0f, 0.2f, 0.2f, 1.0f);

#ifdef JASPERENGINE_PHYSICS_3D
    // R26: the colour of a material surface (a part's own, else what its collider resolved)
    Vector4 debugSurfaceColor(const JoltSurfaceMaterial* surface){
        if (!surface || !surface->resolved){
            return Physics::debugMaterialColor("", false);
        }
        return Physics::debugMaterialColor(surface->resolved->getPath(), true);
    }

    Vector4 debugPartColor3D(const RigidbodyComponent& body, const Collider3D& collider, int part){
        // a raw mesh is one slot
        if (part < 0 && collider.type == Collider3DType::MESH && !collider.partSurfaces.empty()){
            part = 0;
        }
        if (part >= 0 && (size_t)part < collider.partSurfaces.size() && collider.partSurfaces[(size_t)part]){
            return debugSurfaceColor(collider.partSurfaces[(size_t)part].GetPtr());
        }
        if (collider.surface){
            return debugSurfaceColor(collider.surface.GetPtr());
        }
        const std::shared_ptr<PhysicsMaterialRuntime> material = PhysicsSurfaces::colliderMaterial3D(body, collider);
        return Physics::debugMaterialColor(material ? material->getPath() : std::string(), material != nullptr);
    }

    // a heightfield with layer materials as a grid (at most 64 x 64 squares), each square's lines
    // in its material's colour
    void debugHeightfieldMaterials3D(const RigidbodyComponent& body, const PhysicsDebugLines::Pose& pose, LineRenderer& lines){
        const Matrix4 bodyMatrix = Matrix4::translateMatrix(pose.position) * pose.rotation.getRotationMatrix();
        for (const Collider3D& collider : body.colliders){
            if (collider.type != Collider3DType::HEIGHTFIELD || collider.partSurfaces.empty() || !collider.shape ||
                    collider.shape->GetSubType() != JPH::EShapeSubType::HeightField){
                continue;
            }
            const JPH::HeightFieldShape& shape = static_cast<const JPH::HeightFieldShape&>(*collider.shape);
            const Matrix4 toWorld = bodyMatrix * (Matrix4::translateMatrix(collider.position * pose.scale) * collider.rotation.getRotationMatrix());
            const unsigned int samples = shape.GetSampleCount();
            if (samples < 2){
                continue;
            }
            const unsigned int cells = samples - 1;
            const unsigned int step = std::max(1u, (cells + 63) / 64);
            auto at = [&](unsigned int x, unsigned int y){
                const JPH::Vec3 local = shape.GetPosition(x, y);
                return toWorld * Vector3(local.GetX(), local.GetY(), local.GetZ());
            };
            for (unsigned int y = 0; y + step <= cells; y += step){
                for (unsigned int x = 0; x + step <= cells; x += step){
                    if (shape.IsNoCollision(x, y) || shape.IsNoCollision(x + step, y) || shape.IsNoCollision(x, y + step)){
                        continue;
                    }
                    const Vector4 color = debugSurfaceColor(JoltSurfaceMaterial::of(shape.GetMaterial(x, y)));
                    const Vector3 corner = at(x, y);
                    lines.addLine(corner, at(x + step, y), color);
                    lines.addLine(corner, at(x, y + step), color);
                }
            }
        }
    }
#endif

#ifdef JASPERENGINE_PHYSICS_2D
    struct Draw2DContext{
        LineRenderer* lines;
        float pointsToMeter;
    };

    Vector4 hexColor(b2HexColor color){
        const uint32_t c = (uint32_t)color;
        return Vector4(((c >> 16) & 0xFF) / 255.0f, ((c >> 8) & 0xFF) / 255.0f, (c & 0xFF) / 255.0f, 1.0f);
    }

    Vector3 point2D(const Draw2DContext* context, b2Vec2 p){
        return Vector3(p.x * context->pointsToMeter, p.y * context->pointsToMeter, 0.0f);
    }

    void drawPolygon2D(const b2Vec2* vertices, int count, b2HexColor color, void* data){
        Draw2DContext* context = static_cast<Draw2DContext*>(data);
        for (int i = 0; i < count; i++){
            context->lines->addLine(point2D(context, vertices[i]), point2D(context, vertices[(i + 1) % count]), hexColor(color));
        }
    }

    void drawSolidPolygon2D(b2Transform transform, const b2Vec2* vertices, int count, float radius, b2HexColor color, void* data){
        (void)radius;
        std::vector<b2Vec2> world((size_t)count);
        for (int i = 0; i < count; i++){
            world[(size_t)i] = b2TransformPoint(transform, vertices[i]);
        }
        drawPolygon2D(world.data(), count, color, data);
    }

    void drawCircle2D(b2Vec2 center, float radius, b2HexColor color, void* data){
        Draw2DContext* context = static_cast<Draw2DContext*>(data);
        const int segments = 20;
        for (int i = 0; i < segments; i++){
            const float a0 = 2.0f * (float)M_PI * i / segments;
            const float a1 = 2.0f * (float)M_PI * (i + 1) / segments;
            context->lines->addLine(point2D(context, b2Vec2{center.x + radius * std::cos(a0), center.y + radius * std::sin(a0)}),
                                    point2D(context, b2Vec2{center.x + radius * std::cos(a1), center.y + radius * std::sin(a1)}), hexColor(color));
        }
    }

    void drawSolidCircle2D(b2Transform transform, float radius, b2HexColor color, void* data){
        drawCircle2D(transform.p, radius, color, data);
        Draw2DContext* context = static_cast<Draw2DContext*>(data);
        // a radius shows the turn
        const b2Vec2 edge = b2TransformPoint(transform, b2Vec2{radius, 0.0f});
        context->lines->addLine(point2D(context, transform.p), point2D(context, edge), hexColor(color));
    }

    void drawSolidCapsule2D(b2Vec2 p1, b2Vec2 p2, float radius, b2HexColor color, void* data){
        Draw2DContext* context = static_cast<Draw2DContext*>(data);
        drawCircle2D(p1, radius, color, data);
        drawCircle2D(p2, radius, color, data);
        b2Vec2 axis = b2Sub(p2, p1);
        const float length = b2Length(axis);
        if (length > 0.0f){
            axis = b2MulSV(1.0f / length, axis);
            const b2Vec2 side = b2Vec2{-axis.y * radius, axis.x * radius};
            context->lines->addLine(point2D(context, b2Add(p1, side)), point2D(context, b2Add(p2, side)), hexColor(color));
            context->lines->addLine(point2D(context, b2Sub(p1, side)), point2D(context, b2Sub(p2, side)), hexColor(color));
        }
    }

    void drawSegment2D(b2Vec2 p1, b2Vec2 p2, b2HexColor color, void* data){
        Draw2DContext* context = static_cast<Draw2DContext*>(data);
        context->lines->addLine(point2D(context, p1), point2D(context, p2), hexColor(color));
    }

    void drawTransform2D(b2Transform transform, void* data){
        (void)transform;
        (void)data;
    }

    void drawPoint2D(b2Vec2 p, float size, b2HexColor color, void* data){
        Draw2DContext* context = static_cast<Draw2DContext*>(data);
        // size is in pixels for Box2D's own renderer: a small cross (metres) here
        (void)size;
        const float half = 0.05f;
        context->lines->addLine(point2D(context, b2Vec2{p.x - half, p.y}), point2D(context, b2Vec2{p.x + half, p.y}), hexColor(color));
        context->lines->addLine(point2D(context, b2Vec2{p.x, p.y - half}), point2D(context, b2Vec2{p.x, p.y + half}), hexColor(color));
    }

    void drawString2D(b2Vec2 p, const char* s, void* data){
        (void)p;
        (void)s;
        (void)data;
    }
#endif

}

size_t PhysicsSystem::getDebugLineCount() const{
    if (debugLinesEntity == NULL_ENTITY || !scene->isEntityCreated(debugLinesEntity)){
        return 0;
    }
    const LineRendererComponent* lines = scene->findComponent<LineRendererComponent>(debugLinesEntity);
    return (lines && debugLinesShown) ? lines->lines.size() : 0;
}

#ifdef JASPERENGINE_PHYSICS_3D
void PhysicsSystem::recordDebugContact3D(const JPH::ContactManifold& manifold){
    if (!Physics::isDebugDrawContacts()){
        return;
    }
    std::lock_guard<std::mutex> lock(debugContactsMutex3D);
    const JPH::Vec3 normal = manifold.mWorldSpaceNormal;
    for (JPH::uint i = 0; i < manifold.mRelativeContactPointsOn1.size(); i++){
        const JPH::RVec3 point = manifold.GetWorldSpaceContactPointOn1(i);
        debugContacts3D.emplace_back(Vector3(point.GetX(), point.GetY(), point.GetZ()), Vector3(normal.GetX(), normal.GetY(), normal.GetZ()));
    }
}
#endif

PhysicsQueryDebug& PhysicsSystem::getQueryDebug(){
    if (!queryDebug){
        queryDebug = std::make_unique<PhysicsQueryDebug>();
    }
    return *queryDebug;
}

namespace {
    double debugLinesClock(){
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
}

void PhysicsSystem::addTimedDebugLines(const std::vector<std::pair<Vector3, Vector3>>& lines, const Vector4& color, float seconds){
    const double until = debugLinesClock() + (double)seconds;
    for (const auto& line : lines){
        timedDebugLines.push_back({line.first, line.second, color, until});
    }
}

bool PhysicsSystem::pruneTimedDebugLines(){
    if (timedDebugLines.empty()){
        return false;
    }
    const double now = debugLinesClock();
    timedDebugLines.erase(std::remove_if(timedDebugLines.begin(), timedDebugLines.end(),
                                         [now](const TimedDebugLine& line){ return line.until <= now; }),
                          timedDebugLines.end());
    return !timedDebugLines.empty();
}

void PhysicsSystem::updateDebugLines(){
    const bool on = Physics::isDebugDraw();
    const bool timed = pruneTimedDebugLines();
    // the queries Physics.debugDrawQueries recorded draw on their own
    bool queries = false;
    double now = 0.0;
    if (queryDebug){
        now = Engine::getUnscaledTime();
        queryDebug->releaseIfIdle(now, Physics::isDebugDrawQueries());
        queries = queryDebug->liveCount(now) > 0;
    }
    if (!on && !timed && !queries){
        if (debugLinesShown && debugLinesEntity != NULL_ENTITY && scene->isEntityCreated(debugLinesEntity)){
            LineRenderer lines(scene, debugLinesEntity);
            lines.clearLines();
            lines.setVisible(false);
        }
        debugLinesShown = false;
#ifdef JASPERENGINE_PHYSICS_3D
        debugEdgeCaches3D.clear();
#endif
        return;
    }

    if (debugLinesEntity == NULL_ENTITY || !scene->isEntityCreated(debugLinesEntity) || !scene->findComponent<LineRendererComponent>(debugLinesEntity)){
        debugLinesEntity = scene->createSystemEntity();
        if (debugLinesEntity == NULL_ENTITY){
            return;
        }
        scene->addComponent<Transform>(debugLinesEntity, Transform());
        scene->addComponent<LineRendererComponent>(debugLinesEntity, LineRendererComponent());
        scene->setEntityName(debugLinesEntity, "Physics Debug Lines");
    }
    LineRenderer lines(scene, debugLinesEntity);
    lines.clearLines();
    lines.setVisible(true);
    debugLinesShown = true;

    if (queries){
        queryDebug->forEachLive(now, [&](const PhysicsQueryDebug::Entry& entry){
            PhysicsQueryDebug::emitLines(entry, [&](const Vector3& a, const Vector3& b, const Vector4& color){ lines.addLine(a, b, color); });
        });
    }
    for (const TimedDebugLine& line : timedDebugLines){
        lines.addLine(line.from, line.to, line.color);
    }

#ifdef JASPERENGINE_PHYSICS_3D
    if (on && world3DReady){
        const bool byMaterial = Physics::getDebugDrawColor() == PhysicsDebugColor::PHYSICS_MATERIAL;
        JPH::BodyInterface& bodyInterface = getBodyInterface3D();
        auto bodies3d = scene->getComponentArray<RigidbodyComponent>();
        for (size_t i = 0; i < bodies3d->size(); i++){
            RigidbodyComponent& body = bodies3d->getComponentFromIndex(i);
            const Entity entity = bodies3d->getEntity(i);
            Transform* transform = scene->findComponent<Transform>(entity);
            if (!transform){
                continue;
            }
            // S96 WP-C: an attached child's colliders where its GameObject is drawn, in the
            // colour of the body they joined
            const RigidbodyComponent* owner = &body;
            if (body.body.IsInvalid() && body.attachedTo != NULL_ENTITY && scene->isEntityCreated(body.attachedTo)){
                owner = scene->findComponent<RigidbodyComponent>(body.attachedTo);
            }
            if (!owner || owner->body.IsInvalid() || !bodyInterface.IsAdded(owner->body)){
                continue;
            }
            PhysicsDebugLines::Pose pose;
            if (owner == &body){
                JPH::RVec3 position;
                JPH::Quat rotation;
                bodyInterface.GetPositionAndRotation(body.body, position, rotation);
                pose.position = Vector3(position.GetX(), position.GetY(), position.GetZ());
                pose.rotation = Quaternion(rotation.GetW(), rotation.GetX(), rotation.GetY(), rotation.GetZ());
            }else{
                pose.position = transform->worldPosition;
                pose.rotation = transform->worldRotation;
            }
            pose.scale = transform->worldScale;

            Vector4 color = colorStatic;
            if (owner->type == BodyType::KINEMATIC){
                color = colorKinematic;
            }else if (owner->type == BodyType::DYNAMIC){
                color = bodyInterface.IsActive(owner->body) ? colorDynamic : colorSleeping;
            }
            const Vector4 bodyColor = owner->sensor ? colorTrigger : color;
            if (byMaterial){
                // R26: a colour per physics material, a Mesh Collider's slots each in theirs
                PhysicsDebugLines::bodyEdges(scene, entity, *transform, body, pose, debugEdgeCaches3D[entity],
                    [&](const Vector3& a, const Vector3& b, size_t collider, int part){
                        lines.addLine(a, b, collider < body.colliders.size() ? debugPartColor3D(body, body.colliders[collider], part) : colorStatic);
                    });
                debugHeightfieldMaterials3D(body, pose, lines);
            }else{
                PhysicsDebugLines::bodyEdges(scene, entity, *transform, body, pose, debugEdgeCaches3D[entity],
                    [&](const Vector3& a, const Vector3& b, size_t collider){
                        lines.addLine(a, b, (collider < body.colliders.size() && body.colliders[collider].isTrigger) ? colorTrigger : bodyColor);
                    });
            }
        }

        auto poseOf = [&](Entity bodyEntity, PhysicsDebugLines::Pose& pose) -> bool {
            RigidbodyComponent* body = scene->findComponent<RigidbodyComponent>(bodyEntity);
            Transform* transform = scene->findComponent<Transform>(bodyEntity);
            if (!body || body->body.IsInvalid() || !transform){
                return false;
            }
            JPH::RVec3 position;
            JPH::Quat rotation;
            bodyInterface.GetPositionAndRotation(body->body, position, rotation);
            pose.position = Vector3(position.GetX(), position.GetY(), position.GetZ());
            pose.rotation = Quaternion(rotation.GetW(), rotation.GetX(), rotation.GetY(), rotation.GetZ());
            pose.scale = transform->worldScale;
            return true;
        };
        auto joints3d = scene->getComponentArray<Joint3DComponent>();
        for (size_t i = 0; i < joints3d->size(); i++){
            const Joint3DComponent& joint = joints3d->getComponentFromIndex(i);
            if (!joint.joint){
                continue;
            }
            PhysicsDebugLines::jointEdges(scene, joint, poseOf, [&](const Vector3& a, const Vector3& b, int kind){
                lines.addLine(a, b, kind == 3 ? colorJointLimit : colorJoint);
            });
        }

        // S96 WP-A: the WheelColliders' circles and travels
        vehicles3D->debugLines([&](const Vector3& a, const Vector3& b){ lines.addLine(a, b, colorJoint); });

        if (Physics::isDebugDrawContacts()){
            std::lock_guard<std::mutex> lock(debugContactsMutex3D);
            for (const auto& contact : debugContacts3D){
                PhysicsDebugLines::crossMark(contact.first, 0.04f, [&](const Vector3& a, const Vector3& b){ lines.addLine(a, b, colorContact); });
                lines.addLine(contact.first, contact.first + contact.second * 0.25f, colorContact);
            }
        }

        // caches of bodies gone
        for (auto it = debugEdgeCaches3D.begin(); it != debugEdgeCaches3D.end();){
            if (!scene->isEntityCreated(it->first) || !scene->findComponent<RigidbodyComponent>(it->first)){
                it = debugEdgeCaches3D.erase(it);
            }else{
                ++it;
            }
        }
    }
#endif

#ifdef JASPERENGINE_PHYSICS_2D
    if (on && b2World_IsValid(world2D)){
        Draw2DContext context{&lines, pointsToMeterScale2D};
        b2DebugDraw draw = b2DefaultDebugDraw();
        draw.DrawPolygon = drawPolygon2D;
        draw.DrawSolidPolygon = drawSolidPolygon2D;
        draw.DrawCircle = drawCircle2D;
        draw.DrawSolidCircle = drawSolidCircle2D;
        draw.DrawSolidCapsule = drawSolidCapsule2D;
        draw.DrawSegment = drawSegment2D;
        draw.DrawTransform = drawTransform2D;
        draw.DrawPoint = drawPoint2D;
        draw.DrawString = drawString2D;
        draw.context = &context;
        // R26: by material, the shapes are drawn below in their materials' colours
        const bool byMaterial2D = Physics::getDebugDrawColor() == PhysicsDebugColor::PHYSICS_MATERIAL;
        draw.drawShapes = !byMaterial2D;
        draw.drawJoints = true;
        draw.drawJointExtras = false;
        draw.drawAABBs = false;
        draw.drawMass = false;
        draw.drawContacts = Physics::isDebugDrawContacts();
        draw.drawContactNormals = Physics::isDebugDrawContacts();
        b2World_Draw(world2D, &draw);
        if (byMaterial2D){
            const float scale = pointsToMeterScale2D;
            auto toPoints = [scale](b2Vec2 p){ return Vector3(p.x * scale, p.y * scale, 0.0f); };
            auto drawShape = [&](b2ShapeId shape, const Vector4& color){
                if (!b2Shape_IsValid(shape)) return;
                const b2Transform xf = b2Body_GetTransform(b2Shape_GetBody(shape));
                auto ring = [&](b2Vec2 center, float radius){
                    const int segments = 20;
                    for (int i = 0; i < segments; i++){
                        const float a0 = 2.0f * (float)M_PI * i / segments;
                        const float a1 = 2.0f * (float)M_PI * (i + 1) / segments;
                        lines.addLine(toPoints(b2Vec2{center.x + radius * std::cos(a0), center.y + radius * std::sin(a0)}),
                                      toPoints(b2Vec2{center.x + radius * std::cos(a1), center.y + radius * std::sin(a1)}), color);
                    }
                };
                switch (b2Shape_GetType(shape)){
                    case b2_polygonShape:{
                        const b2Polygon polygon = b2Shape_GetPolygon(shape);
                        for (int i = 0; i < polygon.count; i++){
                            lines.addLine(toPoints(b2TransformPoint(xf, polygon.vertices[i])),
                                          toPoints(b2TransformPoint(xf, polygon.vertices[(i + 1) % polygon.count])), color);
                        }
                        break;
                    }
                    case b2_circleShape:{
                        const b2Circle circle = b2Shape_GetCircle(shape);
                        ring(b2TransformPoint(xf, circle.center), circle.radius);
                        break;
                    }
                    case b2_capsuleShape:{
                        const b2Capsule capsule = b2Shape_GetCapsule(shape);
                        const b2Vec2 a = b2TransformPoint(xf, capsule.center1);
                        const b2Vec2 b = b2TransformPoint(xf, capsule.center2);
                        ring(a, capsule.radius);
                        ring(b, capsule.radius);
                        const b2Vec2 side = b2MulSV(capsule.radius, b2LeftPerp(b2Normalize(b2Sub(b, a))));
                        lines.addLine(toPoints(b2Add(a, side)), toPoints(b2Add(b, side)), color);
                        lines.addLine(toPoints(b2Sub(a, side)), toPoints(b2Sub(b, side)), color);
                        break;
                    }
                    case b2_segmentShape:{
                        const b2Segment segment = b2Shape_GetSegment(shape);
                        lines.addLine(toPoints(b2TransformPoint(xf, segment.point1)), toPoints(b2TransformPoint(xf, segment.point2)), color);
                        break;
                    }
                    case b2_chainSegmentShape:{
                        const b2ChainSegment segment = b2Shape_GetChainSegment(shape);
                        lines.addLine(toPoints(b2TransformPoint(xf, segment.segment.point1)),
                                      toPoints(b2TransformPoint(xf, segment.segment.point2)), color);
                        break;
                    }
                    default:
                        break;
                }
            };
            auto drawCollider = [&](const Rigidbody2DComponent& body, const Collider2D& collider){
                const std::shared_ptr<PhysicsMaterialRuntime> material = PhysicsSurfaces::colliderMaterial2D(body, collider);
                const Vector4 color = Physics::debugMaterialColor(material ? material->getPath() : std::string(), material != nullptr);
                for (const b2ShapeId& shape : collider.shapes) drawShape(shape, color);
                if (b2Chain_IsValid(collider.chain)){
                    const int count = b2Chain_GetSegmentCount(collider.chain);
                    std::vector<b2ShapeId> segments((size_t)std::max(0, count));
                    const int returned = count > 0 ? b2Chain_GetSegments(collider.chain, segments.data(), count) : 0;
                    for (int i = 0; i < returned; i++) drawShape(segments[(size_t)i], color);
                }
            };
            auto bodies2d = scene->getComponentArray<Rigidbody2DComponent>();
            for (size_t i = 0; i < bodies2d->size(); i++){
                const Rigidbody2DComponent& body = bodies2d->getComponentFromIndex(i);
                if (!b2Body_IsValid(body.body)) continue;
                for (const Collider2D& collider : body.colliders) drawCollider(body, collider);
                for (const AttachedCollider2D& attached : body.attachedColliders) drawCollider(body, attached.collider);
                if (body.generated){
                    for (const auto& [coord, chunk] : body.generated->chunks){
                        for (const Collider2D& collider : chunk.colliders) drawCollider(body, collider);
                    }
                }
            }
        }
    }
#endif
}
