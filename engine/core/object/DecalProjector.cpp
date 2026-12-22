// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "DecalProjector.h"

#include "Log.h"
#include "component/MeshComponent.h"
#include "object/Mesh.h"

#include <cmath>

using namespace jasperengine;

DecalProjector::DecalProjector(Scene* scene, Entity entity): EntityHandle(scene, entity){
    if (!scene->findComponent<MeshComponent>(entity)){
        scene->addComponent<MeshComponent>(entity, {});
        MeshComponent& mesh = scene->getComponent<MeshComponent>(entity);
        mesh.submeshes[0].material = defaultMaterial();
        // its one submesh from the start, as a loaded Decal Projector's: its material is the mesh's
        // before the first build
        mesh.numSubmeshes = 1;
        mesh.castShadows = false;
    }
    if (!scene->findComponent<DecalProjectorComponent>(entity)){
        scene->addComponent<DecalProjectorComponent>(entity, {});
    }
}

DecalProjector::~DecalProjector(){
}

DecalProjector::DecalProjector(const DecalProjector& rhs) = default;
DecalProjector& DecalProjector::operator=(const DecalProjector& rhs) = default;

Material DecalProjector::defaultMaterial(){
    Material material;
    material.alphaMode = MaterialAlphaMode::BLEND;
    material.metallicFactor = 0.0f;
    material.roughnessFactor = 1.0f;
    return material;
}

void DecalProjector::setEnabled(bool enabled){
    getComponent<DecalProjectorComponent>().enabled = enabled;
    markChanged<DecalProjectorComponent>();
}

bool DecalProjector::isEnabled() const{
    return getComponent<DecalProjectorComponent>().enabled;
}

void DecalProjector::setSize(Vector3 size){
    for (int i = 0; i < 3; i++){
        if (!std::isfinite(size[i]) || size[i] <= 0.0f){
            Log::error("Decal Projector size must be above 0 and finite on every axis, got (%g, %g, %g)", size.x, size.y, size.z);
            return;
        }
    }
    getComponent<DecalProjectorComponent>().size = size;
    markChanged<DecalProjectorComponent>();
}

Vector3 DecalProjector::getSize() const{
    return getComponent<DecalProjectorComponent>().size;
}

void DecalProjector::setMaxAngle(float degrees){
    if (!std::isfinite(degrees) || degrees < 0.0f || degrees > 90.0f){
        Log::error("Decal Projector max angle must be 0 to 90 degrees, got %g", degrees);
        return;
    }
    getComponent<DecalProjectorComponent>().maxAngle = degrees;
    markChanged<DecalProjectorComponent>();
}

float DecalProjector::getMaxAngle() const{
    return getComponent<DecalProjectorComponent>().maxAngle;
}

void DecalProjector::setSurfaceOffset(float offset){
    if (!std::isfinite(offset) || offset < 0.0f){
        Log::error("Decal Projector surface offset must be a finite number of 0 or more, got %g", offset);
        return;
    }
    getComponent<DecalProjectorComponent>().surfaceOffset = offset;
    markChanged<DecalProjectorComponent>();
}

float DecalProjector::getSurfaceOffset() const{
    return getComponent<DecalProjectorComponent>().surfaceOffset;
}

void DecalProjector::setDepthBias(float bias){
    if (!std::isfinite(bias) || bias < 0.0f){
        Log::error("Decal Projector depth bias must be a finite number of 0 or more, got %g", bias);
        return;
    }
    getComponent<DecalProjectorComponent>().depthBias = bias;
    markChanged<DecalProjectorComponent>();
}

float DecalProjector::getDepthBias() const{
    return getComponent<DecalProjectorComponent>().depthBias;
}

void DecalProjector::setTexture(const std::string& path){
    Mesh(scene, entity).setTexture(path);
}

int DecalProjector::getTriangles() const{
    return (int)getComponent<DecalProjectorComponent>().builtTriangles;
}

void DecalProjector::rebuild(){
    getComponent<DecalProjectorComponent>().needRebuild = true;
}
