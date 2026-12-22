// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Decal Projectors' meshes (docs/specs/decal-projector.md): per update, a projector whose
// settings, transform or surfaces in its box changed builds its Mesh again from those surfaces
// (util/DecalGeometry). A scene without a projector does nothing here.

#include "MeshSystem.h"

#include "Log.h"
#include "Scene.h"
#include "component/DecalProjectorComponent.h"
#include "component/InstancedMeshComponent.h"
#include "component/MeshComponent.h"
#include "component/TerrainComponent.h"
#include "component/Transform.h"
#include "util/DecalGeometry.h"
#include "util/MeshTriangles.h"

#include <algorithm>
#include <cstring>
#include <vector>

using namespace jasperengine;

namespace{

    // the most vertices a projector's Mesh takes (16-bit indices)
    constexpr size_t DECAL_MAX_VERTICES = 65535;

    void decalHash(uint64_t& hash, const void* data, size_t bytes){
        const unsigned char* p = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < bytes; i++){
            hash ^= p[i];
            hash *= 1099511628211ull;
        }
    }

    // a surface the decal may lie on: an opaque, unskinned mesh of triangles of its own (no
    // terrain, instanced mesh, other projector or the projector itself)
    bool isDecalSurface(Scene* scene, Entity entity, Entity projector, const MeshComponent& mesh){
        if (entity == projector || mesh.numSubmeshes == 0 || mesh.isTransparent() || mesh.bonesMatrix.stored() > 0)
            return false;
        const Signature signature = scene->getSignature(entity);
        if (signature.test(scene->getComponentId<DecalProjectorComponent>()) || signature.test(scene->getComponentId<TerrainComponent>()) ||
                signature.test(scene->getComponentId<InstancedMeshComponent>()) || !signature.test(scene->getComponentId<Transform>()))
            return false;
        return scene->isEntityActiveInHierarchy(entity);
    }

}

void MeshSystem::prepareDecalMesh(MeshComponent& mesh){
    mesh.submeshes[0].primitiveType = PrimitiveType::TRIANGLES;
    mesh.numSubmeshes = 1;

    mesh.buffer.clear();
    mesh.buffer.addAttribute(AttributeType::POSITION, 3);
    mesh.buffer.addAttribute(AttributeType::TEXCOORD1, 2);
    mesh.buffer.addAttribute(AttributeType::NORMAL, 3);
    mesh.buffer.addAttribute(AttributeType::COLOR, 4);
}

void MeshSystem::updateDecalProjectors(){
    auto projectors = scene->getComponentArray<DecalProjectorComponent>();
    if (projectors->size() == 0)
        return;
    for (size_t i = 0; i < projectors->size(); i++){
        DecalProjectorComponent& projector = projectors->getComponentFromIndex(i);
        const Entity entity = projectors->getEntity(i);
        if (MeshComponent* mesh = scene->findComponent<MeshComponent>(entity))
            createOrUpdateDecalProjector(entity, projector, *mesh);
    }
}

bool MeshSystem::createOrUpdateDecalProjector(Entity entity, DecalProjectorComponent& projector, MeshComponent& mesh){
    Transform* transform = scene->findComponent<Transform>(entity);
    if (!transform)
        return false;

    DecalGeometry::Projector settings;
    settings.model = transform->modelMatrix;
    settings.size = projector.size;
    settings.maxAngle = projector.maxAngle;
    settings.surfaceOffset = projector.surfaceOffset;

    // what the Mesh is built from: the projector, and each surface in its box (its geometry's size
    // and where it is). A surface still loading leaves the Mesh as it is until it has loaded
    uint64_t signature = 14695981039346656037ull;
    decalHash(signature, &projector.enabled, sizeof(projector.enabled));
    decalHash(signature, &projector.size, sizeof(projector.size));
    decalHash(signature, &projector.maxAngle, sizeof(projector.maxAngle));
    decalHash(signature, &projector.surfaceOffset, sizeof(projector.surfaceOffset));
    decalHash(signature, &projector.depthBias, sizeof(projector.depthBias));
    decalHash(signature, (const float*)settings.model, 16 * sizeof(float));
    std::vector<Entity> surfaces;
    if (projector.enabled){
        const AABB box = DecalGeometry::worldBounds(settings.model, settings.size);
        auto meshes = scene->getComponentArray<MeshComponent>();
        for (size_t m = 0; m < meshes->size(); m++){
            const Entity other = meshes->getEntity(m);
            MeshComponent& surface = meshes->getComponentFromIndex(m);
            if (!isDecalSurface(scene, other, entity, surface))
                continue;
            const Transform& surfaceTransform = scene->getComponent<Transform>(other);
            const AABB bounds = surface.worldAABB.isNull() ? surfaceTransform.modelMatrix * surface.aabb : surface.worldAABB;
            if (!bounds.intersects(box))
                continue;
            if (MeshTriangles::isGeometryLoading(scene, other))
                return false;
            surfaces.push_back(other);
            const uint32_t sizes[2] = {(uint32_t)surface.buffer.getCount(), (uint32_t)surface.indices.getCount()};
            decalHash(signature, &other, sizeof(other));
            decalHash(signature, sizes, sizeof(sizes));
            decalHash(signature, (const float*)surfaceTransform.modelMatrix, 16 * sizeof(float));
        }
    }
    if (!projector.needRebuild && signature == projector.builtSignature && mesh.buffer.getCount() > 0)
        return true;

    DecalGeometry::Mesh built;
    std::vector<Vector3> vertices;
    std::vector<uint32_t> indices;
    for (Entity surface : surfaces){
        vertices.clear();
        indices.clear();
        MeshComponent& surfaceMesh = scene->getComponent<MeshComponent>(surface);
        MeshTriangles::appendMeshTriangles(&surfaceMesh, scene->getComponent<Transform>(surface).modelMatrix, vertices, indices);
        DecalGeometry::appendSurface(settings, vertices, indices, built);
        if (built.positions.size() > DECAL_MAX_VERTICES)
            break;
    }
    if (built.positions.size() > DECAL_MAX_VERTICES){
        Log::warn("Decal Projector %u covers more than %zu vertices of surfaces: the rest takes no decal (make its box smaller)",
                  entity, DECAL_MAX_VERTICES);
        // each clipped polygon's vertices are its own: the triangles within the limit stand alone
        std::vector<uint32_t> kept;
        for (size_t t = 0; t + 2 < built.indices.size(); t += 3){
            if (built.indices[t] < DECAL_MAX_VERTICES && built.indices[t + 1] < DECAL_MAX_VERTICES && built.indices[t + 2] < DECAL_MAX_VERTICES)
                kept.insert(kept.end(), {built.indices[t], built.indices[t + 1], built.indices[t + 2]});
        }
        built.indices.swap(kept);
        built.positions.resize(DECAL_MAX_VERTICES);
        built.normals.resize(DECAL_MAX_VERTICES);
        built.uvs.resize(DECAL_MAX_VERTICES);
    }

    prepareDecalMesh(mesh);
    std::vector<uint16_t> meshIndices;
    if (built.indices.empty()){
        // no surface in the box: one triangle of no area, so the Mesh stays valid and draws nothing
        for (int k = 0; k < 3; k++){
            mesh.buffer.addVector3(AttributeType::POSITION, Vector3(0.0f, 0.0f, 0.0f));
            mesh.buffer.addVector2(AttributeType::TEXCOORD1, Vector2(0.0f, 0.0f));
            mesh.buffer.addVector3(AttributeType::NORMAL, Vector3(0.0f, 0.0f, 1.0f));
            mesh.buffer.addVector4(AttributeType::COLOR, Vector4(1.0f, 1.0f, 1.0f, 1.0f));
            meshIndices.push_back((uint16_t)k);
        }
    }else{
        for (size_t v = 0; v < built.positions.size(); v++){
            mesh.buffer.addVector3(AttributeType::POSITION, built.positions[v]);
            mesh.buffer.addVector2(AttributeType::TEXCOORD1, built.uvs[v]);
            mesh.buffer.addVector3(AttributeType::NORMAL, built.normals[v]);
            mesh.buffer.addVector4(AttributeType::COLOR, Vector4(1.0f, 1.0f, 1.0f, 1.0f));
        }
        meshIndices.reserve(built.indices.size());
        for (uint32_t index : built.indices)
            meshIndices.push_back((uint16_t)index);
    }
    mesh.indices.clear();
    mesh.indices.setValues(0, mesh.indices.getAttribute(AttributeType::INDEX), meshIndices.size(), (char*)meshIndices.data(), sizeof(uint16_t));

    // engine-side: no shadow of its own, pulled towards the camera so it never z-fights
    mesh.castShadows = false;
    mesh.submeshes[0].material.depthOffsetFactor = -projector.depthBias;
    mesh.submeshes[0].material.depthOffsetUnits = -projector.depthBias;
    calculateMeshAABB(mesh);
    if (mesh.loaded)
        mesh.needReload = true;

    projector.builtSignature = signature;
    projector.builtTriangles = (uint32_t)built.triangles();
    projector.needRebuild = false;
    return true;
}
