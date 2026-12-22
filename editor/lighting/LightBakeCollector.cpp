// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "lighting/LightBakeCollector.h"

#include "Project.h"
#include "Scene.h"
#include "lighting/LightingTransforms.h"
#include "buffer/Buffer.h"
#include "component/InstancedMeshComponent.h"
#include "component/LightComponent.h"
#include "component/MeshComponent.h"
#include "component/ModelComponent.h"
#include "component/LightProbeGroupComponent.h"
#include "component/ReflectionProbeComponent.h"
#include "component/SkyboxComponent.h"
#include "component/VertexColorsComponent.h"
#include "lighting/LightEffects.h"
#include "texture/IBLEnvironment.h"
#include "util/Angle.h"
#include "util/Color.h"
#include "io/Data.h"
#include "lighting/LightModeRules.h"
#include "lighting/LightmapUvCheck.h"
#include "model/ModelCookQueue.h"
#include "model/ModelCooker.h"
#include "model/ModelCpuData.h"
#include "subsystem/RenderSystem.h"
#include "subsystem/VertexColorSceneDetail.h"
#include "texture/Material.h"
#include "texture/MaterialPbr.h"
#include "texture/Texture.h"
#include "texture/TextureData.h"
#include "tiny_gltf.h"
#include "util/ContentHash.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <tuple>
#include <type_traits>
#include <unordered_map>

namespace jasperengine::editor {

    namespace {

        namespace lbcVc = jasperengine::vertexcolor::detail;

        // findComponent on a const scene (the cook's provider hands one): the arrays' own lookup
        template<class T>
        T* lbcFind(const Scene& scene, Entity entity){
            return scene.getComponentArray<T>()->findComponent(entity);
        }

        // bytes hashed in a fixed order: scalars only, so no padding enters
        struct LbcHash {
            uint64_t h;
            explicit LbcHash(uint64_t seed): h(seed) {}
            template<class T>
            void put(const T& value){
                static_assert(std::is_arithmetic_v<T> || std::is_enum_v<T>, "scalars only");
                h = hashContent64(&value, sizeof(T), h);
            }
            void bytes(const void* data, size_t size){ h = hashContent64(data, size, h); }
        };

        uint64_t lbcMix(uint64_t h, uint64_t v){
            return h ^ (v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2));
        }

        void lbcMatrix(const Scene& scene, Entity entity, float out[16]){
            Matrix4 matrix;
            lightingtransform::modelMatrix(scene, entity, matrix);
            std::memcpy(out, (const float*)matrix, sizeof(float) * 16);
        }

        // MaterialAlphaMode resolved as the renderer resolves AUTO (RenderSystem's usesAlphaBlend
        // and usesAlphaMask): blended first, then alpha tested
        LightBakeAlphaMode lbcAlphaMode(const Submesh& submesh){
            const Material& material = submesh.material;
            if (material.alphaMode == MaterialAlphaMode::BLEND ||
                    (material.alphaMode == MaterialAlphaMode::AUTO &&
                     (material.baseColorTexture.isTransparent() || material.baseColorFactor.w != 1.0f))){
                return LightBakeAlphaMode::BLEND;
            }
            if (material.alphaMode == MaterialAlphaMode::MASK || (material.alphaMode == MaterialAlphaMode::AUTO && submesh.textureShadow)){
                return LightBakeAlphaMode::MASK;
            }
            return LightBakeAlphaMode::SOLID;
        }

        void lbcHashBuffer(LbcHash& hash, const Buffer& buffer){
            hash.put((uint64_t)buffer.getSize());
            hash.put((uint64_t)buffer.getCount());
            hash.put((uint64_t)buffer.getStride());
            if (buffer.getData() && !buffer.isDataReleased()) hash.bytes(buffer.getData(), buffer.getSize());
            for (const auto& [type, attribute] : buffer.getAttributes()){
                hash.put((int)type);
                hash.put((uint64_t)attribute.getOffset());
                hash.put((int)attribute.getDataType());
                hash.put(attribute.getElements());
                hash.put(attribute.getNormalized());
            }
        }

        // The bytes of a mesh's geometry as a hash that does not change across sessions (R30's mesh
        // and lightmap UV revisions: a reimport, a rebuilt primitive or new second UV set changes
        // them). Read once per loaded geometry: vertexcolor::detail::geometryStamp names it
        // without reading the bytes of a model, so a check after the first costs a map lookup.
        uint64_t lbcGeometryContent(const MeshComponent& mesh){
            uint64_t stamp = lbcMix(0x4C42u, mesh.numSubmeshes);
            for (unsigned int s = 0; s < mesh.numSubmeshes; s++) stamp = lbcMix(stamp, lbcVc::geometryStamp(mesh, s));
            static std::unordered_map<uint64_t, uint64_t> cache;
            const auto found = cache.find(stamp);
            if (found != cache.end()) return found->second;

            ModelCpuData::ensure(mesh, "light bake");
            LbcHash hash(0x47454F4Du);
            hash.put(mesh.numSubmeshes);
            lbcHashBuffer(hash, mesh.buffer);
            lbcHashBuffer(hash, mesh.indices);
            hash.put(mesh.numExternalBuffers);
            for (unsigned int i = 0; i < mesh.numExternalBuffers; i++){
                const std::string& name = mesh.eBuffers[i].getName();
                hash.bytes(name.data(), name.size());
                lbcHashBuffer(hash, mesh.eBuffers[i]);
            }
            for (unsigned int s = 0; s < mesh.numSubmeshes; s++){
                const Submesh& submesh = mesh.submeshes[s];
                hash.put((int)submesh.primitiveType);
                for (const auto& [type, attribute] : submesh.attributes){
                    hash.put((int)type);
                    const std::string& name = attribute.getBufferName();
                    hash.bytes(name.data(), name.size());
                    hash.put((uint64_t)attribute.getOffset());
                    hash.put(attribute.getCount());
                    hash.put((int)attribute.getDataType());
                    hash.put(attribute.getElements());
                    hash.put(attribute.getNormalized());
                }
            }
            // a bound against a long session of reloads: what is dropped is read again when asked
            if (cache.size() > 8192) cache.clear();
            cache.emplace(stamp, hash.h);
            return hash.h;
        }

        float lbcSrgbToLinear(uint8_t value){
            static const auto table = [](){
                std::array<float, 256> t{};
                for (int i = 0; i < 256; i++){
                    const float c = (float)i / 255.0f;
                    t[(size_t)i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
                }
                return t;
            }();
            return table[value];
        }

        // A base colour texture as the bake reads it (R19, R46): its average linear colour and,
        // for alpha tests, its alpha
        struct LbcTextureInfo {
            bool read = false;
            Vector3 average = Vector3(1.0f, 1.0f, 1.0f);
            std::shared_ptr<const LightBakeAlphaTexture> alpha;
            // docs/specs/baked-probes-and-indirect.md R24: linear colour at most 256 texels a side
            std::shared_ptr<const LightBakeColorTexture> color;
        };

        // The texture's pixels: its CPU copy when it has one, else its file (a missing file reads
        // nothing and logs nothing: the factor alone counts then)
        bool lbcTexturePixels(const Texture& texture, std::vector<uint8_t>& rgba, int& width, int& height){
            if (texture.empty() || texture.isFramebuffer()) return false;
            if (texture.hasData()){
                TextureData& data = texture.getData();
                if (data.toRgba8(rgba) && data.getWidth() > 0 && data.getHeight() > 0 &&
                        rgba.size() == (size_t)data.getWidth() * (size_t)data.getHeight() * 4){
                    width = data.getWidth();
                    height = data.getHeight();
                    return true;
                }
            }
            const std::string path = texture.getPath(0);
            if (path.empty()) return false;
            jasperengine::Data file;
            if (file.open(path.c_str()) != FileErrors::FILEDATA_OK) return false;
            TextureData data;
            if (!data.loadTexture(&file) || !data.toRgba8(rgba)) return false;
            width = data.getWidth();
            height = data.getHeight();
            return width > 0 && height > 0 && rgba.size() == (size_t)width * (size_t)height * 4;
        }

        LbcTextureInfo lbcReadTexture(const Texture& texture){
            LbcTextureInfo info;
            std::vector<uint8_t> rgba;
            int width = 0, height = 0;
            if (!lbcTexturePixels(texture, rgba, width, height)) return info;
            info.read = true;
            const size_t count = (size_t)width * (size_t)height;
            double sum[3] = {0.0, 0.0, 0.0};
            auto alpha = std::make_shared<LightBakeAlphaTexture>();
            alpha->width = width;
            alpha->height = height;
            alpha->alpha.resize(count);
            for (size_t i = 0; i < count; i++){
                for (int c = 0; c < 3; c++) sum[c] += lbcSrgbToLinear(rgba[i * 4 + (size_t)c]);
                alpha->alpha[i] = rgba[i * 4 + 3];
            }
            info.average = Vector3((float)(sum[0] / (double)count), (float)(sum[1] / (double)count), (float)(sum[2] / (double)count));
            // a point-sampled copy of at most 256 texels a side (what a reflection capture shows)
            {
                const int step = std::max(1, std::max(width, height) / 256);
                auto color = std::make_shared<LightBakeColorTexture>();
                color->width = std::max(1, width / step);
                color->height = std::max(1, height / step);
                color->rgb.resize((size_t)color->width * (size_t)color->height);
                for (int y = 0; y < color->height; y++){
                    for (int x = 0; x < color->width; x++){
                        const size_t i = ((size_t)std::min(y * step, height - 1) * (size_t)width + (size_t)std::min(x * step, width - 1)) * 4;
                        color->rgb[(size_t)y * (size_t)color->width + (size_t)x] =
                            Vector3(lbcSrgbToLinear(rgba[i]), lbcSrgbToLinear(rgba[i + 1]), lbcSrgbToLinear(rgba[i + 2]));
                    }
                }
                info.color = color;
            }
            info.alpha = std::move(alpha);
            return info;
        }

        // The vertices one submesh draws, appended to the contributor's arrays once per range
        // (submeshes commonly share one vertex buffer and differ in their indices)
        struct LbcVertexReader {
            LightBakeContributor& contributor;
            bool preserveNonFinite = false;
            bool normals = true;
            bool lightmapUvs = true;
            bool uvs = true;
            using Range = std::pair<const void*, size_t>;
            std::map<std::tuple<Range, uint32_t, Range, Range, Range>, uint32_t> bases;

            // false when the submesh's positions or indices cannot be read
            bool read(const MeshComponent& mesh, const Submesh& submesh, std::vector<uint32_t>& indices){
                if (submesh.primitiveType != PrimitiveType::TRIANGLES) return false;
                const uint32_t count = lbcVc::submeshVertexCount(mesh, submesh);
                const lbcVc::AttributeSource position = lbcVc::findAttribute(mesh, submesh, AttributeType::POSITION);
                if (!position || count == 0) return false;
                if (!lbcVc::readSubmeshIndices(mesh, submesh, count, indices)) return false;
                const lbcVc::AttributeSource normal = lbcVc::findAttribute(mesh, submesh, AttributeType::NORMAL);
                const lbcVc::AttributeSource uv0 = lbcVc::findAttribute(mesh, submesh, AttributeType::TEXCOORD1);
                const lbcVc::AttributeSource uv1 = lbcVc::findAttribute(mesh, submesh, AttributeType::TEXCOORD2);
                // Two primitives can share positions and one buffer of UV data at different offsets.
                auto range = [](const lbcVc::AttributeSource& a) -> Range {
                    return {a.buffer, a ? a.attribute.getOffset() : 0};
                };
                const auto key = std::make_tuple(range(position), count, range(normal), range(uv0), range(uv1));
                auto found = bases.find(key);
                if (found == bases.end()){
                    const uint32_t base = (uint32_t)contributor.positions.size();
                    float v[4];
                    for (uint32_t i = 0; i < count; i++){
                        if (!lbcVc::readAttribute(position, i, 3, v, preserveNonFinite)){
                            contributor.positions.resize(base);
                            contributor.normals.resize(base);
                            contributor.lightmapUVs.resize(base);
                            contributor.uvs.resize(base);
                            return false;
                        }
                        contributor.positions.push_back(Vector3(v[0], v[1], v[2]));
                        const bool hasNormal = normal && lbcVc::readAttribute(normal, i, 3, v);
                        normals = normals && hasNormal;
                        contributor.normals.push_back(hasNormal ? Vector3(v[0], v[1], v[2]) : Vector3());
                        const bool hasUv0 = uv0 && lbcVc::readAttribute(uv0, i, 2, v, preserveNonFinite);
                        uvs = uvs && hasUv0;
                        contributor.uvs.push_back(hasUv0 ? Vector2(v[0], v[1]) : Vector2());
                        const bool hasUv1 = uv1 && lbcVc::readAttribute(uv1, i, 2, v, preserveNonFinite);
                        lightmapUvs = lightmapUvs && hasUv1;
                        contributor.lightmapUVs.push_back(hasUv1 ? Vector2(v[0], v[1]) : Vector2());
                    }
                    found = bases.emplace(key, base).first;
                }
                for (uint32_t& index : indices) index += found->second;
                return true;
            }

            // an array some range lacks is left out whole: the baker reads empty as none (face
            // normals; no lightmap UV set: MISSING; no UV0: alpha from the factor)
            void finish(bool keepMaskUVs = false){
                // A UV-less sibling cannot discard another submesh's cutout coordinates.
                // Missing ranges already have zero coordinates, as in the tree's fallback.
                if (keepMaskUVs){
                    for (const auto& submesh : contributor.submeshes){
                        if (!submesh.alphaTexture) continue;
                        if (submesh.alphaUsesUV1) lightmapUvs = true;
                        else uvs = true;
                    }
                }
                if (!normals) contributor.normals.clear();
                if (!lightmapUvs) contributor.lightmapUVs.clear();
                if (!uvs) contributor.uvs.clear();
            }
        };

    }

    LightmapUvState LightBakeCollector::uvState(const Scene& scene, Entity entity){
        const MeshComponent* mesh = lbcFind<MeshComponent>(scene, entity);
        if (!mesh) return LightmapUvState::MISSING;
        switch (checkLightmapUvs(*mesh).problem){
            case LightmapUvProblem::None: return LightmapUvState::VALID;
            case LightmapUvProblem::Missing: return LightmapUvState::MISSING;
            case LightmapUvProblem::OutsideUnitSquare: return LightmapUvState::OUT_OF_RANGE;
            case LightmapUvProblem::Overlapping: return LightmapUvState::OVERLAP;
        }
        return LightmapUvState::MISSING;
    }

    std::string LightBakeCollector::modelOf(const Scene& scene, Entity entity, const Project& project, int* meshIndex){
        for (Entity current = entity; current != NULL_ENTITY;){
            const ModelComponent* model = lbcFind<ModelComponent>(scene, current);
            if (model && !model->filename.empty()){
                const std::filesystem::path absolute = project.resolveAssetPath(model->filename).lexically_normal();
                if (!project.isInsideAssetsPath(absolute)) return "";
                if (meshIndex){
                    // a mesh node's mesh, else the model's own (one mesh, or its meshes merged)
                    *meshIndex = 0;
                    for (const auto& [node, mapped] : model->meshNodesMapping){
                        if (mapped != entity || !model->gltfModel || node < 0 || (size_t)node >= model->gltfModel->nodes.size()) continue;
                        *meshIndex = std::max(0, model->gltfModel->nodes[(size_t)node].mesh);
                    }
                }
                return project.normalizeToAssetsRelative(absolute).generic_string();
            }
            current = lightingtransform::parentOf(scene, current);
        }
        return "";
    }

    uint32_t LightBakeCollector::uvLevels(const Scene& scene, Entity entity, const Project* project){
        if (!project) return 0;
        int mesh = 0;
        const std::string path = modelOf(scene, entity, *project, &mesh);
        if (path.empty() || !isModelSource(path)) return 0;
        ModelImportSettings settings;
        if (!modelSettingsOf(*project, path, settings)) return 0;
        // any family's record: its entries are the source's levels
        for (ModelFamily family : {ModelFamily::Desktop, ModelFamily::Mobile, ModelFamily::Web}){
            ModelCookState state;
            if (ModelCookQueue::get().getState(path, family, state) && state.status == ModelCookStatus::Cooked)
                return ModelCooker::coarsestSecondUvLevels(state.record, mesh, settings, project->getModelSettings());
        }
        return 0;
    }

    bool LightBakeCollector::isBakedLight(const LightComponent& light){
        return lightmode::isMixed(light);
    }

    bool LightBakeCollector::isContributor(const MeshComponent& mesh){
        return mesh.enabled && mesh.contributeBakedLighting && mesh.numSubmeshes > 0;
    }

    std::vector<Entity> LightBakeCollector::bakedLights(const Scene& scene){
        std::vector<Entity> out;
        auto lights = scene.getComponentArray<LightComponent>();
        for (size_t i = 0; i < lights->size(); i++){
            if (isBakedLight(lights->getComponentFromIndex(i))) out.push_back(lights->getEntity(i));
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    std::vector<Entity> LightBakeCollector::contributors(const Scene& scene){
        std::vector<Entity> out;
        auto meshes = scene.getComponentArray<MeshComponent>();
        for (size_t i = 0; i < meshes->size(); i++){
            if (isContributor(meshes->getComponentFromIndex(i))) out.push_back(meshes->getEntity(i));
        }
        // a Model's switch on its own (empty) mesh covers the meshes of its nodes
        auto models = scene.getComponentArray<ModelComponent>();
        for (size_t i = 0; i < models->size(); i++){
            const ModelComponent& model = models->getComponentFromIndex(i);
            if (model.meshNodesMapping.empty()) continue;
            const MeshComponent* own = meshes->findComponent(models->getEntity(i));
            if (!own || !own->enabled || !own->contributeBakedLighting) continue;
            for (const auto& [node, child] : model.meshNodesMapping){
                (void)node;
                const MeshComponent* mesh = child != models->getEntity(i) ? meshes->findComponent(child) : nullptr;
                if (mesh && mesh->enabled && mesh->numSubmeshes > 0) out.push_back(child);
            }
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    }

    std::string LightBakeCollector::loadingReason(const Scene& scene, Entity entity, const Project* project){
        if (const MeshComponent* mesh = lbcFind<MeshComponent>(scene, entity)){
            if (!mesh->meshAsset.empty() && mesh->loadedMeshAsset != mesh->meshAsset.path) return "its mesh asset is not read yet";
            // MeshSystem adds or drops a built-in primitive's lightmap set on its next update
            if (mesh->primitiveLightmapMatched != mesh->contributeBakedLighting) return "its lightmap UV set is not built yet";
        }
        for (Entity current = entity; current != NULL_ENTITY; current = lightingtransform::parentOf(scene, current)){
            const ModelComponent* model = lbcFind<ModelComponent>(scene, current);
            if (!model || model->filename.empty()) continue;
            if (model->needUpdateModel) return "its model is loading";
            // the editor draws a model's Desktop cook once it is done (Generate Lightmap UVs lives there)
            if (project && ModelCookQueue::get().getProject() == project){
                const std::string path = modelOf(scene, entity, *project);
                if (!path.empty() && ModelCookQueue::get().isPending(path, ModelFamily::Desktop)) return "its model is cooking";
            }
            break;
        }
        return "";
    }

    std::vector<std::pair<Entity, std::string>> LightBakeCollector::loadingContributors(const Scene& scene, const Project* project){
        std::vector<Entity> candidates;
        auto meshes = scene.getComponentArray<MeshComponent>();
        for (size_t i = 0; i < meshes->size(); i++){
            const MeshComponent& mesh = meshes->getComponentFromIndex(i);
            if (mesh.enabled && mesh.contributeBakedLighting) candidates.push_back(meshes->getEntity(i));
        }
        for (Entity entity : contributors(scene)) candidates.push_back(entity);
        std::sort(candidates.begin(), candidates.end());
        candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
        std::vector<std::pair<Entity, std::string>> out;
        for (Entity entity : candidates){
            std::string why = loadingReason(scene, entity, project);
            if (!why.empty()) out.push_back({entity, std::move(why)});
        }
        return out;
    }

    Entity LightBakeCollector::contributionOwner(const Scene& scene, Entity entity){
        auto meshes = scene.getComponentArray<MeshComponent>();
        const MeshComponent* mesh = meshes->findComponent(entity);
        if (!mesh) return NULL_ENTITY;
        if (mesh->contributeBakedLighting) return entity;
        // a mesh node: the Model above it that maps it
        for (Entity current = entity; current != NULL_ENTITY;){
            const ModelComponent* model = lbcFind<ModelComponent>(scene, current);
            if (model && current != entity){
                for (const auto& [node, child] : model->meshNodesMapping){
                    (void)node;
                    if (child != entity) continue;
                    const MeshComponent* own = meshes->findComponent(current);
                    return own && own->contributeBakedLighting ? current : NULL_ENTITY;
                }
            }
            current = lightingtransform::parentOf(scene, current);
        }
        return NULL_ENTITY;
    }

    float LightBakeCollector::lightmapScaleOf(const Scene& scene, Entity entity, const MeshComponent& mesh){
        const Entity owner = contributionOwner(scene, entity);
        const MeshComponent* own = owner != NULL_ENTITY && owner != entity ? lbcFind<MeshComponent>(scene, owner) : nullptr;
        return own ? own->lightmapScale : mesh.lightmapScale;
    }

    LightBakeLight LightBakeCollector::lightInputs(const Scene& scene, Entity entity, const LightComponent& light){
        LightBakeLight out;
        out.entity = entity;
        out.range = light.range;
        out.softShadows = light.softShadows;
        out.sourceRadius = light.softShadows ? light.shadowSourceRadius : 0.0f;
        out.bakeBounce = light.bakeBounce;
        out.spot = light.type == LightType::SPOT;
        out.outerConeCos = out.spot ? light.outerConeCos : -1.0f;
        Quaternion rotation;
        if (lightingtransform::worldPosition(scene, entity, out.position) && lightingtransform::worldRotation(scene, entity, rotation)){
            Vector3 direction = rotation * light.direction;
            const float length = direction.length();
            out.direction = length > 0.0f ? direction / length : Vector3(0.0f, 0.0f, -1.0f);
        }
        return out;
    }

    BakedLightingSettings LightBakeCollector::settingsOf(const Scene& scene){
        BakedLightingSettings settings;
        settings.texelsPerMeter = scene.getBakeTexelsPerMeter();
        settings.maxAtlasSize = scene.getBakeMaxAtlasSize();
        settings.maskChannels = scene.getBakeMaskChannels();
        settings.bounceChannels = scene.getBakeBounceChannels();
        settings.bounceSamples = scene.getBakeBounceSamples();
        settings.depthTileSize = scene.getBakeDepthTileSize();
        // docs/specs/baked-probes-and-indirect.md R1, R10, R23
        settings.indirect = scene.getBakeIndirect();
        settings.indirectBounces = scene.getBakeIndirectBounces();
        settings.skySamples = scene.getBakeSkySamples();
        settings.indirectResolution = scene.getBakeIndirectResolution();
        settings.lightProbes = (LightProbeBakeMode)scene.getBakeLightProbes();
        settings.probeSpacing = scene.getBakeProbeSpacing();
        settings.maxProbes = scene.getBakeMaxProbes();
        settings.reflectionBounces = scene.getBakeReflectionBounces();
        return settings;
    }

    uint64_t LightBakeCollector::materialHash(const MeshComponent& mesh){
        LbcHash hash(0x4D41544Cu);
        hash.put(mesh.numSubmeshes);
        for (unsigned int s = 0; s < mesh.numSubmeshes; s++){
            const Material& material = mesh.submeshes[s].material;
            for (int c = 0; c < 4; c++) hash.put(material.baseColorFactor[c]);
            const std::string base = material.baseColorTexture.getId().empty() ? material.baseColorTexture.getPath(0) : material.baseColorTexture.getId();
            hash.bytes(base.data(), base.size());
            for (int c = 0; c < 3; c++) hash.put(material.emissiveFactor[c]);
            hash.put(material.emissiveStrength);
            const std::string emissive = material.emissiveTexture.getId().empty() ? material.emissiveTexture.getPath(0) : material.emissiveTexture.getId();
            hash.bytes(emissive.data(), emissive.size());
            hash.put((int)material.emissionGI);
            hash.put(material.metallicFactor);
            hash.put(material.roughnessFactor);
        }
        return hash.h;
    }

    uint64_t LightBakeCollector::ambientHash(const Scene& scene){
        const LightBakeSky sky = skyOf(scene);
        LbcHash hash(0x414D4249u);
        hash.put((int)sky.kind);
        for (const Vector3* v : {&sky.color, &sky.sky, &sky.equator, &sky.ground, &sky.tint}){
            hash.put(v->x);
            hash.put(v->y);
            hash.put(v->z);
        }
        hash.put(sky.rotation);
        hash.put(sky.cubeSize);
        if (!sky.cube.empty()) hash.bytes(sky.cube.data(), sky.cube.size() * sizeof(float));
        return hash.h;
    }

    uint64_t LightBakeCollector::captureHash(const Scene& scene){
        LbcHash hash(0x43415054u);
        hash.put(ambientHash(scene));
        auto lights = scene.getComponentArray<LightComponent>();
        for (size_t i = 0; i < lights->size(); i++){
            const LightComponent& light = lights->getComponentFromIndex(i);
            const Entity entity = lights->getEntity(i);
            if (!light.enabled || light.resolvedIntensity <= 0.0f) continue;
            Vector3 position;
            Quaternion rotation;
            lightingtransform::worldPosition(scene, entity, position);
            lightingtransform::worldRotation(scene, entity, rotation);
            const Vector3 direction = rotation * light.direction;
            hash.put(entity);
            hash.put((int)light.type);
            for (float v : {position.x, position.y, position.z, direction.x, direction.y, direction.z, light.resolvedColor.x,
                            light.resolvedColor.y, light.resolvedColor.z, light.resolvedIntensity, light.range, light.innerConeCos,
                            light.outerConeCos})
                hash.put(v);
            hash.put((int)light.effect);
            hash.put(light.shadows);
        }
        return hash.h;
    }

    uint64_t LightBakeCollector::reflectionInputsHash(int resolution, float nearClip, float farClip, bool includeSky, uint32_t cullingMask){
        LbcHash hash(0x5245464Cu);
        hash.put(resolution);
        hash.put(nearClip);
        hash.put(farClip);
        hash.put(includeSky);
        hash.put(cullingMask);
        return hash.h;
    }

    std::vector<Entity> LightBakeCollector::bakedReflectionProbes(const Scene& scene){
        std::vector<Entity> out;
        auto probes = scene.getComponentArray<ReflectionProbeComponent>();
        for (size_t i = 0; i < probes->size(); i++){
            const Entity entity = probes->getEntity(i);
            Vector3 position;
            if (probes->getComponentFromIndex(i).mode == ReflectionProbeMode::BAKED && lightingtransform::worldPosition(scene, entity, position))
                out.push_back(entity);
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    int LightBakeCollector::captureResolution(unsigned int resolution){
        int size = 16;
        while (size < 512 && size < (int)resolution) size *= 2;
        return size;
    }

    bool LightBakeCollector::lightmapUvAt(const Scene& scene, Entity entity, const Vector3& world, uint32_t& submesh, Vector2& uv, float* distance){
        const MeshComponent* mesh = lbcFind<MeshComponent>(scene, entity);
        if (!mesh) return false;
        ModelCpuData::ensure(*mesh, "light bake");
        LightBakeContributor scratch;
        LbcVertexReader reader{scratch};
        float m[16];
        lbcMatrix(scene, entity, m);
        auto toWorld = [&](const Vector3& p){
            return Vector3(m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12], m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13],
                           m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]);
        };
        // the nearest point of each triangle (Ericson's closest point on a triangle), in barycentrics
        float best = -1.0f;
        for (unsigned int s = 0; s < mesh->numSubmeshes; s++){
            std::vector<uint32_t> indices;
            if (!reader.read(*mesh, mesh->submeshes[s], indices)) continue;
            if (!reader.lightmapUvs || scratch.lightmapUVs.size() != scratch.positions.size()) continue;
            for (size_t k = 0; k + 2 < indices.size(); k += 3){
                const Vector3 a = toWorld(scratch.positions[indices[k]]), b = toWorld(scratch.positions[indices[k + 1]]),
                              c = toWorld(scratch.positions[indices[k + 2]]);
                const Vector3 ab = b - a, ac = c - a, ap = world - a;
                const float d1 = ab.dotProduct(ap), d2 = ac.dotProduct(ap);
                float v = 0.0f, w = 0.0f;
                if (d1 <= 0.0f && d2 <= 0.0f){
                    v = 0.0f; w = 0.0f;
                }else{
                    const Vector3 bp = world - b;
                    const float d3 = ab.dotProduct(bp), d4 = ac.dotProduct(bp);
                    const Vector3 cp = world - c;
                    const float d5 = ab.dotProduct(cp), d6 = ac.dotProduct(cp);
                    const float vc = d1 * d4 - d3 * d2, vb = d5 * d2 - d1 * d6, va = d3 * d6 - d5 * d4;
                    if (d3 >= 0.0f && d4 <= d3){ v = 1.0f; w = 0.0f; }
                    else if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f){ v = d1 / (d1 - d3); w = 0.0f; }
                    else if (d6 >= 0.0f && d5 <= d6){ v = 0.0f; w = 1.0f; }
                    else if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f){ v = 0.0f; w = d2 / (d2 - d6); }
                    else if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f){ w = (d4 - d3) / ((d4 - d3) + (d5 - d6)); v = 1.0f - w; }
                    else{
                        const float denominator = 1.0f / (va + vb + vc);
                        v = vb * denominator;
                        w = vc * denominator;
                    }
                }
                const Vector3 closest = a + ab * v + ac * w;
                const float d = (closest - world).length();
                if (best >= 0.0f && d >= best) continue;
                best = d;
                submesh = s;
                uv = scratch.lightmapUVs[indices[k]] * (1.0f - v - w) + scratch.lightmapUVs[indices[k + 1]] * v + scratch.lightmapUVs[indices[k + 2]] * w;
            }
        }
        reader.finish();
        if (distance) *distance = best;
        return best >= 0.0f;
    }

    LightBakeSky LightBakeCollector::skyOf(const Scene& scene){
        LightBakeSky sky;
        if (scene.getAmbientMode() == AmbientMode::GRADIENT){
            sky.kind = LightBakeSky::Kind::GRADIENT;
            sky.sky = scene.getAmbientSkyColorLinear();
            sky.equator = scene.getAmbientEquatorColorLinear();
            sky.ground = scene.getAmbientGroundColorLinear();
            return sky;
        }
        sky.kind = LightBakeSky::Kind::COLOR;
        sky.color = scene.getGlobalIlluminationColorLinear() * scene.getGlobalIlluminationIntensity();
        // a skybox that lights the scene (IBL) is the sky its image shows, as Lit's irradiance map
        // has it (RenderSystem::environmentInfo: the sky's colour and rotation)
        auto skies = scene.getComponentArray<SkyboxComponent>();
        if (skies->size() > 0){
            SkyboxComponent& skybox = const_cast<SkyboxComponent&>(skies->getComponentFromIndex(0));
            if (!skybox.texture.empty() && skybox.texture.getNumFaces() == 6){
                TextureLoadResult load = skybox.texture.load();
                constexpr int CUBE_SIZE = 128;   // (review: a 128 to 512 texel probe shows no 32-texel blocks)
                if (load.state == ResourceLoadState::Finished && load.data && IBLEnvironment::linearFaces(*load.data, CUBE_SIZE, sky.cube)){
                    sky.kind = LightBakeSky::Kind::CUBE;
                    sky.cubeSize = CUBE_SIZE;
                    sky.tint = Color::sRGBToLinear(Vector3(skybox.color.x, skybox.color.y, skybox.color.z));
                    sky.rotation = Angle::defaultToRad(skybox.rotation);
                }
            }
        }
        return sky;
    }

    uint64_t LightBakeCollector::settingsHash(const BakedLightingSettings& settings){
        LbcHash hash(0x53455454u);
        hash.put(settings.texelsPerMeter);
        hash.put(settings.maxAtlasSize);
        hash.put(settings.maskChannels);
        hash.put(settings.bounceChannels);
        hash.put(settings.bounceSamples);
        hash.put(settings.depthTileSize);
        return hash.h;
    }

    uint32_t LightBakeCollector::transformHash(const Scene& scene, Entity entity){
        float matrix[16];
        lbcMatrix(scene, entity, matrix);
        return (uint32_t)(hashContent64(matrix, sizeof(matrix), 0x5452414Eu) & 0xFFFFFFFFull);
    }

    uint64_t LightBakeCollector::contributorHash(const Scene& scene, Entity entity, const MeshComponent& mesh){
        const uint64_t transform = transformHash(scene, entity);

        LbcHash content(0x434F4E54u);
        content.put(lbcGeometryContent(mesh));
        content.put(contributionOwner(scene, entity) != NULL_ENTITY);
        content.put(lightmapScaleOf(scene, entity, mesh));
        content.put(mesh.castShadows);
        content.put(mesh.receiveShadows);
        content.put(mesh.numSubmeshes);
        for (unsigned int s = 0; s < mesh.numSubmeshes; s++){
            content.put(lbcAlphaMode(mesh.submeshes[s]));
            content.put(mesh.submeshes[s].material.alphaCutoff);
        }
        return (content.h & 0xFFFFFFFF00000000ull) | (transform & 0xFFFFFFFFull);
    }

    bool LightBakeCollector::worldBounds(const Scene& scene, Entity entity, const MeshComponent& mesh, AABB& out){
        if (mesh.aabb.isNull() || mesh.aabb.isInfinite()) return false;
        Matrix4 matrix;
        out = mesh.aabb;
        if (lightingtransform::modelMatrix(scene, entity, matrix)) out.transform(matrix);
        return true;
    }

    double LightBakeCollector::submeshWorldArea(const Scene& scene, Entity entity, uint32_t submesh){
        const MeshComponent* mesh = lbcFind<MeshComponent>(scene, entity);
        if (!mesh || submesh >= mesh->numSubmeshes) return 0.0;
        ModelCpuData::ensure(*mesh, "light bake");
        LightBakeContributor scratch;
        LbcVertexReader reader{scratch};
        std::vector<uint32_t> indices;
        if (!reader.read(*mesh, mesh->submeshes[submesh], indices)) return 0.0;
        float m[16];
        lbcMatrix(scene, entity, m);
        auto world = [&](const Vector3& p){
            return Vector3(m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12], m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13],
                           m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]);
        };
        double area = 0.0;
        for (size_t k = 0; k + 2 < indices.size(); k += 3){
            const Vector3 a = world(scratch.positions[indices[k]]);
            const Vector3 b = world(scratch.positions[indices[k + 1]]);
            const Vector3 c = world(scratch.positions[indices[k + 2]]);
            area += 0.5 * (double)(b - a).crossProduct(c - a).length();
        }
        return area;
    }

    std::shared_ptr<LightBakeInput> LightBakeCollector::collect(const Scene& scene, const Options& options){
        auto input = std::make_shared<LightBakeInput>();
        input->settings = settingsOf(scene);
        input->quality = options.quality;
        input->bakedAt = options.bakedAt;
        input->settingsHash = settingsHash(input->settings);

        bool anyBounce = false;
        for (Entity entity : bakedLights(scene)){
            const LightComponent* light = lbcFind<LightComponent>(scene, entity);
            input->lights.push_back(lightInputs(scene, entity, *light));
            anyBounce = anyBounce || light->bakeBounce;
        }

        // docs/specs/baked-probes-and-indirect.md R4, R11, R24, R29: the sky, the Light Probe Groups,
        // what the reflection captures see, and the hashes of their staleness
        input->sky = skyOf(scene);
        input->ambientHash = ambientHash(scene);
        input->captureHash = captureHash(scene);
        {
            auto groups = scene.getComponentArray<LightProbeGroupComponent>();
            for (size_t i = 0; i < groups->size(); i++){
                const Entity entity = groups->getEntity(i);
                Vector3 position, scale;
                if (!lightingtransform::worldPosition(scene, entity, position)) continue;
                lightingtransform::worldScale(scene, entity, scale);
                const LightProbeGroupComponent& group = groups->getComponentFromIndex(i);
                const Vector3 half(std::fabs(group.size.x * scale.x) * 0.5f, std::fabs(group.size.y * scale.y) * 0.5f,
                                   std::fabs(group.size.z * scale.z) * 0.5f);
                LightBakeProbeGroup box;
                box.entity = entity;
                box.boxMin = position - half;
                box.boxMax = position + half;
                box.spacing = std::clamp(group.spacing, 0.25f, 16.0f);
                input->probeGroups.push_back(box);
            }
            std::sort(input->probeGroups.begin(), input->probeGroups.end(), [](const LightBakeProbeGroup& a, const LightBakeProbeGroup& b){ return a.entity < b.entity; });
        }
        for (Entity entity : bakedReflectionProbes(scene)){
            const ReflectionProbeComponent& probe = *lbcFind<ReflectionProbeComponent>(scene, entity);
            // (bakedReflectionProbes: each has a Transform)
            Vector3 scale;
            Matrix4 model;
            LightBakeReflectionProbe capture;
            capture.entity = entity;
            lightingtransform::worldPosition(scene, entity, capture.position);
            lightingtransform::worldScale(scene, entity, scale);
            lightingtransform::modelMatrix(scene, entity, model);
            capture.resolution = captureResolution(probe.resolution);
            capture.nearClip = probe.nearClip;
            capture.farClip = probe.farClip;
            capture.includeSky = probe.includeSky;
            capture.cullingMask = probe.cullingMask;
            // its influence box as RenderSystem::selectReflectionProbe makes it
            const Vector3 center = model * probe.boxOffset;
            const Vector3 half(std::fabs(probe.boxSize.x * scale.x) * 0.5f, std::fabs(probe.boxSize.y * scale.y) * 0.5f,
                               std::fabs(probe.boxSize.z * scale.z) * 0.5f);
            capture.boxMin = center - half;
            capture.boxMax = center + half;
            capture.inputsHash = reflectionInputsHash(capture.resolution, probe.nearClip, probe.farClip, probe.includeSky, probe.cullingMask);
            input->reflectionProbes.push_back(capture);
        }
        // every light, for the captures and the paths of the indirect light, the probes and the bounce
        // lights' colour (docs/specs/baked-probes-and-indirect.md R3, R14, R24, R63)
        const bool indirectInputs = input->settings.indirect || input->settings.lightProbes != LightProbeBakeMode::OFF;
        const bool captures = !input->reflectionProbes.empty();
        if (captures || indirectInputs){
            auto lights = scene.getComponentArray<LightComponent>();
            for (size_t i = 0; i < lights->size(); i++){
                const LightComponent& light = lights->getComponentFromIndex(i);
                const Entity entity = lights->getEntity(i);
                if (!light.enabled || light.resolvedIntensity <= 0.0f) continue;
                LightBakeCaptureLight capture;
                capture.entity = entity;
                capture.type = light.type == LightType::DIRECTIONAL ? LightBakeCaptureLight::Type::DIRECTIONAL
                             : light.type == LightType::SPOT ? LightBakeCaptureLight::Type::SPOT : LightBakeCaptureLight::Type::POINT;
                lightingtransform::worldPosition(scene, entity, capture.position);
                Quaternion rotation;
                lightingtransform::worldRotation(scene, entity, rotation);
                capture.direction = (rotation * light.direction);
                if (capture.direction.length() > 0.0f) capture.direction.normalize();
                // its effect at time 0 (R24), as the editor shows it without Preview Effects
                const float effect = light.effect == LightEffect::NONE ? 1.0f :
                    LightEffects::evaluate(light.effect, LightEffects::paramsOf(light), LightEffects::resolveSeed(light.effectSeed, entity), 0.0);
                capture.color = light.resolvedColor * (light.resolvedIntensity * effect);
                capture.range = light.range;
                capture.innerConeCos = light.type == LightType::SPOT ? light.innerConeCos : -2.0f;
                capture.outerConeCos = light.type == LightType::SPOT ? light.outerConeCos : -2.0f;
                capture.shadows = light.shadows;
                input->captureLights.push_back(capture);
            }
        }

        // albedo only matters to a bounce (R46) and to the indirect light, probes and captures: no
        // texture is decoded for a bake without them
        const bool needAlbedo = (anyBounce && options.quality == LightBakeQuality::FINAL && input->settings.bounceChannels > 0) ||
                                indirectInputs || captures;
        collectGeometry(scene, *input, &options, needAlbedo, indirectInputs || captures);
        return input;
    }

    namespace {

        AABB lbcAOBounds(const std::vector<Vector3>& positions){
            // Render bounds may still describe a previous frame or depend on the
            // camera. Use the same bind-pose positions the worker will expand.
            AABB bounds;
            for (const Vector3& p : positions){
                if (!p.isValid()) return AABB(AABB::BOXTYPE_INFINITE);
                bounds.merge(p);
            }
            return bounds;
        }

        Matrix4 lbcAOMatrix(const float* world){
            Matrix4 matrix;
            std::memcpy((float*)matrix, world, 16 * sizeof(float));
            return matrix;
        }

        void lbcCullAOCopies(LightBakeContributor& caster, const AABB& reach){
            const AABB local = lbcAOBounds(caster.positions);
            if (!local.isFinite()) return;
            auto outside = [&](const float* world){
                const Matrix4 matrix = lbcAOMatrix(world);
                if (!matrix.isValid() || !matrix.isAffine()) return false;
                AABB box = local;
                box.transform(matrix);
                return box.getMinimum().isValid() && box.getMaximum().isValid() && !box.intersects(reach);
            };
            auto& copies = caster.aoInstances;
            if (copies.empty()){
                if (!outside(caster.worldTransform)) return;
            }else{
                copies.erase(std::remove_if(copies.begin(), copies.end(), [&](const LightBakeAOInstance& copy){
                    return outside(copy.worldTransform);
                }), copies.end());
                if (!copies.empty()) return;
            }
            // An empty batch must not fall through to a draw at its root. Keep
            // submesh order and masks so a copy moved into range stales the job.
            for (auto& part : caster.submeshes) part.occludes = false;
        }

    }

    AABB LightBakeCollector::sceneAOReach(const std::vector<Vector3>& positions, const Matrix4& model, float distance, bool world){
        AABB box = lbcAOBounds(positions);
        if (!box.isFinite() || !model.isValid() || !model.isAffine() || !std::isfinite(distance)) return AABB(AABB::BOXTYPE_INFINITE);
        // Vertex rays start slightly off the surface in mesh space. A local
        // distance scales with the model too, including a nonuniform scale.
        const Vector3 localMargin(std::max(box.getSize().length() * 1e-4f, 1e-7f) + (world ? 0.0f : distance));
        if (!localMargin.isValid()) return AABB(AABB::BOXTYPE_INFINITE);
        box.getMinimum() -= localMargin;
        box.getMaximum() += localMargin;
        box.transform(model);
        // Include the texture baker's world-space bias and rounding at large coordinates.
        const float extent = std::max(box.getMinimum().length(), box.getMaximum().length());
        const Vector3 worldMargin((world ? distance : 0.0f) + 1e-5f + 16 * std::numeric_limits<float>::epsilon() * extent);
        if (!worldMargin.isValid()) return AABB(AABB::BOXTYPE_INFINITE);
        box.getMinimum() -= worldMargin;
        box.getMaximum() += worldMargin;
        return box;
    }

    std::shared_ptr<LightBakeInput> LightBakeCollector::collectOccluders(const Scene& scene, const TextureTarget* target, std::string* error,
                                                                      const AABB* vertexReach){
        auto input = std::make_shared<LightBakeInput>();
        collectGeometry(scene, *input, nullptr, false, false, target);
        AABB reach;
        if (vertexReach) reach = *vertexReach;
        if (target && target->sceneScope && target->distance > 0.0f && !input->contributors.empty()){
            const auto& receiver = input->contributors.front();
            reach = sceneAOReach(receiver.positions, lbcAOMatrix(receiver.worldTransform), target->distance, true);
        }
        // S105 R63: 2 GB at peak. Leave room for a 4096-square raster, UV
        // validation and PNG encoding. This also keeps tree indices below 32 bits.
        constexpr uint64_t budget = 2000000000ull - 256ull * 1024 * 1024;
        uint64_t bytes = 0;
        std::set<const LightBakeAlphaTexture*> images;
        for (LightBakeContributor& caster : input->contributors){
            for (const auto& copy : caster.aoInstances){
                for (float value : copy.worldTransform){
                    if (!std::isfinite(value)){
                        if (error) *error = "Repair invalid instance transforms before baking AO.";
                        return nullptr;
                    }
                }
            }
            if (reach.isFinite() && (!target || &caster != &input->contributors.front())) lbcCullAOCopies(caster, reach);
            bytes += (caster.positions.capacity() + caster.normals.capacity()) * sizeof(Vector3) +
                     (caster.uvs.capacity() + caster.lightmapUVs.capacity()) * sizeof(Vector2) +
                     caster.aoInstances.capacity() * sizeof(LightBakeAOInstance);
            uint64_t perCopy = 0;
            bool solid = false, cutout = false;
            for (const LightBakeSubmesh& part : caster.submeshes){
                bytes += part.indices.capacity() * sizeof(uint32_t);
                if (part.opacity) bytes += part.opacity->values.capacity() * sizeof(float);
                if (part.alphaTexture && images.insert(part.alphaTexture.get()).second) bytes += part.alphaTexture->alpha.capacity();
                if (!part.occludes || part.indices.empty() || part.alphaMode == LightBakeAlphaMode::BLEND) continue;
                const bool mask = part.alphaMode == LightBakeAlphaMode::MASK;
                if (mask) cutout = true;
                else solid = true;
                // MeshBvh's triangle copies, order, boxes and build nodes, plus
                // index and cutout arrays with headroom for vector growth.
                perCopy += 192 + (part.indices.size() / 3) * (mask ? 224ull : 160ull);
            }
            // Solid and alpha-tested submeshes have separate vertex ranges.
            perCopy += 2ull * sizeof(Vector3) * caster.positions.size() * (solid + cutout);
            const uint64_t copies = std::max<size_t>(1, caster.aoInstances.size());
            if (bytes > budget || perCopy > (budget - bytes) / copies){
                if (error) *error = "AO geometry exceeds the 2 GB bake budget. Reduce Max Distance, caster detail or the number of nearby instances.";
                return nullptr;
            }
            bytes += copies * perCopy;
        }
        return input;
    }

    namespace {

        const InstancedMeshComponent* lbcBatch(const Scene& scene, Entity entity){
            const auto* batch = lbcFind<InstancedMeshComponent>(scene, entity);
            return batch && batch->enabled ? batch : nullptr;
        }

        // Use the authored order, visibility and draw cap. renderInstances is a
        // camera-dependent list and can still be empty before the first frame.
        std::vector<LightBakeAOInstance> lbcAOInstances(const Scene& scene, Entity entity, const InstancedMeshComponent& batch){
            Matrix4 root;
            lightingtransform::modelMatrix(scene, entity, root);
            const size_t count = std::min<size_t>(batch.instances.size(), batch.maxInstances);
            std::vector<LightBakeAOInstance> copies;
            for (size_t i = 0; i < count; ++i){
                const InstanceData& instance = batch.instances[i];
                if (!instance.visible) continue;
                // Billboards use their camera-independent orientation, as in SceneBvh.
                const Quaternion rotation = batch.instancedBillboard ? Quaternion() : instance.rotation;
                const Matrix4 world = root.affineMultiply(Matrix4::composeTRS(instance.position, rotation, instance.scale));
                LightBakeAOInstance& copy = copies.emplace_back();
                std::memcpy(copy.worldTransform, (const float*)world, sizeof(copy.worldTransform));
                const Rect& rect = instance.textureRect;
                copy.uvScale = Vector2(rect.getWidth(), rect.getHeight());
                copy.uvOffset = Vector2(rect.getX(), rect.getY());
                copy.color = instance.color;
            }
            return copies;
        }

        uint8_t lbcOpacityChannels(const Material& material){
            const auto& channels = material.pbr->vertexColor;
            if (channels.use == VertexColorUse::TINT) return channels.alphaOpacity ? jasperengine::vertexcolor::CHANNEL_A : 0;
            if (channels.use != VertexColorUse::MASKS) return 0;
            uint8_t mask = 0;
            for (int c = 0; c < 4; ++c){
                if (MaterialPbr::getVertexColorTarget(channels, c) == VertexColorTarget::OPACITY) mask |= (uint8_t)(1u << c);
            }
            return mask;
        }

        struct LbcAOPaint {
            const jasperengine::vertexcolor::TargetData* data = nullptr;
            jasperengine::vertexcolor::Format format = jasperengine::vertexcolor::Format::RGBA8;
            std::shared_ptr<const jasperengine::vertexcolor::MeshView> mesh;
        };

        LbcAOPaint lbcAOPaint(const Scene& scene, Entity entity, unsigned int submesh){
            if (!scene.getComponentArray<VertexColorsComponent>()->size()) return {};
            // A model's mesh nodes draw the paint on its root. The render path's
            // helpers populate the .vcolors and MeshView caches on the main thread.
            Scene* cache = const_cast<Scene*>(&scene);
            for (Entity owner = entity; owner != NULL_ENTITY; owner = lightingtransform::parentOf(scene, owner)){
                auto* colors = lbcFind<VertexColorsComponent>(scene, owner);
                if (!colors || !colors->enabled) continue;
                for (const auto& target : lbcVc::resolveTargets(cache, owner)){
                    if (target.meshEntity != entity || target.submesh != submesh) continue;
                    if (!lbcVc::loadComponentData(cache, owner, *colors) || !colors->loaded) return {};
                    const auto* data = colors->loaded->find(target.key);
                    if (!data || data->base.size() != target.vertexCount) return {};
                    auto view = jasperengine::vertexcolor::sceneMeshView(cache, owner, target.key);
                    if (!view || !data->fingerprint.sameTopology(view->fingerprint())) return {};
                    return {data, colors->format, std::move(view)};
                }
            }
            return {};
        }

        std::shared_ptr<const LightBakeAOOpacity> lbcAOOpacity(const Scene& scene, Entity entity, const MeshComponent& mesh,
                                                              unsigned int s, uint8_t channels){
            if (!channels) return {};
            const auto& part = mesh.submeshes[s];
            const LbcAOPaint paint = lbcAOPaint(scene, entity, s);
            const auto color = lbcVc::findAttribute(mesh, part, AttributeType::COLOR);
            std::vector<uint32_t> assetIndices;
            if (!paint.data){
                if (!color || (channels == jasperengine::vertexcolor::CHANNEL_A && color.attribute.getElements() < 4)) return {};
                ModelCpuData::ensure(mesh, "AO cutouts");
                if (!lbcVc::readSubmeshIndices(mesh, part, lbcVc::submeshVertexCount(mesh, part), assetIndices)) return {};
            }
            const auto& indices = paint.data ? paint.mesh->indices : assetIndices;
            auto result = std::make_shared<LightBakeAOOpacity>();
            for (unsigned int c = 0; c < 4; ++c) if (channels & (1u << c)) ++result->channels;
            result->values.reserve(indices.size() * result->channels);
            for (size_t i = 0; i < indices.size(); ++i){
                Vector4 value;
                if (paint.data){
                    value = jasperengine::vertexcolor::quantize(paint.data->cornerValue((uint32_t)i, indices), paint.format);
                }else{
                    float v[4];
                    if (!lbcVc::readAttribute(color, indices[i], 4, v)) return {};
                    value = Vector4(v[0], v[1], v[2], v[3]);
                }
                for (unsigned int c = 0; c < 4; ++c){
                    if (channels & (1u << c)) result->values.push_back(value[c]);
                }
            }
            return result;
        }

        struct LbcGeometryPart {
            Entity entity;
            const MeshComponent* mesh;
            const LightBakeCollector::TextureTarget* target;
            bool receiver;
            std::vector<LightBakeAOInstance> instances;

            bool includes(unsigned int s) const {
                return !target || ((entity == target->mesh && s == target->submesh) == receiver);
            }
        };

        std::vector<LbcGeometryPart> lbcGeometryParts(const Scene& scene, bool occludersOnly, const LightBakeCollector::TextureTarget* target){
            std::vector<LbcGeometryPart> parts;
            if (target){
                const MeshComponent* mesh = lbcFind<MeshComponent>(scene, target->mesh);
                if (!mesh || target->submesh >= mesh->numSubmeshes) return parts;
                parts.push_back({target->mesh, mesh, target, true, {}});
                if (!target->sceneScope) return parts;
            }
            for (Entity entity : LightBakeCollector::contributors(scene)){
                const MeshComponent* mesh = lbcFind<MeshComponent>(scene, entity);
                if (occludersOnly && !mesh->castShadows) continue;
                if (target && entity == target->mesh && mesh->numSubmeshes == 1) continue;
                LbcGeometryPart part{entity, mesh, target, false, {}};
                if (const auto* batch = occludersOnly ? lbcBatch(scene, entity) : nullptr){
                    part.instances = lbcAOInstances(scene, entity, *batch);
                    if (part.instances.empty()) continue; // a batch never draws the source as an extra copy
                }
                parts.push_back(std::move(part));
            }
            return parts;
        }

    }

    const char* LightBakeCollector::sceneAORefusal(const Scene& scene, Entity mesh){
        return lbcBatch(scene, mesh) ? "An instanced mesh shares one AO mask. Use Object (scope self) for shared AO, "
                                      "or separate the instances into meshes to bake different scene contacts." : nullptr;
    }

    uint64_t LightBakeCollector::occluderHash(const Scene& scene, const TextureTarget* target, const LightBakeInput* snapshot){
        LbcHash hash(0x414F5445u);
        std::map<std::string, uint64_t> masks;
        const auto parts = lbcGeometryParts(scene, true, target);
        for (size_t i = 0; i < parts.size(); i++){
            const LbcGeometryPart& part = parts[i];
            hash.put(part.entity);
            hash.put(transformHash(scene, part.entity));
            hash.put((uint64_t)part.instances.size());
            for (const auto& copy : part.instances) hash.bytes(copy.worldTransform, sizeof(copy.worldTransform));
            const MeshComponent& mesh = *part.mesh;
            size_t index = 0;
            for (unsigned int s = 0; s < mesh.numSubmeshes; s++){
                if (!part.includes(s)) continue;
                const size_t submeshIndex = index++;
                hash.put(lbcVc::geometryStamp(mesh, s));
                const Submesh& submesh = mesh.submeshes[s];
                const LightBakeAlphaMode mode = lbcAlphaMode(submesh);
                hash.put(mode);
                if (mode != LightBakeAlphaMode::MASK) continue;
                const Material& material = submesh.material;
                hash.put(material.alphaCutoff);
                hash.put(material.baseColorFactor.w);
                const uint8_t opacity = lbcOpacityChannels(material);
                hash.put(opacity);
                if (opacity){
                    const auto stream = snapshot ? snapshot->contributors.at(i).submeshes.at(submeshIndex).opacity :
                                                   lbcAOOpacity(scene, part.entity, mesh, s, opacity);
                    hash.put((uint64_t)(stream ? stream->values.size() : 0));
                    if (stream && !stream->values.empty()) hash.bytes(stream->values.data(), stream->values.size() * sizeof(float));
                }
                if (!part.instances.empty()){
                    for (const auto& copy : part.instances){
                        for (int c = 0; c < 4; ++c){
                            if (opacity & (1u << c)) hash.put(copy.color[c]);
                        }
                        hash.put(copy.uvScale.x);
                        hash.put(copy.uvScale.y);
                        hash.put(copy.uvOffset.x);
                        hash.put(copy.uvOffset.y);
                    }
                }
                const Texture& texture = material.baseColorTexture;
                const std::string id = texture.getId().empty() ? texture.getPath(0) : texture.getId();
                hash.bytes(id.data(), id.size());
                // A reimport can replace the alpha pixels without changing their asset ID.
                // At dispatch the snapshot already owns them. Recheck each image once at commit.
                if (!texture.empty() && !texture.isFramebuffer()){
                    auto [it, inserted] = masks.emplace(id, 0);
                    if (inserted){
                        const auto alpha = snapshot ? snapshot->contributors.at(i).submeshes.at(submeshIndex).alphaTexture :
                                                      lbcReadTexture(texture).alpha;
                        if (alpha){
                            LbcHash image(0x414C5048u);
                            image.put(alpha->width);
                            image.put(alpha->height);
                            image.bytes(alpha->alpha.data(), alpha->alpha.size());
                            it->second = image.h;
                        }
                    }
                    hash.put(it->second);
                }
                hash.put(material.baseColorTexCoord);
                hash.put(texture.getWrapU());
                hash.put(texture.getWrapV());
                const Rect drawn = RenderSystem::getDrawnTextureRect(submesh);
                hash.put(drawn.getX());
                hash.put(drawn.getY());
                hash.put(drawn.getWidth());
                hash.put(drawn.getHeight());
            }
        }
        return hash.h;
    }

    void LightBakeCollector::collectGeometry(const Scene& scene, LightBakeInput& input, const Options* bake, bool needAlbedo, bool needRadiance,
                                            const TextureTarget* target){
        std::map<std::string, LbcTextureInfo> textures;
        auto textureInfo = [&](const Texture& texture) -> const LbcTextureInfo& {
            const std::string key = texture.getId().empty() ? texture.getPath(0) : texture.getId();
            auto found = textures.find(key);
            if (found == textures.end()) found = textures.emplace(key, lbcReadTexture(texture)).first;
            return found->second;
        };

        for (LbcGeometryPart& part : lbcGeometryParts(scene, !bake, target)){
            const Entity entity = part.entity;
            const MeshComponent& mesh = *part.mesh;
            ModelCpuData::ensure(mesh, "light bake");
            LightBakeContributor contributor;
            contributor.entity = entity;
            lbcMatrix(scene, entity, contributor.worldTransform);
            contributor.aoInstances = std::move(part.instances);
            if (bake){
                contributor.lightmapScale = lightmapScaleOf(scene, entity, mesh);
                contributor.lightmapUvLevels = uvLevels(scene, entity, bake->project);
            }

            LbcVertexReader reader{contributor, target != nullptr};
            for (unsigned int s = 0; s < mesh.numSubmeshes; s++){
                if (!part.includes(s)) continue;
                const Submesh& source = mesh.submeshes[s];
                LightBakeSubmesh submesh;
                submesh.occludes = part.receiver || mesh.castShadows;
                submesh.receives = mesh.receiveShadows;
                if (!reader.read(mesh, source, submesh.indices)) submesh.indices.clear();

                const Material& material = source.material;
                submesh.alphaMode = lbcAlphaMode(source);
                submesh.alphaCutoff = material.alphaCutoff;
                submesh.baseAlpha = material.baseColorFactor.w;
                const bool texture = !material.baseColorTexture.empty() && !material.baseColorTexture.isFramebuffer();
                Vector3 average(1.0f, 1.0f, 1.0f);
                if (texture && (needAlbedo || submesh.alphaMode == LightBakeAlphaMode::MASK)){
                    const LbcTextureInfo& info = textureInfo(material.baseColorTexture);
                    average = info.average;
                    if (submesh.alphaMode == LightBakeAlphaMode::MASK) submesh.alphaTexture = info.alpha;
                }
                if (!bake && submesh.alphaMode == LightBakeAlphaMode::MASK){
                    submesh.opacityChannels = lbcOpacityChannels(material);
                    submesh.opacity = lbcAOOpacity(scene, entity, mesh, s, submesh.opacityChannels);
                    // AO follows Lit's base-colour UV selection. Tiling, offset and
                    // the sprite frame only apply to the primary coordinates.
                    submesh.alphaUsesUV1 = material.baseColorTexCoord == 1 && lbcVc::findAttribute(mesh, source, AttributeType::TEXCOORD2);
                    submesh.alphaWrapU = material.baseColorTexture.getWrapU();
                    submesh.alphaWrapV = material.baseColorTexture.getWrapV();
                    if (!submesh.alphaUsesUV1){
                        const Rect drawn = RenderSystem::getDrawnTextureRect(source);
                        submesh.uvScale = Vector2(drawn.getWidth(), drawn.getHeight());
                        submesh.uvOffset = Vector2(drawn.getX(), drawn.getY());
                    }
                }else if (source.hasTextureRect){
                    submesh.uvScale = Vector2(source.textureRect.getWidth(), source.textureRect.getHeight());
                    submesh.uvOffset = Vector2(source.textureRect.getX(), source.textureRect.getY());
                }
                const Vector3 albedo(material.baseColorFactor.x * average.x, material.baseColorFactor.y * average.y,
                                     material.baseColorFactor.z * average.z);
                submesh.albedoLuminance = std::clamp(0.2126f * albedo.x + 0.7152f * albedo.y + 0.0722f * albedo.z, 0.0f, 1.0f);
                // docs/specs/baked-probes-and-indirect.md R5, R24
                submesh.albedo = Vector3(std::clamp(albedo.x, 0.0f, 1.0f), std::clamp(albedo.y, 0.0f, 1.0f), std::clamp(albedo.z, 0.0f, 1.0f));
                submesh.metallic = std::clamp(material.metallicFactor, 0.0f, 1.0f);
                submesh.roughness = std::clamp(material.roughnessFactor, 0.0f, 1.0f);
                // the paths and the captures see the texture (R5, R24); the bounce of S105 alone its average
                if (needRadiance && texture){
                    const LbcTextureInfo& info = textureInfo(material.baseColorTexture);
                    if (info.color){
                        // the factor in the copy, so a hit's colour is the copy's texel
                        auto tinted = std::make_shared<LightBakeColorTexture>(*info.color);
                        for (Vector3& rgb : tinted->rgb) rgb = Vector3(rgb.x * material.baseColorFactor.x, rgb.y * material.baseColorFactor.y, rgb.z * material.baseColorFactor.z);
                        submesh.colorTexture = tinted;
                    }
                }
                if (needRadiance && material.emissionGI == MaterialEmissionGI::BAKED){
                    Vector3 emissive = material.emissiveFactor * std::max(material.emissiveStrength, 0.0f);
                    emissive = Vector3(std::max(emissive.x, 0.0f), std::max(emissive.y, 0.0f), std::max(emissive.z, 0.0f));
                    if (!material.emissiveTexture.empty() && !material.emissiveTexture.isFramebuffer()){
                        const LbcTextureInfo& info = textureInfo(material.emissiveTexture);
                        if (info.color){
                            // per texel at the hit, as the albedo (review: a sign is not a flat patch)
                            auto tinted = std::make_shared<LightBakeColorTexture>(*info.color);
                            for (Vector3& rgb : tinted->rgb) rgb = Vector3(rgb.x * emissive.x, rgb.y * emissive.y, rgb.z * emissive.z);
                            submesh.emissionTexture = tinted;
                        }
                        if (info.read) emissive = Vector3(emissive.x * info.average.x, emissive.y * info.average.y, emissive.z * info.average.z);
                    }
                    submesh.emission = emissive;
                    submesh.emitsFromBack = mesh.cullingMode == CullingMode::FRONT;
                }
                contributor.submeshes.push_back(std::move(submesh));
            }
            reader.finish(!bake && !part.receiver);
            contributor.renderInProbes = mesh.renderInReflectionProbes;
            contributor.layerBit = 1u << (scene.getEntityLayer(entity) & 31);
            if (bake){
                input.contributorHashes.push_back({entity, contributorHash(scene, entity, mesh)});
                input.materialHashes.push_back({entity, materialHash(mesh)});
            }
            input.contributors.push_back(std::move(contributor));
        }
    }

}
