// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT
//
// The geometry a new convex hull or mesh collider takes when no source is named (edit_colliders,
// the Inspector's Add Collider): the GameObject itself, as before, unless it is a model whose
// mesh nodes are partly switched off. The physics reads every mesh node of a model source, active
// or not (#1041: an FBX with ten variants, nine off, made a hull around all ten), so a model with
// one active mesh node gives that node, and one with several gets a hint naming the inactive ones.
// Header-only: its two users already include the components it reads.

#pragma once

#include "Scene.h"
#include "component/Transform.h"
#include "util/MeshTriangles.h"

#include <cstddef>
#include <string>
#include <vector>

namespace jasperengine::editor {

    struct ColliderMeshSource {
        Entity source = NULL_ENTITY; // what the collider stores as its Source GameObject
        size_t meshes = 0;           // mesh nodes of the model (0: not a model, or its own mesh)
        size_t inactive = 0;         // of those, off below the model (itself or a parent)
    };

    // a mesh node switched off below model; a model inactive as a whole keeps its nodes as they are
    inline bool colliderMeshNodeInactive(Scene* scene, Entity model, Entity node) {
        for (Entity e = node; e != NULL_ENTITY && e != model;) {
            if (!scene->isEntityActive(e)) return true;
            const Transform* transform = scene->findComponent<Transform>(e);
            e = transform ? transform->parent : NULL_ENTITY;
        }
        return false;
    }

    inline ColliderMeshSource colliderMeshNodes(Scene* scene, Entity entity) {
        ColliderMeshSource out;
        out.source = entity;
        const std::vector<Entity> nodes = MeshTriangles::meshSourceEntities(scene, entity);
        if (nodes.empty() || (nodes.size() == 1 && nodes[0] == entity)) return out;
        out.meshes = nodes.size();
        if (!scene->hasInactiveEntities()) return out;
        for (Entity node : nodes) {
            if (colliderMeshNodeInactive(scene, entity, node)) out.inactive++;
        }
        return out;
    }

    // the Source GameObject for a new hull or mesh collider on entity
    inline ColliderMeshSource defaultColliderMeshSource(Scene* scene, Entity entity) {
        ColliderMeshSource out = colliderMeshNodes(scene, entity);
        if (out.inactive == 0 || out.meshes - out.inactive != 1) return out;
        for (Entity node : MeshTriangles::meshSourceEntities(scene, entity)) {
            if (!colliderMeshNodeInactive(scene, entity, node)) out.source = node;
        }
        return out;
    }

    // the line an agent or a user reads about it ("" when nothing was off); sourceWord names the
    // field that picks another node ("source" over MCP, "Source GameObject" in the Inspector)
    inline std::string colliderMeshSourceHint(Scene* scene, Entity entity, const ColliderMeshSource& picked, const char* sourceWord) {
        if (picked.inactive == 0) return "";
        const std::string off = std::to_string(picked.inactive) + " inactive mesh node(s) of \"" + scene->getEntityName(entity) + "\"";
        if (picked.source != entity) {
            return "Uses \"" + scene->getEntityName(picked.source) + "\", its only active mesh node, not the " + off +
                   ": set " + sourceWord + " to another node to use it.";
        }
        return "Includes the " + off + " (the physics reads every node): set " + sourceWord + " to one node to use only it.";
    }

}
