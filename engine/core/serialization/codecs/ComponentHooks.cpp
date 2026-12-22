// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The components whose cooked state the generated field tables do not hold whole, and what the
// exported code (editor/Factory.cpp, the reflection tables' codegen) sets on a new component
// besides its fields. Each hook writes and reads the same members with the same codecs, so a
// cooked component reads back as written; the editor's CookedScene.RoundTripEveryComponent
// checks every component of the reflection tables against its scene codec.

#include "serialization/RuntimeFields.h"
#include "component/ModelComponent.h"
#include "model/ModelCpuData.h"
#include "serialization/codecs/CookTypes.h"
#include "serialization/codecs/VoxelVolumeCodec.h"

#include "util/Fnv.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <type_traits>

using namespace jasperengine;

namespace {

    // ---------------------------------------------------------------- Mesh

    // Factory::createMeshComponent: the geometry of a mesh whose model, heightmapped terrain or
    // .mesh asset (meshAsset, a field of the table) rebuilds it at load is not shipped; nor are the
    // bones of a generated mesh
    void writeMesh(cook::Writer& w, const void* component, const cook::WriteContext& ctx) {
        const MeshComponent& mesh = *static_cast<const MeshComponent*>(component);
        const bool meshAsset = !mesh.meshAsset.empty();
        const bool runtimeGeometry = ctx.modelBackedMesh || ctx.terrainHeightmap || meshAsset;
        w.varint(mesh.vertexCount);
        w.boolean(mesh.shadowsBillboard);
        write(w, mesh.windingOrder);
        w.f32(mesh.normAdjustJoint);
        w.f32(mesh.normAdjustWeight);
        // the weights a load or an edit set, or non-zero ones set before any load, up to the
        // targets they cover (Stream and the exported code agree on it)
        int present = 0;
        for (int i = 0; i < MAX_MORPHTARGETS; i++)
            if (mesh.morphWeights[i] != 0.0f) present = i + 1;
        const bool weightsSet = mesh.morphWeightsSet || present > 0;
        w.boolean(weightsSet);
        w.svarint(weightsSet ? (mesh.morphWeightsSet ? mesh.morphTargetCount : present) : mesh.morphTargetCount);

        w.varint(mesh.numSubmeshes);
        for (unsigned int s = 0; s < mesh.numSubmeshes; s++) {
            const Submesh& submesh = mesh.submeshes[s];
            w.varint(submesh.vertexCount);
            w.u64(submesh.overrideFields);
            w.boolean(submesh.hasSkinningNormalization);
            w.f32(submesh.normAdjustJoint);
            w.f32(submesh.normAdjustWeight);
            // a model or .mesh load rebuilds the attributes
            if (ctx.modelBackedMesh || meshAsset) {
                write(w, std::map<AttributeType, Attribute>());
            } else {
                write(w, submesh.attributes);
            }
        }

        w.boolean(!runtimeGeometry);
        if (!runtimeGeometry) {
            ModelCpuData::ensure(mesh, "saving the component");
            write(w, mesh.buffer);
            write(w, mesh.indices);
            w.varint(mesh.numExternalBuffers);
            for (unsigned int b = 0; b < mesh.numExternalBuffers; b++) write(w, mesh.eBuffers[b]);
        }

        // the bones that pose a mesh no skeleton drives (Factory: the non-identity ones)
        const bool bones = !runtimeGeometry && !ctx.generatedMesh;
        std::vector<std::pair<uint32_t, Matrix4>> posed;
        if (bones) {
            const Matrix4 identity;
            const size_t count = mesh.bonesMatrix.stored();
            // the last one always, identity or not: the palette's length (the joints the skinned
            // vertices may name) is its index plus one
            for (size_t b = 0; b < count; b++)
                if (!(mesh.bonesMatrix[b] == identity) || b + 1 == count) posed.emplace_back(static_cast<uint32_t>(b), mesh.bonesMatrix[b]);
        }
        write(w, posed);
    }

    void readMesh(cook::Reader& r, void* component, const cook::LoadContext&) {
        MeshComponent& mesh = *static_cast<MeshComponent*>(component);
        mesh.vertexCount = static_cast<unsigned int>(r.varint());
        mesh.shadowsBillboard = r.boolean();
        read(r, mesh.windingOrder);
        mesh.normAdjustJoint = r.f32();
        mesh.normAdjustWeight = r.f32();
        mesh.morphWeightsSet = r.boolean();
        mesh.morphTargetCount = static_cast<int>(r.svarint());

        const uint64_t submeshes = r.varint();
        for (uint64_t s = 0; s < submeshes && !r.failed(); s++) {
            Submesh dropped;
            Submesh& submesh = mesh.submeshes.validIndex(static_cast<int>(s)) ? mesh.submeshes[static_cast<size_t>(s)] : dropped;
            submesh.vertexCount = static_cast<unsigned int>(r.varint());
            submesh.overrideFields = r.u64();
            submesh.hasSkinningNormalization = r.boolean();
            submesh.normAdjustJoint = r.f32();
            submesh.normAdjustWeight = r.f32();
            read(r, submesh.attributes);
        }

        if (r.boolean()) {
            read(r, mesh.buffer);
            read(r, mesh.indices);
            const uint64_t external = r.varint();
            unsigned int kept = 0;
            for (uint64_t b = 0; b < external && !r.failed(); b++) {
                if (mesh.eBuffers.validIndex(static_cast<int>(b))) {
                    read(r, mesh.eBuffers[static_cast<size_t>(b)]);
                    kept++;
                } else {
                    ExternalBuffer dropped;
                    read(r, dropped);
                }
            }
            mesh.numExternalBuffers = kept;
        }

        std::vector<std::pair<uint32_t, Matrix4>> posed;
        read(r, posed);
        for (const auto& [index, matrix] : posed)
            if (mesh.bonesMatrix.validIndex(static_cast<int>(index))) mesh.bonesMatrix[index] = matrix;
        if (!posed.empty()) mesh.needUpdateBones = true;
    }

    // ---------------------------------------------------------------- Model

    // The GameObjects a model's load made or paired, by glTF bone index, bone name, mesh node and
    // node (ModelComponent's four mappings): the field table has no map field, so without them a
    // prebuilt player's load rebuilt a second node hierarchy beside the scene's or bound no bone
    // (#346); the Compile path's generated code sets them too.
    template<typename Key>
    void writeEntityMap(cook::Writer& w, const std::map<Key, Entity>& map) {
        w.varint(map.size());
        for (const auto& [key, entity] : map) {
            if constexpr (std::is_same_v<Key, std::string>) w.string(key);
            else w.svarint(key);
            w.entity(entity);
        }
    }

    template<typename Key>
    void readEntityMap(cook::Reader& r, std::map<Key, Entity>& map) {
        map.clear();
        const uint64_t count = r.varint();
        for (uint64_t i = 0; i < count && !r.failed(); i++) {
            Key key;
            if constexpr (std::is_same_v<Key, std::string>) key = r.string();
            else key = static_cast<Key>(r.svarint());
            const Entity entity = r.entity();
            if (entity != NULL_ENTITY) map[key] = entity;
        }
    }

    void writeModel(cook::Writer& w, const void* component, const cook::WriteContext&) {
        const ModelComponent& model = *static_cast<const ModelComponent*>(component);
        writeEntityMap(w, model.bonesIdMapping);
        writeEntityMap(w, model.bonesNameMapping);
        writeEntityMap(w, model.meshNodesMapping);
        writeEntityMap(w, model.nodesIdMapping);
    }

    // an older cook's model has no extra bytes: loadComponentOf skips the hook on an empty record
    void readModel(cook::Reader& r, void* component, const cook::LoadContext&) {
        ModelComponent& model = *static_cast<ModelComponent*>(component);
        readEntityMap(r, model.bonesIdMapping);
        readEntityMap(r, model.bonesNameMapping);
        readEntityMap(r, model.meshNodesMapping);
        readEntityMap(r, model.nodesIdMapping);
    }

    // ---------------------------------------------------------------- Audio Source

    // a build starts every source stopped; a playing one through its start trigger
    void afterAudioSource(void* component, const cook::LoadContext&) {
        AudioSourceComponent& audio = *static_cast<AudioSourceComponent*>(component);
        audio.needUpdate = true;
        if (audio.state == AudioSourceState::Playing) audio.startTrigger = true;
        audio.state = AudioSourceState::Stopped;
    }

    // ---------------------------------------------------------------- Action

    // an exported action starts as it was saved: running or paused ones through their triggers
    void afterAction(void* component, const cook::LoadContext&) {
        ActionComponent& action = *static_cast<ActionComponent*>(component);
        if (action.state == ActionState::Running) {
            action.state = ActionComponent().state;
            action.startTrigger = true;
        } else if (action.state == ActionState::Paused) {
            action.state = ActionComponent().state;
            action.startTrigger = true;
            action.pauseTrigger = true;
        }
    }

    // ---------------------------------------------------------------- Terrain

    void afterTerrain(void* component, const cook::LoadContext&) {
        TerrainComponent& terrain = *static_cast<TerrainComponent*>(component);
        terrain.needUpdateTerrain = true;
        terrain.needUpdateTexture = true;
        terrain.needUpdateFoliage = true;
        terrain.heightMapLoaded = false;
    }

    // ---------------------------------------------------------------- Spline

    // the curve's fields are read through SplineData's editable accessors, past its setters: keep
    // their invariants and bump the version, as the scene load does (SplinesReflect's postDecode).
    // The editor cooks a decoded curve, already unit: an up axis within float error of unit
    // length stays as it was written, so the cooked value reads back unchanged.
    void afterSpline(void* component, const cook::LoadContext&) {
        spline::SplineData& data = static_cast<SplineComponent*>(component)->spline;
        for (spline::SplineKnot& knot : data.editableKnots()) {
            knot.radius = std::isfinite(knot.radius) ? std::max(0.0f, knot.radius) : 0.0f;
        }
        Vector3& up = data.editableUpAxis();
        const float length = up.length();
        if (!std::isfinite(length) || length <= 0.0f) {
            up = Vector3(0.0f, 1.0f, 0.0f);
        } else if (std::fabs(length - 1.0f) > 1e-5f) {
            up = up / length;
        }
        data.markDirty();
    }

    // ---------------------------------------------------------------- Voxel Volume

    // T6 R78: the slots and values come through the generated tables, the blocks from the baked
    // asset (VoxelSystem loads it by path on its first update, so nothing else is set up here)
    void afterVoxelVolume(void* component, const cook::LoadContext&) {
        sanitizeVoxelVolume(*static_cast<VoxelVolumeComponent*>(component));
    }

    // ---------------------------------------------------------------- Rigidbodies

    // the exported code carries the editor's body flags over
    template<typename Body>
    void writeBodyFlags(cook::Writer& w, const void* component, const cook::WriteContext&) {
        const Body& body = *static_cast<const Body*>(component);
        w.boolean(body.needReloadBody);
        w.boolean(body.needUpdateColliders);
    }

    template<typename Body>
    void readBodyFlags(cook::Reader& r, void* component, const cook::LoadContext&) {
        Body& body = *static_cast<Body*>(component);
        body.needReloadBody = r.boolean();
        body.needUpdateColliders = r.boolean();
    }

#ifdef JASPERENGINE_PHYSICS_2D
    // the collider members the field tables leave to the scene codec (Stream::encodeRigidbody2DComponent):
    // the collision filter (the points are a list of the field table since upstream's physics-2d)
    void writeBody2D(cook::Writer& w, const void* component, const cook::WriteContext& ctx) {
        writeBodyFlags<Rigidbody2DComponent>(w, component, ctx);
        const Rigidbody2DComponent& body = *static_cast<const Rigidbody2DComponent*>(component);
        const size_t count = body.colliders.size();
        w.varint(count);
        for (size_t i = 0; i < count; i++) {
            const Collider2D& collider = body.colliders[i];
            write(w, collider.categoryBits);
            write(w, collider.maskBits);
            write(w, collider.groupIndex);
        }
    }

    void readBody2D(cook::Reader& r, void* component, const cook::LoadContext& ctx) {
        readBodyFlags<Rigidbody2DComponent>(r, component, ctx);
        Rigidbody2DComponent& body = *static_cast<Rigidbody2DComponent*>(component);
        const uint64_t count = r.varint();
        for (uint64_t i = 0; i < count && !r.failed(); i++) {
            Collider2D dropped;
            Collider2D& collider = i < body.colliders.size() ? body.colliders[static_cast<size_t>(i)] : dropped;
            read(r, collider.categoryBits);
            read(r, collider.maskBits);
            read(r, collider.groupIndex);
        }
    }
#endif

#ifdef JASPERENGINE_PHYSICS_3D
    // the members the field tables leave to the scene codec (Stream::encodeRigidbodyComponent): the
    // allowed degrees of freedom and each collider's mesh indices
    void writeBody3D(cook::Writer& w, const void* component, const cook::WriteContext& ctx) {
        writeBodyFlags<RigidbodyComponent>(w, component, ctx);
        const RigidbodyComponent& body = *static_cast<const RigidbodyComponent*>(component);
        write(w, body.allowedDOFs);
        const size_t count = body.colliders.size();
        w.varint(count);
        for (size_t i = 0; i < count; i++) write(w, body.colliders[i].indices);
    }

    void readBody3D(cook::Reader& r, void* component, const cook::LoadContext& ctx) {
        readBodyFlags<RigidbodyComponent>(r, component, ctx);
        RigidbodyComponent& body = *static_cast<RigidbodyComponent*>(component);
        read(r, body.allowedDOFs);
        const uint64_t count = r.varint();
        for (uint64_t i = 0; i < count && !r.failed(); i++) {
            Collider3D dropped;
            Collider3D& collider = i < body.colliders.size() ? body.colliders[static_cast<size_t>(i)] : dropped;
            read(r, collider.indices);
        }
    }
#endif

    const cook::ComponentHooks kHooks[] = {
        {fnv1a32("mesh"), &writeMesh, &readMesh, nullptr},
        {fnv1a32("model"), &writeModel, &readModel, nullptr},
        {fnv1a32("audiosource"), nullptr, nullptr, &afterAudioSource},
        {fnv1a32("action"), nullptr, nullptr, &afterAction},
        {fnv1a32("terrain"), nullptr, nullptr, &afterTerrain},
        {fnv1a32("spline"), nullptr, nullptr, &afterSpline},
        {fnv1a32("voxelvolume"), nullptr, nullptr, &afterVoxelVolume},
#ifdef JASPERENGINE_PHYSICS_2D
        {fnv1a32("rigidbody2d"), &writeBody2D, &readBody2D, nullptr},
#endif
#ifdef JASPERENGINE_PHYSICS_3D
        {fnv1a32("rigidbody"), &writeBody3D, &readBody3D, nullptr},
#endif
    };

}

const cook::ComponentHooks* cook::componentHooks(uint32_t keyHash) {
    for (const ComponentHooks& hooks : kHooks)
        if (hooks.keyHash == keyHash) return &hooks;
    return nullptr;
}
