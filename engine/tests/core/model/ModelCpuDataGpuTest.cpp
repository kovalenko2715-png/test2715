// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Read/Write (docs/specs/S53-model-import-cook.md R11, AC8) through the renderer: a cooked model
// nothing at runtime reads frees the file's mesh bytes after upload and keeps drawing, through a
// reload and a clone, without reading the file again; every reader gets the bytes back; with
// keepCpuData the bytes stay and each reader reads them; the editor never releases. AC7's Medium
// golden: the model cook's Medium output (fixtures/gltf/s41/cooked_medium.glb, held to the cook by
// the editor's ModelCookLoad tests) draws what its source draws.

#include "Engine.h"
#include "Scene.h"
#include "component/MeshComponent.h"
#include "component/ModelComponent.h"
#include "model/CookedModels.h"
#include "model/ModelCpuData.h"
#include "object/Camera.h"
#include "object/Light.h"
#include "object/Model.h"
#include "particles/ParticleMeshes.h"
#include "picking/PickGeometry.h"
#include "pool/MeshBufferPool.h"
#include "pool/MeshLodPool.h"
#include "pool/ModelPool.h"
#include "render/BufferRender.h"
#include "render/SystemRender.h"
#include "sokol/SokolObject.h"
#include "subsystem/MeshSystem.h"
#include "subsystem/RenderSystem.h"
#include "util/MeshTriangles.h"

#include "GpuEnvironment.h"
#include "ImageCompare.h"
#include "LogCapture.h"
#include "Readback.h"
#include "TempDir.h"
#include "TestSystem.h"
#include "subsystem/GltfTriangleSoup.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iterator>
#include <cstdio>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace jasperengine {
    struct SystemTestAccess {
        static System* swap(System* system) {
            std::lock_guard<std::mutex> lock(test::TestSystem::instanceMutex());
            System* previous = System::systemInstance;
            System::systemInstance = system;
            return previous;
        }
    };
}

namespace ModelCpuDataGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    const char* const kAsset = "asset://models/source.glb";

    size_t differingPixels(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b){
        if (a.size() != b.size() || a.empty())
            return (size_t)-1;
        size_t count = 0;
        for (size_t i = 0; i < a.size(); i += 4){
            bool differs = false;
            for (size_t c = 0; c < 3; c++)
                differs = differs || std::abs((int)a[i + c] - (int)b[i + c]) > 2;
            count += differs ? 1 : 0;
        }
        return count;
    }

    class EditorLikeSystem : public TestSystem {
    public:
        bool isEditor() override { return true; }
    };

    class ModelCpuDataGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};
        Light light{&scene};
        bool keepCpuData = false;
        std::shared_ptr<tinygltf::Model> held;

        void SetUp() override{
            scene.setBackgroundColor(0.05f, 0.05f, 0.25f, 1.0f);
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setPosition(0.0f, 1.0f, 6.0f);
            camera.setTarget(0.0f, 0.0f, 0.0f);
            camera.activate();
            light.setType(LightType::DIRECTIONAL);
            light.setDirection(-0.4f, -1.0f, -0.6f);
            light.setIntensity(1.5f);
            Engine::setScene(&scene);
            Engine::setFixedDeltatime(1.0 / 60.0);
            // what an exported game's index.json says of the model
            CookedModels::setProvider([this](const std::string& assetPath, CookedModelEntry& out){
                if (assetPath != "models/source.glb")
                    return false;
                out.file = s41Fixture("source.glb");
                out.keepCpuData = keepCpuData;
                return true;
            });
        }

        void TearDown() override{
            held.reset();
            CookedModels::setProvider(nullptr);
            Engine::setFixedDeltatime(0.0);
            Engine::removeScene(&scene);
            ModelPool::invalidate(MeshSystem::getModelFilenameKey(kAsset));
            ModelCpuData::clear();
        }

        // loads the model and holds its parse: a reference update() does not know of keeps the bytes
        // (ModelCpuData.cpp: "anything else holding the parse"), so the engine's own release, at every
        // 30th frame while one is pending, never comes before the test's, however many frames the
        // load takes
        bool loadHeld(Model& model){
            if (!model.loadModel(kAsset))
                return false;
            held = model.getComponent<ModelComponent>().gltfModel;
            return held != nullptr;
        }

        // the test's release: the parse no longer held, update() frees it now
        void release(){
            held.reset();
            ModelCpuData::update({&scene}, true);
        }

        bool settle(){
            Scene* current = &scene;
            return GpuEnvironment::runFrames([current](){ return current->getSystem<RenderSystem>()->isAllLoaded(); });
        }

        std::vector<uint8_t> frame(){
            GpuEnvironment::drawFrames(2);
            Framebuffer& target = GpuEnvironment::target();
            std::vector<uint8_t> rgba;
            readTexture(target.getRender().getColorTexture(), (int)target.getWidth(), (int)target.getHeight(), rgba);
            return rgba;
        }

        // the mesh entities of the model's file, in their components
        std::vector<MeshComponent*> meshesOf(const tinygltf::Model* parse){
            std::vector<MeshComponent*> out;
            auto meshes = scene.getComponentArray<MeshComponent>();
            for (int i = 0; i < (int)meshes->size(); i++){
                MeshComponent& mesh = meshes->getComponentFromIndex(i);
                if (mesh.numExternalBuffers > 0 && mesh.eBuffers[0].getShareOwner().lock().get() == static_cast<const void*>(parse))
                    out.push_back(&mesh);
            }
            return out;
        }

        static uint64_t fileBytes(const tinygltf::Model& parse){
            uint64_t bytes = 0;
            for (const tinygltf::Buffer& buffer : parse.buffers)
                if (buffer.name != MeshSystem::kSyntheticBufferName)
                    bytes += buffer.data.capacity();
            return bytes;
        }

        static size_t triangleIndices(MeshComponent& mesh){
            size_t count = 0;
            for (const MeshTriangles::MeshSourceView& view : MeshTriangles::collectMeshSourceViews(&mesh))
                if (view.indexBuffer && view.indexBuffer->getData())
                    count += view.indexAttr.getCount();
            return count;
        }
    };

    // #347 (R171): a circuit's most shared road models drew stretched triangles on some visits of
    // its scene. The files of a visit: many Models of one file and fewer of its siblings, of
    // different sizes and index widths (8-bit indices become a synthetic buffer of the parse)
    struct VisitFile {
        const char* name;
        int plates;
        int indexBits;
        int copies;
        // its plates drawn by a PNG the file holds (glTF images: TextureDataPool's generators)
        bool textured = false;
    };

    // a 4x4 orange PNG
    const unsigned char kVisitPng[] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x04,
        0x00, 0x00, 0x00, 0x04, 0x08, 0x02, 0x00, 0x00, 0x00, 0x26, 0x93, 0x09, 0x29, 0x00, 0x00, 0x00, 0x10, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63,
        0x78, 0x56, 0x21, 0x02, 0x47, 0x0c, 0xc4, 0x71, 0x00, 0x66, 0xb2, 0x17, 0x21, 0xed, 0xb3, 0xb2, 0xed, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e,
        0x44, 0xae, 0x42, 0x60, 0x82};
    const std::vector<VisitFile> kCircuitFiles = {{"road", 1, 16, 12}, {"turn", 3, 8, 4}, {"collision", 1, 32, 4}, {"bank", 6, 16, 2}};
    // the port's most shared road piece (186 entities) and its sibling collision file: one draw
    // automatic GPU instancing (S55) makes of all of them
    const std::vector<VisitFile> kInstancedFiles = {{"straight", 1, 16, 200}, {"straight_col", 1, 16, 1}};

    // the files of the test that runs (set before VisitFiles::write)
    std::vector<VisitFile>& visitFileTable(){
        static std::vector<VisitFile> table = kCircuitFiles;
        return table;
    }

    std::string visitAsset(int file){
        return std::string("asset://models/visit_") + visitFileTable()[file].name + ".glb";
    }

    template <typename T>
    void appendValue(std::string& out, T value){
        char bytes[sizeof(T)];
        std::memcpy(bytes, &value, sizeof(T));
        out.append(bytes, sizeof(T));
    }

    // `plates` meshes of a node each; plate p a strip of 2 + p quads (each its own vertex count)
    std::string visitGlb(const VisitFile& file, float shade){
        std::string bin, views, accessors, meshes, nodes, roots, materials;
        int viewCount = 0;
        const auto add = [&](const std::string& bytes, int target, const char* type, int componentType, size_t count, const std::string& bounds){
            while (bin.size() % 4 != 0)
                bin.push_back('\0');
            const size_t offset = bin.size();
            bin += bytes;
            const int view = viewCount++;
            views += std::string(view ? "," : "") + "{\"buffer\":0,\"byteOffset\":" + std::to_string(offset) + ",\"byteLength\":" +
                     std::to_string(bytes.size()) + ",\"target\":" + std::to_string(target) + "}";
            accessors += std::string(view ? "," : "") + "{\"bufferView\":" + std::to_string(view) + ",\"componentType\":" +
                         std::to_string(componentType) + ",\"count\":" + std::to_string(count) + ",\"type\":\"" + type + "\"" + bounds + "}";
            return view;
        };
        for (int p = 0; p < file.plates; p++){
            const int quads = 2 + p;
            const int vertices = 2 * (quads + 1);
            std::string positions, normals, uvs, indices;
            for (int k = 0; k <= quads; k++){
                const float x = (float)p + 0.9f * (float)k / (float)quads;
                for (float z : {-0.4f, 0.4f}){
                    appendValue(positions, x); appendValue(positions, 0.0f); appendValue(positions, z);
                    appendValue(normals, 0.0f); appendValue(normals, 1.0f); appendValue(normals, 0.0f);
                    appendValue(uvs, (float)k / (float)quads); appendValue(uvs, z < 0.0f ? 0.0f : 1.0f);
                }
            }
            for (int q = 0; q < quads; q++){
                const uint32_t a = (uint32_t)(2 * q), b = a + 1, c = a + 2, d = a + 3;
                for (uint32_t index : {a, c, b, b, c, d}){
                    if (file.indexBits == 8) appendValue(indices, (uint8_t)index);
                    else if (file.indexBits == 16) appendValue(indices, (uint16_t)index);
                    else appendValue(indices, index);
                }
            }
            const int indexType = file.indexBits == 8 ? 5121 : file.indexBits == 16 ? 5123 : 5125;
            const std::string bounds = ",\"min\":[" + std::to_string(p) + ",0,-0.4],\"max\":[" + std::to_string((float)p + 0.9f) + ",0,0.4]";
            const int position = add(positions, 34962, "VEC3", 5126, vertices, bounds);
            const int normal = add(normals, 34962, "VEC3", 5126, vertices, "");
            const int uv = file.textured ? add(uvs, 34962, "VEC2", 5126, vertices, "") : -1;
            const int index = add(indices, 34963, "SCALAR", indexType, (size_t)quads * 6, "");
            meshes += std::string(p ? "," : "") + "{\"primitives\":[{\"attributes\":{\"POSITION\":" + std::to_string(position) + ",\"NORMAL\":" +
                      std::to_string(normal) + (uv >= 0 ? ",\"TEXCOORD_0\":" + std::to_string(uv) : std::string()) + "},\"indices\":" + std::to_string(index) + ",\"material\":" + std::to_string(p) + "}]}";
            nodes += std::string(p ? "," : "") + "{\"mesh\":" + std::to_string(p) + ",\"name\":\"Plate " + std::to_string(p) + "\"}";
            roots += std::string(p ? "," : "") + std::to_string(p);
            materials += std::string(p ? "," : "") + "{\"doubleSided\":true,\"pbrMetallicRoughness\":{\"baseColorFactor\":[" + std::to_string(shade) + "," +
                         std::to_string(0.2f + 0.7f * (float)p / (float)file.plates) + ",0.3,1]" +
                         (file.textured ? ",\"baseColorTexture\":{\"index\":0}" : "") + ",\"metallicFactor\":0,\"roughnessFactor\":1}}";
        }
        std::string images;
        if (file.textured){
            while (bin.size() % 4 != 0)
                bin.push_back('\0');
            const size_t offset = bin.size();
            bin.append(reinterpret_cast<const char*>(kVisitPng), sizeof(kVisitPng));
            views += ",{\"buffer\":0,\"byteOffset\":" + std::to_string(offset) + ",\"byteLength\":" + std::to_string(sizeof(kVisitPng)) + "}";
            images = ",\"images\":[{\"bufferView\":" + std::to_string(viewCount++) + ",\"mimeType\":\"image/png\"}],\"textures\":[{\"source\":0}]";
        }
        while (bin.size() % 4 != 0)
            bin.push_back('\0');
        std::string json = "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,\"scenes\":[{\"nodes\":[" + roots + "]}],\"nodes\":[" + nodes +
                           "],\"meshes\":[" + meshes + "],\"materials\":[" + materials + "]" + images + ",\"buffers\":[{\"byteLength\":" +
                           std::to_string(bin.size()) + "}],\"bufferViews\":[" + views + "],\"accessors\":[" + accessors + "]}";
        while (json.size() % 4 != 0)
            json.push_back(' ');
        std::string glb;
        appendValue(glb, (uint32_t)0x46546C67);
        appendValue(glb, (uint32_t)2);
        appendValue(glb, (uint32_t)(12 + 8 + json.size() + 8 + bin.size()));
        appendValue(glb, (uint32_t)json.size());
        appendValue(glb, (uint32_t)0x4E4F534A);
        glb += json;
        appendValue(glb, (uint32_t)bin.size());
        appendValue(glb, (uint32_t)0x004E4942);
        glb += bin;
        return glb;
    }

    // The files of the visits on disk as an exported game's cooked models (nothing at runtime reads
    // them: keepCpuData false), and each one parsed apart: what every mesh of it must show
    struct VisitFiles {
        TempDir dir;
        std::vector<std::string> paths;
        std::vector<std::unique_ptr<tinygltf::Model>> sources;
        // what the export's index says: a script reads the meshes (Read/Write on), the copies stay
        bool keepCpuData = false;

        bool write(){
            for (int f = 0; f < (int)visitFileTable().size(); f++){
                paths.push_back(dir.write(std::string("visit_") + visitFileTable()[f].name + ".glb", visitGlb(visitFileTable()[f], 0.2f + 0.2f * (float)f)).generic_string());
                sources.push_back(std::make_unique<tinygltf::Model>());
                std::string error;
                if (!MeshSystem::parseGLTFFile(paths.back(), *sources.back(), &error)){
                    ADD_FAILURE() << paths.back() << ": " << error;
                    return false;
                }
            }
            std::vector<std::string> cooked = paths;
            const bool keep = keepCpuData;
            CookedModels::setProvider([cooked, keep](const std::string& assetPath, CookedModelEntry& out){
                for (int f = 0; f < (int)visitFileTable().size(); f++){
                    if (assetPath == std::string("models/visit_") + visitFileTable()[f].name + ".glb"){
                        out.file = cooked[(size_t)f];
                        out.keepCpuData = keep;
                        return true;
                    }
                }
                return false;
            });
            return true;
        }

        ~VisitFiles(){
            for (int f = 0; f < (int)visitFileTable().size(); f++)
                ModelPool::invalidate(MeshSystem::getModelFilenameKey(visitAsset(f)));
        }
    };

    // one visit of the circuit: its scene, every Model of every file at a place of its own (the
    // same places on each visit, so every visit draws the first one's frame)
    struct VisitScene {
        Scene scene;
        Camera camera{&scene};
        Light light{&scene};
        struct Placed {
            std::unique_ptr<Model> model;
            int file;
            int copy;
        };
        std::vector<Placed> models;

        VisitScene(){
            scene.setBackgroundColor(0.05f, 0.05f, 0.25f, 1.0f);
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setPosition(0.0f, 12.0f, 7.0f);
            camera.setTarget(0.0f, 0.0f, 0.0f);
            camera.activate();
            light.setType(LightType::DIRECTIONAL);
            light.setDirection(-0.2f, -1.0f, -0.3f);
            light.setIntensity(1.5f);
            light.setShadows(false);
        }

        std::unique_ptr<Model> place(int file, int copy){
            auto model = std::make_unique<Model>(&scene);
            if (!model->loadModel(visitAsset(file)))
                return nullptr;
            // (rows of 12, a little apart, when a file has more copies)
            model->setPosition(-6.0f + (float)(copy % 12), 0.0f, -3.0f + 2.0f * (float)file + 0.1f * (float)(copy / 12));
            model->setScale(0.9f / (float)visitFileTable()[file].plates);
            return model;
        }

        bool add(int file, int copy){
            std::unique_ptr<Model> model = place(file, copy);
            if (!model)
                return false;
            models.push_back({std::move(model), file, copy});
            return true;
        }

        // the Model destroyed and loaded again in its place
        bool remake(size_t m){
            models[m].model.reset();
            models[m].model = place(models[m].file, models[m].copy);
            return models[m].model != nullptr;
        }

        // every Model, in an order of the visit's own
        bool load(int visit){
            std::vector<std::pair<int, int>> order;
            for (int f = 0; f < (int)visitFileTable().size(); f++)
                for (int c = 0; c < visitFileTable()[f].copies; c++)
                    order.emplace_back(f, c);
            std::rotate(order.begin(), order.begin() + (size_t)((visit * 5) % (int)order.size()), order.end());
            if (visit % 2 == 1)
                std::reverse(order.begin(), order.end());
            for (const auto& [file, copy] : order)
                if (!add(file, copy))
                    return false;
            return true;
        }

        bool settle(){
            Scene* current = &scene;
            return GpuEnvironment::runFrames([current](){ return current->getSystem<RenderSystem>()->isAllLoaded(); });
        }
    };

    // Every live mesh of `visit` against its own file: the bytes each buffer shows are its file's
    // bytes at its range (or were released), its GPU buffer is the one of that range in this
    // context, no two ranges draw one GPU buffer, and every index stays inside its own vertices
    void expectOwnSources(VisitScene& visit, const VisitFiles& files, const std::string& when){
        std::map<const void*, int> fileOf;
        for (const VisitScene::Placed& placed : visit.models)
            fileOf[placed.model->getComponent<ModelComponent>().gltfModel.get()] = placed.file;
        std::map<uint32_t, std::string> drawnFrom;
        size_t checked = 0;
        auto meshes = visit.scene.getComponentArray<MeshComponent>();
        for (int i = 0; i < (int)meshes->size(); i++){
            MeshComponent& mesh = meshes->getComponentFromIndex(i);
            if (mesh.numExternalBuffers == 0)
                continue;
            const std::string what = when + ", " + visit.scene.getEntityName(meshes->getEntity(i));
            std::map<std::string, const unsigned char*> sourceBytes;
            for (unsigned int b = 0; b < mesh.numExternalBuffers; b++){
                ExternalBuffer& buffer = mesh.eBuffers[b];
                const std::shared_ptr<const void> owner = buffer.getShareOwner().lock();
                ASSERT_TRUE(owner) << what << ": buffer '" << buffer.getName() << "' lost its model's parse";
                const auto found = fileOf.find(owner.get());
                ASSERT_NE(found, fileOf.end()) << what << ": buffer '" << buffer.getName() << "' shows the bytes of a parse no Model of the visit holds";
                const tinygltf::Model& parse = *static_cast<const tinygltf::Model*>(owner.get());
                const tinygltf::Model& source = *files.sources[(size_t)found->second];
                const int modelBuffer = buffer.getModelBuffer();
                ASSERT_TRUE(modelBuffer >= 0 && modelBuffer < (int)parse.buffers.size()) << what << ": buffer '" << buffer.getName() << "' has no range of its parse";
                const size_t offset = buffer.getModelOffset();
                // a file buffer against the file parsed apart; a converted copy against its parse
                const bool fileBuffer = modelBuffer < (int)source.buffers.size();
                const std::vector<unsigned char>& expected = fileBuffer ? source.buffers[(size_t)modelBuffer].data : parse.buffers[(size_t)modelBuffer].data;
                ASSERT_LE(offset + buffer.getSize(), expected.size()) << what << ": buffer '" << buffer.getName() << "' runs past its file's bytes";
                if (buffer.getData()){
                    EXPECT_EQ(buffer.getData(), parse.buffers[(size_t)modelBuffer].data.data() + offset)
                        << what << ": buffer '" << buffer.getName() << "' shows bytes that are not its parse's";
                    EXPECT_EQ(std::memcmp(buffer.getData(), expected.data() + offset, buffer.getSize()), 0)
                        << what << ": buffer '" << buffer.getName() << "' shows other bytes than its file's";
                }else{
                    EXPECT_TRUE(buffer.isDataReleased()) << what << ": buffer '" << buffer.getName() << "' shows no bytes";
                }
                sourceBytes[buffer.getName()] = expected.data() + offset;

                BufferRender& render = *buffer.getRender();
                EXPECT_TRUE(render.isCreated()) << what << ": buffer '" << buffer.getName() << "' has no GPU buffer";
                ASSERT_TRUE(render.shared) << what << ": buffer '" << buffer.getName() << "' does not share its file's GPU buffer";
                const GpuBufferShareKey& key = render.shared->key;
                EXPECT_TRUE(key.owner == owner.get() && key.id == buffer.getShareId() && key.size == buffer.getSize() && key.type == buffer.getType())
                    << what << ": buffer '" << buffer.getName() << "' draws the GPU buffer of another range";
                EXPECT_EQ(render.shared->context, SystemRender::getContextId()) << what << ": buffer '" << buffer.getName() << "' draws a GPU buffer of a lost context";
                EXPECT_EQ(render.backend.get().id, render.shared->buffer.get().id) << what << ": buffer '" << buffer.getName() << "' binds a handle its shared buffer is not";
                const std::string range = std::to_string(found->second) + "/" + std::to_string(modelBuffer) + "/" + std::to_string(offset) + "/" +
                                          std::to_string(buffer.getSize());
                const auto drawn = drawnFrom.emplace(render.backend.get().id, range);
                EXPECT_EQ(drawn.first->second, range) << what << ": GPU buffer " << render.backend.get().id << " is drawn for two ranges";
                checked++;
            }
            for (unsigned int s = 0; s < mesh.numSubmeshes; s++){
                const auto index = mesh.submeshes[s].attributes.find(AttributeType::INDEX);
                const auto position = mesh.submeshes[s].attributes.find(AttributeType::POSITION);
                ASSERT_TRUE(index != mesh.submeshes[s].attributes.end() && position != mesh.submeshes[s].attributes.end()) << what << ": submesh " << s;
                ASSERT_TRUE(sourceBytes.count(index->second.getBufferName())) << what << ": submesh " << s << " indexes a buffer the mesh does not have";
                const unsigned char* bytes = sourceBytes[index->second.getBufferName()] + index->second.getOffset();
                const bool wide = index->second.getDataType() == AttributeDataType::UNSIGNED_INT;
                for (unsigned int k = 0; k < index->second.getCount(); k++){
                    uint32_t value = 0;
                    if (wide){
                        std::memcpy(&value, bytes + (size_t)k * 4, 4);
                    }else{
                        uint16_t narrow = 0;
                        std::memcpy(&narrow, bytes + (size_t)k * 2, 2);
                        value = narrow;
                    }
                    if (value >= position->second.getCount()){
                        ADD_FAILURE() << what << ": submesh " << s << " index " << k << " is " << value << ", past its " << position->second.getCount() << " vertices";
                        break;
                    }
                }
            }
        }
        EXPECT_GT(checked, 0u) << when;
    }

    // a visit left: off the engine, its entities gone, the frames that let their GPU buffers go
    void leaveVisit(std::unique_ptr<VisitScene>& visit){
        if (!visit)
            return;
        Engine::removeScene(&visit->scene);
        visit.reset();
        GpuEnvironment::drawFrames(2);
    }

    // `visits` visits of the file table's scene (fresh ones, a restart beside the last one, Models
    // loaded after the release, meshes and Models made again over released bytes), each checked
    // against its files and the first visit's frame; `checkFrame` after each frame drawn
    void runVisits(const VisitFiles& files, int visits, const std::function<std::vector<uint8_t>()>& frame,
                   const std::function<void(const std::string&)>& checkFrame){
        std::vector<uint8_t> reference;
        std::unique_ptr<VisitScene> previous;
        for (int v = 0; v < visits; v++){
            const std::string when = "visit " + std::to_string(v);
            const bool restart = v % 4 == 1;
            if (!restart)
                leaveVisit(previous);
            auto visit = std::make_unique<VisitScene>();
            ASSERT_TRUE(visit->load(v)) << when;
            Engine::setScene(&visit->scene);
            if (previous){
                // the last visit still shown while this one loads and uploads
                Engine::addSceneLayer(&previous->scene);
                ASSERT_TRUE(visit->settle()) << when;
                expectOwnSources(*previous, files, when + ", the last visit beside it");
                leaveVisit(previous);
            }
            ASSERT_TRUE(visit->settle()) << when;
            expectOwnSources(*visit, files, when + ", uploaded");
            if (v == 0){
                reference = frame();
                checkFrame(when + ", uploaded");
            }else{
                EXPECT_EQ(differingPixels(reference, frame()), 0u) << when << ", uploaded";
                checkFrame(when + ", uploaded");
            }

            ModelCpuData::update(Engine::getSceneLayers(), true);
            EXPECT_EQ(ModelCpuData::getPendingCount(), 0u) << when << ": " << ModelCpuData::describeHeld();
            if (v == 0){
                EXPECT_GT(ModelCpuData::getReleasedBytes(), 0u) << "the visit released nothing";
            }

            if (v % 4 == 2){
                // Models of the files loaded after the release, over copies already shown
                for (int f = 0; f < (int)visitFileTable().size(); f++)
                    ASSERT_TRUE(visit->add(f, 0)) << when;
                ASSERT_TRUE(visit->settle()) << when;
            }else if (v % 4 == 3){
                // every mesh made again over the released bytes, and every third Model re-made
                auto meshes = visit->scene.getComponentArray<MeshComponent>();
                for (int i = 0; i < (int)meshes->size(); i++)
                    meshes->getComponentFromIndex(i).needReload = true;
                for (size_t m = 0; m < visit->models.size(); m += 3)
                    ASSERT_TRUE(visit->remake(m)) << when;
                ASSERT_TRUE(visit->settle()) << when;
            }
            expectOwnSources(*visit, files, when + ", released");
            EXPECT_EQ(differingPixels(reference, frame()), 0u) << when << ", released";
            checkFrame(when + ", released");
            previous = std::move(visit);
        }
        leaveVisit(previous);
    }

}

// R11: the file's bytes are gone, the image is the same, and neither a reload of the mesh nor a
// frame reads the file again
TEST_F(ModelCpuDataGpu, ReleasesTheFilesBytesAfterUploadAndKeepsDrawing){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    Model model(&scene);
    ASSERT_TRUE(loadHeld(model));
    ASSERT_TRUE(settle());
    const std::vector<uint8_t> before = frame();
    // (raw: a reference of the test's own would count as something still holding the parse)
    const tinygltf::Model* parse = model.getComponent<ModelComponent>().gltfModel.get();
    ASSERT_TRUE(parse);
    const uint64_t held = fileBytes(*parse);
    EXPECT_GT(held, 12000u);
    EXPECT_EQ(ModelCpuData::getPendingCount(), 1u);

    release();
    EXPECT_EQ(ModelCpuData::getPendingCount(), 0u) << ModelCpuData::describeHeld();
    EXPECT_EQ(fileBytes(*parse), 0u) << "the parse's vectors hold no memory";
    EXPECT_GE(ModelCpuData::getReleasedBytes(), held / 2);
    const std::vector<MeshComponent*> meshes = meshesOf(parse);
    ASSERT_FALSE(meshes.empty());
    for (MeshComponent* mesh : meshes)
        for (unsigned int b = 0; b < mesh->numExternalBuffers; b++)
            if (parse->buffers[(size_t)mesh->eBuffers[b].getModelBuffer()].name != MeshSystem::kSyntheticBufferName){
                EXPECT_TRUE(mesh->eBuffers[b].isDataReleased() && !mesh->eBuffers[b].getData());
            }

    EXPECT_EQ(differingPixels(before, frame()), 0u);

    // a reload (a material or a view change) binds the same GPU buffers
    for (MeshComponent* mesh : meshes)
        mesh->needReload = true;
    ASSERT_TRUE(settle());
    EXPECT_EQ(differingPixels(before, frame()), 0u);
    EXPECT_EQ(fileBytes(*parse), 0u) << "a reload read the file again: " << ModelCpuData::describeLastRead();
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// R11: each reader the analysis could not see gets the bytes back, once, and they stay
TEST_F(ModelCpuDataGpu, AReaderGetsTheBytesBackAndTheyStay){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    Model model(&scene);
    ASSERT_TRUE(loadHeld(model));
    ASSERT_TRUE(settle());
    // (raw: a reference of the test's own would count as something still holding the parse)
    const tinygltf::Model* parse = model.getComponent<ModelComponent>().gltfModel.get();
    const std::vector<MeshComponent*> meshes = meshesOf(parse);
    ASSERT_FALSE(meshes.empty());
    const size_t indices = triangleIndices(*meshes[0]);
    EXPECT_GT(indices, 0u);
    release();
    ASSERT_EQ(fileBytes(*parse), 0u);

    // Mesh Collider, navigation bake: MeshTriangles
    EXPECT_EQ(triangleIndices(*meshes[0]), indices);
    EXPECT_GT(fileBytes(*parse), 0u);
    EXPECT_EQ(ModelCpuData::getReleasedBytes(), 0u);
    // picking and raycasts on another mesh of the file
    ASSERT_GE(meshes.size(), 2u);
    PickGeometryLayout layout;
    EXPECT_TRUE(picking::resolveSources(*meshes[1], layout));
    for (unsigned int b = 0; b < meshes[1]->numExternalBuffers; b++)
        EXPECT_FALSE(meshes[1]->eBuffers[b].isDataReleased());
    // never released again
    ModelCpuData::update({&scene}, true);
    EXPECT_GT(fileBytes(*parse), 0u);
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// R11: a later load of the file reads it again, and draws the same
TEST_F(ModelCpuDataGpu, ALaterLoadOfTheFileDraws){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    Model model(&scene);
    ASSERT_TRUE(loadHeld(model));
    ASSERT_TRUE(settle());
    const std::vector<uint8_t> before = frame();
    // (raw: a reference of the test's own would count as something still holding the parse)
    const tinygltf::Model* parse = model.getComponent<ModelComponent>().gltfModel.get();
    release();
    ASSERT_EQ(fileBytes(*parse), 0u);

    Model second(&scene);
    ASSERT_TRUE(second.loadModel(kAsset));
    second.setVisible(false);
    ASSERT_TRUE(settle());
    EXPECT_GT(fileBytes(*parse), 0u);
    EXPECT_EQ(differingPixels(before, frame()), 0u);

    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// R11: the GPU buffers gone with nothing else holding them (a lost context): the file is read again
TEST_F(ModelCpuDataGpu, ALostGpuBufferReadsTheFileAgain){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    Model model(&scene);
    ASSERT_TRUE(loadHeld(model));
    ASSERT_TRUE(settle());
    const std::vector<uint8_t> before = frame();
    // (raw: a reference of the test's own would count as something still holding the parse)
    const tinygltf::Model* parse = model.getComponent<ModelComponent>().gltfModel.get();
    release();
    ASSERT_EQ(fileBytes(*parse), 0u);
    for (MeshComponent* mesh : meshesOf(parse)){
        for (unsigned int b = 0; b < mesh->numExternalBuffers; b++)
            mesh->eBuffers[b].getRender()->destroyBuffer();
        mesh->needReload = true;
    }
    ASSERT_TRUE(settle());
    EXPECT_GT(fileBytes(*parse), 0u);
    EXPECT_EQ(differingPixels(before, frame()), 0u);
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// R11: with a reader (keepCpuData) nothing goes, and the readers read
TEST_F(ModelCpuDataGpu, KeepCpuDataKeepsTheBytesForEachReader){
    JASPER_REQUIRE_GPU();
    keepCpuData = true;
    Model model(&scene);
    ASSERT_TRUE(model.loadModel(kAsset));
    ASSERT_TRUE(settle());
    // (raw: a reference of the test's own would count as something still holding the parse)
    const tinygltf::Model* parse = model.getComponent<ModelComponent>().gltfModel.get();
    const uint64_t held = fileBytes(*parse);
    EXPECT_EQ(ModelCpuData::getPendingCount(), 0u);
    ModelCpuData::update({&scene}, true);
    EXPECT_EQ(fileBytes(*parse), held);
    const std::vector<MeshComponent*> meshes = meshesOf(parse);
    ASSERT_FALSE(meshes.empty());
    // Mesh Collider and navigation bake
    EXPECT_GT(triangleIndices(*meshes[0]), 0u);
    // picking
    PickGeometryLayout layout;
    EXPECT_TRUE(picking::resolveSources(*meshes[0], layout));
    // a particle mesh shape
    particles::ParticleMeshData shape;
    std::string error;
    EXPECT_TRUE(particles::ParticleMeshes::model(kAsset, 0, shape, &error)) << error;
    // runtime levels read the mesh's bytes
    MeshLodSource source;
    EXPECT_TRUE(RenderSystem::readSubmeshLodSource(*meshes[0], 0, source));
    EXPECT_FALSE(source.positions.empty());
    EXPECT_EQ(fileBytes(*parse), held);
}

// R11: a particle mesh shape reads the file itself, released or not
TEST_F(ModelCpuDataGpu, AParticleMeshShapeReadsTheFileAfterARelease){
    JASPER_REQUIRE_GPU();
    Model model(&scene);
    ASSERT_TRUE(loadHeld(model));
    ASSERT_TRUE(settle());
    // (raw: a reference of the test's own would count as something still holding the parse)
    const tinygltf::Model* parse = model.getComponent<ModelComponent>().gltfModel.get();
    release();
    ASSERT_EQ(fileBytes(*parse), 0u);
    particles::ParticleMeshData shape;
    std::string error;
    EXPECT_TRUE(particles::ParticleMeshes::model(kAsset, 0, shape, &error)) << error;
    EXPECT_EQ(fileBytes(*parse), 0u);
}

// R11: the editor always keeps them, whatever the index says
TEST_F(ModelCpuDataGpu, TheEditorNeverReleases){
    JASPER_REQUIRE_GPU();
    auto parse = std::make_shared<tinygltf::Model>();
    EditorLikeSystem editor;
    System* previous = SystemTestAccess::swap(&editor);
    ModelCpuData::markReleasable(parse, kAsset, "editor-key");
    SystemTestAccess::swap(previous);
    EXPECT_EQ(ModelCpuData::getPendingCount(), 0u);
}

// #347 (R171): visit after visit of a scene of shared models whose bytes a game releases, each
// mesh shows its own file's bytes through its own GPU buffer, and draws the first visit's frame:
// visits that start after the last one left, one loaded while the last is still shown (a restart),
// Models loaded and re-made after the release, and meshes made again over released bytes
TEST_F(ModelCpuDataGpu, EveryVisitOfSharedModelsDrawsItsOwnBytes){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    visitFileTable() = kCircuitFiles;
    VisitFiles files;
    ASSERT_TRUE(files.write());
    Engine::removeScene(&scene);
    const size_t buffersBefore = MeshBufferPool::getBufferCount();

    runVisits(files, 8, [this](){ return frame(); }, [](const std::string&){});
    EXPECT_EQ(MeshBufferPool::getBufferCount(), buffersBefore) << "a GPU buffer of a visit outlived it";
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// #347: the port's road piece shared by 186 entities is one automatic-instancing draw (S55): the
// same visits with 200 Models of one released file, drawn as instances of its own buffers, give
// what the same Models give drawn one by one
TEST_F(ModelCpuDataGpu, ManyInstancesOfAReleasedModelDrawTheirOwnBytes){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    visitFileTable() = kInstancedFiles;
    VisitFiles files;
    ASSERT_TRUE(files.write());
    Engine::removeScene(&scene);
    const size_t buffersBefore = MeshBufferPool::getBufferCount();

    // the frame drawn one by one, on bytes nothing released
    std::vector<uint8_t> unbatched;
    {
        Engine::setGpuInstancingEnabled(false);
        auto visit = std::make_unique<VisitScene>();
        ASSERT_TRUE(visit->load(0));
        Engine::setScene(&visit->scene);
        ASSERT_TRUE(visit->settle());
        unbatched = frame();
        leaveVisit(visit);
        Engine::setGpuInstancingEnabled(true);
        ModelCpuData::clear();
    }

    runVisits(files, 4, [this](){ return frame(); }, [&](const std::string& when){
        const SokolDrawBatch::FrameStats& stats = SokolDrawBatch::getLastFrameStats();
        EXPECT_GE(stats.batchedInstances, 200u) << when << ": the copies were not instanced";
        // (instanced and single draws may round an edge pixel apart)
        Framebuffer& target = GpuEnvironment::target();
        std::vector<uint8_t> rgba;
        readTexture(target.getRender().getColorTexture(), (int)target.getWidth(), (int)target.getHeight(), rgba);
        EXPECT_LT(differingPixels(unbatched, rgba), rgba.size() / 4 / 200) << when << ": the instances do not draw what the single draws draw";
    });
    EXPECT_EQ(MeshBufferPool::getBufferCount(), buffersBefore) << "a GPU buffer of a visit outlived it";
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
    visitFileTable() = kCircuitFiles;
}

namespace ModelCpuDataViewLoss {

    // Android drops the EGL context in the background (HOME, then back): the platform's calls
    void loseTheView(){
        Engine::systemViewDestroyed();
        Engine::systemViewLoaded();
        Engine::systemViewChanged();
    }

    // no mesh of `scene` holds a shared GPU buffer of a lost render context (its handle names
    // nothing, or another buffer, in the current one)
    void expectNoLostContextBuffers(Scene& scene, const std::string& when){
        auto meshes = scene.getComponentArray<MeshComponent>();
        size_t lost = 0;
        for (int i = 0; i < (int)meshes->size(); i++){
            MeshComponent& mesh = meshes->getComponentFromIndex(i);
            for (unsigned int b = 0; b < mesh.numExternalBuffers; b++){
                const BufferRender& render = *mesh.eBuffers[b].getRender();
                if (render.shared && render.shared->context != SystemRender::getContextId())
                    lost++;
            }
        }
        EXPECT_EQ(lost, 0u) << when << ": mesh buffers still bound to a GPU buffer of the lost context";
    }

}

// #900: a visit whose models' CPU copies were released, the view lost and back with no load in
// between: every mesh reads its file again (once per file, whatever the Models sharing it), and
// draws its own bytes through one GPU buffer per range again; a second loss in a row too
TEST_F(ModelCpuDataGpu, ReleasedModelsDrawAgainAfterAViewLoss){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    visitFileTable() = kCircuitFiles;
    VisitFiles files;
    ASSERT_TRUE(files.write());
    Engine::removeScene(&scene);

    auto shown = std::make_unique<VisitScene>();
    ASSERT_TRUE(shown->load(0));
    Engine::setScene(&shown->scene);
    ASSERT_TRUE(shown->settle());
    const std::vector<uint8_t> reference = frame();
    ModelCpuData::update(Engine::getSceneLayers(), true);
    ASSERT_GT(ModelCpuData::getReleasedBytes(), 0u);
    const size_t gpuBuffers = MeshBufferPool::getBufferCount();
    const size_t reads = ModelCpuData::getRereadCount();

    ModelCpuDataViewLoss::loseTheView();
    ModelCpuDataViewLoss::expectNoLostContextBuffers(shown->scene, "as the view comes back");
    ASSERT_TRUE(shown->settle()) << log.describeErrors();
    expectOwnSources(*shown, files, "after the view loss");
    EXPECT_EQ(differingPixels(reference, frame()), 0u) << "after the view loss";
    EXPECT_EQ(ModelCpuData::getRereadCount() - reads, (size_t)kCircuitFiles.size()) << "each file read again once";
    EXPECT_EQ(MeshBufferPool::getBufferCount(), gpuBuffers) << "one GPU buffer per range, shared by every Model of the file";

    ModelCpuDataViewLoss::loseTheView();
    ASSERT_TRUE(shown->settle()) << log.describeErrors();
    expectOwnSources(*shown, files, "after a second view loss");
    EXPECT_EQ(differingPixels(reference, frame()), 0u) << "after a second view loss";
    EXPECT_EQ(MeshBufferPool::getBufferCount(), gpuBuffers);

    leaveVisit(shown);
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// #900: Models made after the view came back, over parses still released, and a visit loading as
// the view goes
TEST_F(ModelCpuDataGpu, ModelsMadeAroundAViewLossDrawTheirOwnBytes){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    visitFileTable() = kCircuitFiles;
    VisitFiles files;
    ASSERT_TRUE(files.write());
    Engine::removeScene(&scene);

    auto shown = std::make_unique<VisitScene>();
    ASSERT_TRUE(shown->load(0));
    Engine::setScene(&shown->scene);
    ASSERT_TRUE(shown->settle());
    const std::vector<uint8_t> reference = frame();
    ModelCpuData::update(Engine::getSceneLayers(), true);
    ASSERT_GT(ModelCpuData::getReleasedBytes(), 0u);

    // made before any frame of the new view, over copies already shown
    ModelCpuDataViewLoss::loseTheView();
    for (int f = 0; f < (int)visitFileTable().size(); f++)
        ASSERT_TRUE(shown->add(f, 0));
    ASSERT_TRUE(shown->settle()) << log.describeErrors();
    expectOwnSources(*shown, files, "Models made after the view loss");
    EXPECT_EQ(differingPixels(reference, frame()), 0u) << "Models made after the view loss";

    // the next visit loads, and the view goes before it uploaded
    ModelCpuData::update(Engine::getSceneLayers(), true);
    auto next = std::make_unique<VisitScene>();
    ASSERT_TRUE(next->load(1));
    Engine::setScene(&next->scene);
    leaveVisit(shown);
    ModelCpuDataViewLoss::loseTheView();
    ASSERT_TRUE(next->settle()) << log.describeErrors();
    expectOwnSources(*next, files, "a visit loaded across the view loss");
    EXPECT_EQ(differingPixels(reference, frame()), 0u) << "a visit loaded across the view loss";

    leaveVisit(next);
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// #900: a released model's file gone when the view comes back: said once, its meshes not drawn and
// not tried every frame, the other files' drawn; loaded again once the file is back
TEST_F(ModelCpuDataGpu, AFileGoneAfterAViewLossIsSaidOnceAndLoadsAgainLater){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    visitFileTable() = kCircuitFiles;
    VisitFiles files;
    ASSERT_TRUE(files.write());
    Engine::removeScene(&scene);

    auto shown = std::make_unique<VisitScene>();
    ASSERT_TRUE(shown->load(0));
    Engine::setScene(&shown->scene);
    ASSERT_TRUE(shown->settle());
    const std::vector<uint8_t> reference = frame();
    ModelCpuData::update(Engine::getSceneLayers(), true);
    ASSERT_GT(ModelCpuData::getReleasedBytes(), 0u);

    const std::string turn = files.paths[1];
    std::string bytes;
    {
        std::ifstream in(turn, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    ASSERT_FALSE(bytes.empty());
    std::remove(turn.c_str());

    ModelCpuDataViewLoss::loseTheView();
    ASSERT_TRUE(shown->settle()) << "a mesh whose file is gone keeps the scene loading";
    const size_t said = log.errors().size();
    EXPECT_GT(said, 0u);
    for (const TestSystem::LogEntry& entry : log.errors())
        EXPECT_NE(entry.message.find("visit_turn"), std::string::npos) << entry.message;
    GpuEnvironment::drawFrames(20);
    EXPECT_EQ(log.errors().size(), said) << "said again every frame:\n" << log.describeErrors();
    EXPECT_GT(differingPixels(reference, frame()), 0u) << "the turn pieces are not drawn";

    // the file back and its Models loaded again (a scene entered again)
    std::ofstream(turn, std::ios::binary) << bytes;
    ModelPool::invalidate(MeshSystem::getModelFilenameKey(visitAsset(1)));
    for (size_t m = 0; m < shown->models.size(); m++){
        if (shown->models[m].file == 1){
            ASSERT_TRUE(shown->remake(m));
        }
    }
    ASSERT_TRUE(shown->settle());
    EXPECT_EQ(differingPixels(reference, frame()), 0u) << "loaded again";
    EXPECT_EQ(log.errors().size(), said);
    leaveVisit(shown);
}

// #900 opt-in measurement (--gtest_also_run_disabled_tests): what a view loss costs 2000 Models of
// one file to draw again, with the CPU copies kept and released ([bench] lines)
TEST_F(ModelCpuDataGpu, DISABLED_ViewLossRestoreCost){
    JASPER_REQUIRE_GPU();
    for (bool release : {false, true}){
        visitFileTable() = {{"straight", 1, 16, 2000}};
        VisitFiles files;
        ASSERT_TRUE(files.write());
        Engine::removeScene(&scene);
        auto shown = std::make_unique<VisitScene>();
        auto start = std::chrono::steady_clock::now();
        ASSERT_TRUE(shown->load(0));
        Engine::setScene(&shown->scene);
        ASSERT_TRUE(shown->settle());
        const double loadMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        if (release)
            ModelCpuData::update(Engine::getSceneLayers(), true);
        const size_t reads = ModelCpuData::getRereadCount();
        start = std::chrono::steady_clock::now();
        ModelCpuDataViewLoss::loseTheView();
        ASSERT_TRUE(shown->settle());
        const double restoreMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::printf("[bench] 2000 Models of one file, copies %s: first load %.0f ms, view loss to drawn %.0f ms (%.3f ms a Model), "
                    "%zu shared GPU buffers, %zu file(s) read again\n", release ? "released" : "kept", loadMs, restoreMs, restoreMs / 2000.0,
                    MeshBufferPool::getBufferCount(), ModelCpuData::getRereadCount() - reads);
        leaveVisit(shown);
        ModelCpuData::clear();
    }
    visitFileTable() = kCircuitFiles;
}

// #900, #347: a scene off the engine when the view goes (a script or a transition keeps it), and
// added back after: with the CPU copies kept and released, it holds no GPU object of the lost
// context and draws its own bytes
class ModelCpuDataDetachedGpu : public ModelCpuDataGpu, public ::testing::WithParamInterface<bool> {};

TEST_P(ModelCpuDataDetachedGpu, ASceneOffTheEngineAcrossAViewLossDrawsItsOwnBytes){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    const bool keep = GetParam();
    visitFileTable() = kCircuitFiles;
    VisitFiles files;
    files.keepCpuData = keep;
    ASSERT_TRUE(files.write());
    Engine::removeScene(&scene);

    auto kept = std::make_unique<VisitScene>();
    ASSERT_TRUE(kept->load(1));
    Engine::setScene(&kept->scene);
    ASSERT_TRUE(kept->settle());
    const std::vector<uint8_t> reference = frame();
    ModelCpuData::update(Engine::getSceneLayers(), true);
    if (keep){
        EXPECT_EQ(ModelCpuData::getReleasedBytes(), 0u);
    }else{
        ASSERT_GT(ModelCpuData::getReleasedBytes(), 0u);
    }
    // off the engine, alive; another scene shown
    Engine::removeScene(&kept->scene);
    VisitScene other;
    Engine::setScene(&other.scene);
    GpuEnvironment::drawFrames(2);

    ModelCpuDataViewLoss::loseTheView();
    GpuEnvironment::drawFrames(2);
    Engine::removeScene(&other.scene);
    Engine::setScene(&kept->scene);
    ASSERT_TRUE(kept->settle()) << log.describeErrors();
    ModelCpuDataViewLoss::expectNoLostContextBuffers(kept->scene, "added back after the view loss");
    expectOwnSources(*kept, files, keep ? "copies kept, added back" : "copies released, added back");
    EXPECT_EQ(differingPixels(reference, frame()), 0u) << (keep ? "copies kept" : "copies released");
    leaveVisit(kept);
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

INSTANTIATE_TEST_SUITE_P(CpuCopies, ModelCpuDataDetachedGpu, ::testing::Values(true, false),
                         [](const ::testing::TestParamInfo<bool>& info){ return info.param ? std::string("Kept") : std::string("Released"); });

// #347 lead (2): a scene of released models kept off the screen across a view loss (Android drops
// the EGL context) draws its own bytes, not a handle of the lost context that names another
// buffer in the new one
TEST_F(ModelCpuDataGpu, AVisitKeptOffTheScreenDrawsItsOwnBytesAfterAViewLoss){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    visitFileTable() = kCircuitFiles;
    VisitFiles files;
    ASSERT_TRUE(files.write());
    Engine::removeScene(&scene);

    auto shown = std::make_unique<VisitScene>();
    ASSERT_TRUE(shown->load(0));
    Engine::setScene(&shown->scene);
    ASSERT_TRUE(shown->settle());
    const std::vector<uint8_t> reference = frame();
    ModelCpuData::update(Engine::getSceneLayers(), true);

    auto kept = std::make_unique<VisitScene>();
    ASSERT_TRUE(kept->load(1));
    Engine::setScene(&kept->scene);
    ASSERT_TRUE(kept->settle());
    ModelCpuData::update(Engine::getSceneLayers(), true);
    Engine::setScene(&shown->scene);
    ASSERT_TRUE(shown->settle());

    Engine::systemViewDestroyed();
    Engine::systemViewLoaded();
    Engine::systemViewChanged();
    ASSERT_TRUE(shown->settle());
    expectOwnSources(*shown, files, "the shown visit after the view loss");
    EXPECT_EQ(differingPixels(reference, frame()), 0u) << "the shown visit after the view loss";

    Engine::setScene(&kept->scene);
    ASSERT_TRUE(kept->settle());
    expectOwnSources(*kept, files, "the kept visit after the view loss");
    EXPECT_EQ(differingPixels(reference, frame()), 0u) << "the kept visit after the view loss";

    leaveVisit(kept);
    leaveVisit(shown);
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
}

// A glTF image's pooled pixels go once its GPU texture is made (TextureDataPool's generator makes
// them again from the model). A view loss drops the GPU texture and the pooled entry: the Texture
// made again after it needs the generator, or the plates draw white. The meshes' CPU copies are
// kept, so only the image's way back is under test
TEST_F(ModelCpuDataGpu, AModelsImageDrawsAgainAfterAViewLoss){
    JASPER_REQUIRE_GPU();
    LogCapture log;
    visitFileTable() = {{"painted", 2, 16, 6, true}};
    VisitFiles files;
    files.keepCpuData = true;
    ASSERT_TRUE(files.write());
    Engine::removeScene(&scene);

    auto shown = std::make_unique<VisitScene>();
    ASSERT_TRUE(shown->load(0));
    Engine::setScene(&shown->scene);
    ASSERT_TRUE(shown->settle());
    const std::vector<uint8_t> reference = frame();

    ModelCpuDataViewLoss::loseTheView();
    ASSERT_TRUE(shown->settle()) << log.describeErrors();
    EXPECT_EQ(differingPixels(reference, frame()), 0u) << "the model's image after the view loss";

    leaveVisit(shown);
    EXPECT_TRUE(log.errors().empty()) << log.describeErrors();
    visitFileTable() = kCircuitFiles;
}

// AC7: a golden of the cook at Medium, which its source's image matches within the golden's limits
TEST_F(ModelCpuDataGpu, MediumCookDrawsWhatItsSourceDraws){
    JASPER_REQUIRE_GPU();
    Model cooked(&scene);
    ASSERT_TRUE(cooked.loadModel(s41Fixture("cooked_medium.glb")));
    ASSERT_TRUE(settle());
    GpuEnvironment::drawFrames(2);
    EXPECT_GOLDEN("model_cook_medium");
    cooked.setVisible(false);

    Model source(&scene);
    ASSERT_TRUE(source.loadModel(s41Fixture("source.glb")));
    ASSERT_TRUE(settle());
    GpuEnvironment::drawFrames(2);
    if (!std::getenv("JASPER_TEST_UPDATE_GOLDEN")){
        EXPECT_GOLDEN("model_cook_medium");
    }
}

}  // namespace ModelCpuDataGpuTest_cpp
