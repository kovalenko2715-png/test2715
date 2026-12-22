// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "PhysicsSurfaces.h"

#include "Scene.h"
#include "component/Rigidbody2DComponent.h"
#include "component/RigidbodyComponent.h"
#include "component/TerrainComponent.h"
#include "component/TerrainWorldComponent.h"
#include "physics/AttachedColliders.h"
#include "pool/PhysicsMaterialPool.h"
#include "terrain/TerrainLayers.h"
#include "terrain/TerrainSurface.h"
#include "terrain/world/TerrainTileFormat.h"
#include "texture/TextureData.h"

#include <algorithm>
#include <cmath>
#include <cstring>

using namespace jasperengine;

namespace {

    // the CPU pixels of a blend map (null when it has none)
    struct BlendLayerPixels{
        const uint8_t* pixels = nullptr;
        int width = 0;
        int height = 0;
        int channels = 0;
        int bytes = 1;
    };

    BlendLayerPixels blendLayerPixels(const Texture& texture){
        BlendLayerPixels view;
        if (texture.empty() || texture.isFramebuffer() || !texture.hasData()){
            return view;
        }
        TextureData& data = texture.getData();
        if (!data.getData() || data.getWidth() <= 0 || data.getHeight() <= 0){
            return view;
        }
        view.pixels = static_cast<const uint8_t*>(data.getData());
        view.width = data.getWidth();
        view.height = data.getHeight();
        view.channels = data.getChannels();
        view.bytes = std::max(1, TextureData::getBytesPerChannel(data.getColorFormat()));
        return view;
    }

    float blendLayerTexel(const BlendLayerPixels& view, int x, int y, int channel){
        x = std::clamp(x, 0, view.width - 1);
        y = std::clamp(y, 0, view.height - 1);
        const size_t index = ((size_t)y * (size_t)view.width + (size_t)x) * (size_t)view.channels + (size_t)channel;
        const uint8_t* at = view.pixels + index * (size_t)view.bytes;
        if (view.bytes >= 4){
            float value;
            std::memcpy(&value, at, sizeof(value));
            return std::isfinite(value) ? value : 0.0f;
        }
        if (view.bytes == 2){
            return (float)((unsigned int)at[0] | ((unsigned int)at[1] << 8)) / 65535.0f;
        }
        return at[0] / 255.0f;
    }

    // one channel at a terrain-local point, bilinear as the terrain shader reads it
    float blendLayerWeight(const BlendLayerPixels& view, float terrainSize, float localX, float localZ, int channel){
        if (!view.pixels || channel >= view.channels){
            return 0.0f;
        }
        const float tx = terraincore::surfaceTexelCoord(localX, terrainSize, view.width);
        const float ty = terraincore::surfaceTexelCoord(localZ, terrainSize, view.height);
        const int x0 = (int)std::floor(tx);
        const int y0 = (int)std::floor(ty);
        const float fx = tx - (float)x0;
        const float fy = ty - (float)y0;
        const float top = blendLayerTexel(view, x0, y0, channel) * (1.0f - fx) + blendLayerTexel(view, x0 + 1, y0, channel) * fx;
        const float bottom = blendLayerTexel(view, x0, y0 + 1, channel) * (1.0f - fx) + blendLayerTexel(view, x0 + 1, y0 + 1, channel) * fx;
        return top * (1.0f - fy) + bottom * fy;
    }

}

std::shared_ptr<PhysicsMaterialRuntime> PhysicsSurfaces::colliderMaterial3D(const RigidbodyComponent& body, const Collider3D& collider){
    std::shared_ptr<PhysicsMaterialRuntime> material = collider.materialInstance;
    if (!material && !collider.material.empty()){
        material = PhysicsMaterialPool::getOrLoad(collider.material);
    }
    if (!material){
        material = body.materialInstance;
    }
    if (!material && !body.material.empty()){
        material = PhysicsMaterialPool::getOrLoad(body.material);
    }
    return material;
}

std::shared_ptr<PhysicsMaterialRuntime> PhysicsSurfaces::colliderMaterial2D(const Rigidbody2DComponent& body, const Collider2D& collider){
    std::shared_ptr<PhysicsMaterialRuntime> material = collider.materialInstance;
    if (!material && !collider.material.empty()){
        material = PhysicsMaterialPool::getOrLoad(collider.material);
    }
    if (!material){
        material = body.materialInstance;
    }
    if (!material && !body.material.empty()){
        material = PhysicsMaterialPool::getOrLoad(body.material);
    }
    return material;
}

TerrainComponent* PhysicsSurfaces::heightfieldTerrain(Scene* scene, Entity owner, const Collider3D& collider){
    if (!scene || collider.type != Collider3DType::HEIGHTFIELD){
        return nullptr;
    }
    const Entity entity = collider.sourceEntity == NULL_ENTITY ? owner : collider.sourceEntity;
    return scene->isEntityCreated(entity) ? scene->findComponent<TerrainComponent>(entity) : nullptr;
}

bool PhysicsSurfaces::hasLayerMaterials(const TerrainComponent& terrain){
    for (const TerrainSurfaceLayer& layer : terrain.surfaceLayers){
        if (!layer.physicsMaterial.empty()){
            return true;
        }
    }
    return false;
}

std::string PhysicsSurfaces::partPath(Scene* scene, Entity owner, const Collider3D& collider, int part){
    if (part < 0){
        return "";
    }
    if (collider.type == Collider3DType::MESH){
        return (size_t)part < collider.physicsMaterials.size() ? collider.physicsMaterials[(size_t)part] : std::string();
    }
    if (const TerrainComponent* terrain = heightfieldTerrain(scene, owner, collider)){
        return (size_t)part < terrain->surfaceLayers.size() ? terrain->surfaceLayers[(size_t)part].physicsMaterial : std::string();
    }
    return "";
}

size_t PhysicsSurfaces::partCount(Scene* scene, Entity owner, const Collider3D& collider){
    if (collider.type == Collider3DType::MESH){
        for (const std::string& path : collider.physicsMaterials){
            if (!path.empty()) return collider.physicsMaterials.size();
        }
        return 0;
    }
    if (const TerrainComponent* terrain = heightfieldTerrain(scene, owner, collider)){
        return hasLayerMaterials(*terrain) ? std::min<size_t>(terrain->surfaceLayers.size(), (size_t)terraincore::TERRAIN_MAX_LAYERS) : 0;
    }
    return 0;
}

bool PhysicsSurfaces::cellLayers(TerrainComponent& terrain, const Vector3& scale, unsigned int samples,
                                 unsigned int x0, unsigned int y0, unsigned int w, unsigned int h, std::vector<int>& out){
    out.assign((size_t)w * (size_t)h, -1);
    const int layerCount = std::min((int)terrain.surfaceLayers.size(), terraincore::TERRAIN_MAX_LAYERS);
    if (samples < 2 || layerCount <= 0 || terrain.terrainSize <= 0.0f){
        return true;
    }
    std::vector<BlendLayerPixels> maps(terrain.blendMaps.size());
    bool any = false;
    for (size_t m = 0; m < terrain.blendMaps.size(); m++){
        maps[m] = blendLayerPixels(terrain.blendMaps[m]);
        any = any || maps[m].pixels;
    }
    if (!any){
        // blend maps that name an image but have no pixels: not loaded yet, or released
        return std::none_of(terrain.blendMaps.begin(), terrain.blendMaps.end(), [](const Texture& map){ return !map.empty(); });
    }
    const float half = terrain.terrainSize * 0.5f;
    const float spacing = terrain.terrainSize / float(samples - 1);
    const float mirrorX = scale.x < 0.0f ? -1.0f : 1.0f;
    const float mirrorZ = scale.z < 0.0f ? -1.0f : 1.0f;
    float weights[terraincore::TERRAIN_MAX_LAYERS];
    for (unsigned int y = y0; y < y0 + h; y++){
        const float localZ = mirrorZ * (-half + spacing * ((float)y + 0.5f));
        for (unsigned int x = x0; x < x0 + w; x++){
            const float localX = mirrorX * (-half + spacing * ((float)x + 0.5f));
            for (int layer = 0; layer < layerCount; layer++){
                const terraincore::LayerChannel channel = terraincore::terrainLayerChannel(layer);
                float weight = 0.0f;
                if (channel.map < (int)maps.size() && maps[(size_t)channel.map].pixels){
                    weight = blendLayerWeight(maps[(size_t)channel.map], terrain.terrainSize, localX, localZ, channel.channel);
                    if (channel.inverted){
                        weight = maps[(size_t)channel.map].channels > channel.channel ? 1.0f - weight : 0.0f;
                    }
                }
                weights[layer] = std::max(0.0f, weight);
            }
            const terraincore::LayerSelection selection = terraincore::selectLayers(weights, layerCount, 0);
            int dominant = -1;
            if (selection.count > 0 && selection.weight[0] >= selection.baseWeight){
                dominant = selection.layer[0];
            }
            out[(size_t)(y - y0) * w + (x - x0)] = dominant;
        }
    }
    return true;
}

bool PhysicsSurfaces::worldCellLayers(const terraincore::WorldTile& tile, const terraincore::WorldLattice& lattice, int layerCount,
                                      int firstX, int firstZ, int quads, std::vector<int>& out){
    out.assign((size_t)std::max(0, quads) * (size_t)std::max(0, quads), -1);
    layerCount = std::min(layerCount, terraincore::TERRAIN_MAX_LAYERS);
    const int blendQuads = lattice.blendQuadCount();
    if (quads <= 0 || layerCount <= 0 || blendQuads <= 0 || lattice.tileQuads <= 0){
        return false;
    }
    bool any = false;
    for (const terraincore::TileMap& map : tile.blend){
        any = any || !map.empty();
    }
    if (!any){
        return false;
    }
    // blend sample b sits at b x tileQuads / blendQuads height quads from the tile's corner
    const float toBlend = (float)blendQuads / (float)lattice.tileQuads;
    auto texel = [&](const terraincore::TileMap& map, int x, int z, int channel){
        x = std::clamp(x, 0, map.width - 1);
        z = std::clamp(z, 0, map.height - 1);
        const uint8_t* at = map.texel(x, z);
        if (map.bitsPerChannel >= 16){
            return (float)((unsigned int)at[channel * 2] | ((unsigned int)at[channel * 2 + 1] << 8)) / 65535.0f;
        }
        return at[channel] / 255.0f;
    };
    float weights[terraincore::TERRAIN_MAX_LAYERS];
    for (int j = 0; j < quads; j++){
        const float tz = ((float)(firstZ + j) + 0.5f) * toBlend;
        const int z0 = (int)std::floor(tz);
        const float fz = tz - (float)z0;
        for (int i = 0; i < quads; i++){
            const float tx = ((float)(firstX + i) + 0.5f) * toBlend;
            const int x0 = (int)std::floor(tx);
            const float fx = tx - (float)x0;
            for (int layer = 0; layer < layerCount; layer++){
                const terraincore::LayerChannel channel = terraincore::terrainLayerChannel(layer);
                float weight = 0.0f;
                if (channel.map < (int)tile.blend.size() && !tile.blend[(size_t)channel.map].empty() &&
                        channel.channel < tile.blend[(size_t)channel.map].channels){
                    const terraincore::TileMap& map = tile.blend[(size_t)channel.map];
                    const float top = texel(map, x0, z0, channel.channel) * (1.0f - fx) + texel(map, x0 + 1, z0, channel.channel) * fx;
                    const float bottom = texel(map, x0, z0 + 1, channel.channel) * (1.0f - fx) + texel(map, x0 + 1, z0 + 1, channel.channel) * fx;
                    weight = top * (1.0f - fz) + bottom * fz;
                    if (channel.inverted) weight = 1.0f - weight;
                }
                weights[layer] = std::max(0.0f, weight);
            }
            const terraincore::LayerSelection selection = terraincore::selectLayers(weights, layerCount, 0);
            if (selection.count > 0 && selection.weight[0] >= selection.baseWeight){
                out[(size_t)j * (size_t)quads + (size_t)i] = selection.layer[0];
            }
        }
    }
    return true;
}

PhysicsMaterial PhysicsSurfaces::materialOf3D(Scene* scene, Entity body, int collider, int part){
#ifdef JASPERENGINE_PHYSICS_3D
    if (!scene || !scene->isEntityCreated(body)){
        return PhysicsMaterial();
    }
    const RigidbodyComponent* component = scene->findComponent<RigidbodyComponent>(body);
    if (!component){
        return PhysicsMaterial();
    }
    // a Terrain World's paged collision: its layers' materials, else the World's own
    if (scene->findComponent<TerrainWorldComponent>(body)){
        const TerrainComponent* terrain = scene->findComponent<TerrainComponent>(body);
        if (part >= 0 && terrain && (size_t)part < terrain->surfaceLayers.size() && !terrain->surfaceLayers[(size_t)part].physicsMaterial.empty()){
            if (std::shared_ptr<PhysicsMaterialRuntime> material = PhysicsMaterialPool::getOrLoad(terrain->surfaceLayers[(size_t)part].physicsMaterial)){
                return PhysicsMaterial(material);
            }
        }
        std::shared_ptr<PhysicsMaterialRuntime> own = component->materialInstance;
        if (!own && !component->material.empty()) own = PhysicsMaterialPool::getOrLoad(component->material);
        return PhysicsMaterial(own);
    }
    if (collider < 0 || (size_t)collider >= AttachedColliders::colliderCount(*component)){
        return PhysicsMaterial();
    }
    const Collider3D& data = AttachedColliders::colliderAt(*component, (size_t)collider);
    if (part >= 0){
        // the GameObject whose collider it is (an attached child's terrain is the child's)
        Entity owner = body;
        int index = collider;
        AttachedColliders::resolve3D(scene, body, collider, owner, index);
        const std::string path = partPath(scene, owner, data, part);
        if (!path.empty()){
            if (std::shared_ptr<PhysicsMaterialRuntime> material = PhysicsMaterialPool::getOrLoad(path)){
                return PhysicsMaterial(material);
            }
        }
    }
    return PhysicsMaterial(colliderMaterial3D(*component, data));
#else
    (void)scene;
    (void)body;
    (void)collider;
    (void)part;
    return PhysicsMaterial();
#endif
}

PhysicsMaterial PhysicsSurfaces::materialOf2D(Scene* scene, Entity body, int collider){
#ifdef JASPERENGINE_PHYSICS_2D
    if (!scene || !scene->isEntityCreated(body)){
        return PhysicsMaterial();
    }
    const Rigidbody2DComponent* component = scene->findComponent<Rigidbody2DComponent>(body);
    const Collider2D* data = component ? findCollider2D(*component, collider) : nullptr;
    if (!data){
        return PhysicsMaterial();
    }
    return PhysicsMaterial(colliderMaterial2D(*component, *data));
#else
    (void)scene;
    (void)body;
    (void)collider;
    return PhysicsMaterial();
#endif
}

std::string PhysicsSurfaces::describe(const PhysicsMaterial& material){
    if (!material.valid()){
        return "";
    }
    const std::string path = material.getPath();
    return path.empty() ? std::string("(script)") : path;
}
