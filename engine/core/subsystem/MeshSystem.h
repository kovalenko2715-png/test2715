// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef MESHSYSTEM_H
#define MESHSYSTEM_H

#include "SubSystem.h"


#include "ecs/ComponentFwd.h"
#include "math/Ray.h"
#include "math/Rect.h"
#include "texture/Material.h"
#include "texture/MaterialPbr.h"
#include "texture/Texture.h"
#include "texture/TexturePack.h"
#include "subsystem/GltfNormalize.h"

#include "jobs/JobSystem.h"

#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include "io/watch/FileIdentity.h"
#include "math/Rect.h"
#include "texture/Material.h"
#include "texture/MaterialPbr.h"
#include "texture/Texture.h"
#include "util/OutOfLineValue.h"

namespace tinygltf {
    struct Accessor;
    struct Image;
    struct Material;
    class Model;
    class TinyGLTF;
}

namespace jasperengine{

    struct InstanceData;
    struct ModelSkinBinding;
    struct SpriteSheetData;
    struct SpriteSlicedMesh;
    struct SpriteFrame;
    struct SpriteFrameGeometryInput;
    struct ObjModelData;
    struct Submesh;
    struct TerrainFoliageLayer;
    class EntityRegistry;

    class JASPERENGINE_API MeshSystem : public SubSystem {

    private:
        struct AsyncModelLoadResult;
        typedef std::unordered_map<std::string, jobs::Task<std::shared_ptr<AsyncModelLoadResult>>> async_model_loads_t;

        static std::mutex& getAsyncModelMutex();
        static async_model_loads_t& getPendingModelLoads();

        // the project Pixels Per Unit the sprites and tilemaps that take it were built with (S41)
        int builtPixelsPerUnit = 1;

        // Files that already failed to load, so createOrUpdateModel stops retrying them.
        std::set<std::string> failedModelLoads;
        // Removed Parts (#1061): what a load said about a model's list, said once (by model file and text)
        std::set<std::string> removedPartsLogged;

        static void decodeGLTFImage(tinygltf::Image& image, size_t index, int maxDimension);
        static void decodeGLTFImagesParallel(tinygltf::Model& model, int maxDimension);
        static std::shared_ptr<std::array<TextureData,6>> buildGLTFTextureFaces(tinygltf::Model& model, int textureIndex);

        bool createSprite(SpriteComponent& sprite, MeshComponent& mesh, CameraComponent& camera);
        // the sprite as grid x grid cells while a lattice deforms it (spec lattice §6.4)
        void createSpriteGrid(SpriteComponent& sprite, MeshComponent& mesh, unsigned int texWidth, unsigned int texHeight,
                              Vector2 pivotPos, int grid);
        // createSpriteGrid with the quad's corners given (x0, y0 the first vertex): sheet frames
        // draw their trimmed quad (S44 R49) through it
        // (keepIndices: the buffer holds this grid's indices already, a frame change of S45 R26)
        void buildSpriteGrid(SpriteComponent& sprite, MeshComponent& mesh, unsigned int texWidth, unsigned int texHeight,
                             float x0, float y0, float x1, float y1, int grid, bool keepIndices = false);
        // a sheet sprite (S44 R48-R49): the frame's page, texture rect and trimmed quad, rebuilt
        // only when the frame's geometry differs from the one built
        bool updateSheetSprite(SpriteComponent& sprite, MeshComponent& mesh, SpriteSkinComponent* skin = nullptr);
        // S94 F49: a frame's skin as a skinned mesh (bone ids and weights per vertex); false when
        // the frame cannot be drawn so (no page size)
        void buildSpriteSkinned(SpriteComponent& sprite, MeshComponent& mesh, SpriteSkinComponent& skin, const SpriteFrame& frame,
                                const SpriteFrameGeometryInput& input);
        // the 9-slice of a bordered sheet frame (S45 R6, the Sliced draw mode)
        void buildSpriteSliced(SpriteComponent& sprite, MeshComponent& mesh, const SpriteSlicedMesh& sliced);
        // a legacy sprite whose texture an atlas in use packs (S45 R8): its inline rect drawn from
        // the page; false when it draws from its own texture
        bool updateInlineAtlas(SpriteComponent& sprite, MeshComponent& mesh);
        bool createMeshPolygon(MeshPolygonComponent& polygon, MeshComponent& mesh);
        bool createTilemap(TilemapComponent& tilemap, MeshComponent& mesh);

        void changeFlipY(bool& flipY, CameraComponent& camera, MeshComponent& mesh);
        static Rect normalizeTileRect(Rect tileRect, unsigned int texWidth, unsigned int texHeight);

        // Mesh aux
        std::vector<float> getCylinderSideNormals(float baseRadius, float topRadius, float height, float slices);
        std::vector<float> buildUnitCircleVertices(float slices);

        // Model
        static std::string readFileToString(const char* filename);
        static bool fileExists(const std::string &abs_filename, void *);
        static bool readWholeFile(std::vector<unsigned char> *out, std::string *err, const std::string &filepath, void *);
        static bool getFileSizeInBytes(size_t *filesize_out, std::string *err, const std::string &filepath, void *userdata);
        // The file read (its images decoded), with no scene; null, logged, when it cannot be read
        static std::shared_ptr<tinygltf::Model> parseGLTFModel(const std::string& filename);
        static std::shared_ptr<ObjModelData> parseOBJModel(const std::string& filename);
        // GltfNormalize::run on a parse; false with the error in `err` when the model cannot be used
        static bool normalizeGLTF(tinygltf::Model& model, const std::string& filename, std::string* err);
        static std::string getAsyncModelLoadScenePrefix(const Scene* scene);
        static std::string getAsyncModelLoadKey(const Scene* scene, const std::string& filename);
        std::string getAsyncModelLoadKey(const std::string& filename) const;
        static std::shared_ptr<AsyncModelLoadResult> pollOrStartAsyncModelLoad(const Scene* scene, const std::string& filename, bool obj);
        static void cancelAsyncModelLoadByKey(const std::string& key);
        // A finished load of this scene that nobody took for UNCLAIMED_LOAD_FRAMES updates in a
        // row (its GameObject names another file now, or found the parse in ModelPool): dropped,
        // its build closed. A waiting GameObject or editor command takes a result on the frame
        // it is ready, so only abandoned ones get that old.
        void collectUnclaimedAsyncModelLoads();
        static constexpr int UNCLAIMED_LOAD_FRAMES = 60;
        std::unordered_map<std::string, int> unclaimedLoadFrames;
        bool isAsyncModelLoadPending(const std::string& filename) const;
        static bool isAsyncModelLoadPending(const Scene* scene, const std::string& filename);
        static bool isModelPreloading(const std::string& filename);
        // parses the model file from `bytes`, its main file as the asset reader read it
        static std::shared_ptr<AsyncModelLoadResult> loadModelFileOnWorker(const std::string& filename, bool obj, uint64_t buildId, std::vector<uint8_t>& bytes);
        template<typename T>
        static bool isValidGLTFIndex(int index, const std::vector<T>& values) {
            return index >= 0 && static_cast<size_t>(index) < values.size();
        }
        static void applyDefaultObjMaterial(Submesh& submesh);
        std::vector<std::pair<MeshComponent*, unsigned int>> getSubmeshRuns(Entity entity, const ModelComponent& model) const;
        void addSubmeshAttribute(Submesh& submesh, const std::string& bufferName, AttributeType attribute, unsigned int elements, AttributeDataType dataType, size_t size, size_t offset, bool normalized);
        // false as well when the view has no buffer to add
        bool loadGLTFBuffer(int bufferViewIndex, MeshComponent& mesh, ModelComponent& model, const int stride, std::vector<std::string>& loadedBuffers);
        int convertGLTFByteIndicesToShort(const tinygltf::Accessor& indexAccessor, ModelComponent& model);
        int materializeGLTFSparseAccessor(tinygltf::Accessor& accessor, ModelComponent& model);
        // morphs: (target accessor, weight) displacements added before the transform
        int bakeGLTFTransformedAttribute(const tinygltf::Accessor& accessor, const Matrix4& matrix, const Matrix3& normalMatrix, bool isNormal, ModelComponent& model,
                                         const std::vector<std::pair<int, float>>& morphs = {});
        int bakeGLTFTransformedTangent(const tinygltf::Accessor& accessor, const Matrix3& tangentMatrix, ModelComponent& model);
        // The bake helpers need float positions, normals and tangents, and no morph targets
        // unless the load bakes them too (a placed copy)
        bool canBakeGLTFMesh(const ModelComponent& model, int meshIndex, std::string* reason = nullptr, bool bakesMorphs = false) const;
        bool loadGLTFModel(Entity entity, const std::string& filename, bool asyncLoad, bool skipEntities, bool changeRootTransform,
                           bool bakeSceneRoot, bool placedCopy);
        int convertGLTFColorToVec4(const tinygltf::Accessor& accessor, ModelComponent& model);
        bool loadGLTFTexture(int textureIndex, ModelComponent& model, Texture& texture, const std::string& textureName);
        // glTF material extensions (MeshSystemGltfPbr.cpp): the KHR_materials_* lobes into
        // Material::pbr and emissiveStrength, KHR_materials_unlit as the library Unlit shader
        // (vertexColor: the primitive has COLOR_0). False only when a texture cannot be made.
        bool loadGLTFMaterialExtensions(const tinygltf::Material& gltfMaterial, ModelComponent& model, Material& material, bool vertexColor);
        // a lobe's map from its glTF textures: one as it is, two (or one in another channel
        // than the lobe's layout puts it) packed into the layout on a job
        struct GltfLobeMap{
            int first = -1;
            int second = -1;
            int firstTexCoord = 0;
            int secondTexCoord = 0;
            const TexturePack::Layout* layout = nullptr; // null: a lobe with one texture
            const char* name = "";
        };
        bool loadGLTFLobeMap(ModelComponent& model, const GltfLobeMap& lobeMap, Texture& map, int& texCoord);
        std::string getBufferName(int bufferViewIndex, ModelComponent& model);
        Matrix4 getGLTFNodeMatrix(int nodeIndex, ModelComponent& model);
        Matrix4 getGLTFMeshGlobalMatrix(int nodeIndex, ModelComponent& model, std::map<int, int>& nodesParent);
        Matrix4 getGLTFInverseBindMatrix(const ModelComponent& model, int skinIndex, size_t jointIndex);
        // `removed`: the nodes it makes no GameObject for (Removed Parts), by glTF index; empty: none
        bool buildGLTFNodeHierarchy(Entity entity, ModelComponent& model, const std::map<int, int>& nodesParent,
                                    int collapsedRoot, const std::vector<bool>& removed = std::vector<bool>());
        // The nodes of `model.removedParts` this load leaves out (empty: none), with what it says once
        std::vector<bool> loadRemovedParts(Entity entity, const ModelComponent& model, const std::string& filename,
                                           bool useChildEntities, bool skipEntities);
        void logRemovedPartsOnce(const std::string& filename, const std::string& text);
        // Children left without a node stay in the scene, dropped from the mapping
        void remapMeshNodesByName(ModelComponent& model, const std::vector<int>& meshNodes);
        // A reload keeping a scene's GameObjects pairs its node and bone ones with the file's nodes
        // by name, so a re-export that reorders the nodes keeps every joint on its bone; a node
        // change the saved GameObjects cannot cover is logged as an error
        void remapNodesByName(ModelComponent& model);
        // The same reload gives the saved bones the file's joint slot, inverse bind and bind pose;
        // a bone still at its saved bind pose moves to the file's
        void refreshBoneBinds(ModelComponent& model);
        void buildGLTFSkinBindings(Entity entity, ModelComponent& model);
        void restoreWear(ModelComponent& model);
        void buildWearFollow(Entity entity, ModelComponent& model);
        void markSkinDirty(const ModelSkinBinding& binding);
        Entity generateSketetalStructure(Entity entity, ModelComponent& model, int nodeIndex, int skinIndex);
        TextureFilter convertFilter(int filter, TextureFilter unset);
        TextureWrap convertWrap(int wrap);

        // Terrain
        size_t getTerrainGridArraySize(int rootGridSize, int levels);
        void getTerrainHeightRangeArea(TerrainComponent& terrain, float x, float z, float w, float h, float& minHeight, float& maxHeight);
        void createPlaneNodeSubmesh(unsigned int submeshIndex, MeshComponent& mesh, int width, int height, int widthSegments, int heightSegments);
        void resetTerrainToUnbuilt(TerrainComponent& terrain, MeshComponent& mesh);
        bool createTerrain(TerrainComponent& terrain, MeshComponent& mesh);
        void createTerrainNode(TerrainComponent& terrain, float x, float y, float size, int lodDepth);
        // T1 R23 (MeshSystemTerrainEdit.cpp): true when the node's range was computed again
        bool refitTerrainNode(TerrainComponent& terrain, size_t nodeIndex, int rectX, int rectY, int rectW, int rectH, int mapWidth, int mapHeight);
        void updateTerrainAutoRanges(TerrainComponent& terrain);


    public:
        // Wear on Skeleton (anim::matchWear): applies or removes each model's Root Bone Source; update
        // runs it every frame (public: the tests drive it)
        void updateWear();

        // Sprite:playTag (S44 R38): the tag's frames at the sheet's durations, at the tag's speed; a
        // step longer than the tag goes round whole loops (or ends it) at once
        static void stepSpriteTag(SpriteComponent& sprite, double dt);
        // starts the sheet's tag `name` on the sprite; false (one error listing the sheet's tags)
        // when the sheet has none of that name
        static bool startSpriteTag(SpriteComponent& sprite, const SpriteSheetData& sheet, const std::string& name, float speed);
        MeshSystem(Scene* scene);
        virtual ~MeshSystem();

        // Frames are authored in pixels, textureRect is in UV space
        static void setSpriteFrameRect(MeshComponent& mesh, SpriteComponent& sprite, Rect frameRect);
        // A legacy sprite's texture rect and texture as it saves them: its source's while it draws
        // from an atlas page (S45 R8), else the mesh's
        static Rect spriteSourceRect(const SpriteComponent& sprite, const MeshComponent& mesh);
        static std::string spriteSourceTexture(const SpriteComponent& sprite, const MeshComponent& mesh);
        // the source texture's size (unchanged when the sprite draws from its own texture)
        static void spriteSourceSize(const SpriteComponent& sprite, const MeshComponent& mesh, float& width, float& height);
        // the inline frame whose rect a legacy sprite shows, whoever set it (setFrame, a clip, a
        // sprite animation): the first of equal rects; -1 when the rect is none of its frames
        static int shownInlineFrame(const SpriteComponent& sprite, const MeshComponent& mesh);
        // #1006: the size a sprite draws at in pixels, built or not: width and height, an axis at 0
        // its native size (the frame shown of its sheet, else of its texture, the file's header
        // read when the texture is not loaded yet); 0 on an axis with nothing to measure
        static Vector2 spriteDrawnPixels(const SpriteComponent& sprite, const MeshComponent* mesh);
        // the same in world units, as the quad (its Size, else the pixels over its Pixels Per Unit)
        static Vector2 spriteDrawnWorldSize(const SpriteComponent& sprite, const MeshComponent* mesh);
        // the quad's local bounds around its pivot in world units, unflipped; false with nothing drawn
        static bool spriteLocalBounds(const SpriteComponent& sprite, const MeshComponent* mesh, Vector2& minOut, Vector2& maxOut);
        // the same three for a GameObject's Sprite and its mesh (callers need no component header);
        // (0, 0) and false without a Sprite
        static Vector2 spriteDrawnPixels(EntityRegistry* registry, Entity entity);
        static Vector2 spriteDrawnWorldSize(EntityRegistry* registry, Entity entity);
        static bool spriteLocalBounds(EntityRegistry* registry, Entity entity, Vector2& minOut, Vector2& maxOut);
        // What a Terrain needs of its height and blend maps, whatever a file said: a save and the
        // generated code hold them too (the editor applies them on load and before a save)
        static void applyTerrainMapSettings(TerrainComponent& terrain);
        // The vertex count RenderSystem::loadMesh gives a submesh from the mesh's buffers (its index
        // count when indexed, else the mesh's vertices): a save and the generated code hold it, so
        // they do not depend on whether a frame loaded the mesh. Without a buffer, the submesh's own.
        static unsigned int loadedVertexCount(const MeshComponent& mesh, const Submesh& submesh);

        // What each generator makes of its mesh before filling the geometry: the submesh
        // settings and the vertex attributes. The editor reads the shader variants of a
        // generated mesh off them, without generating it.
        static void prepareSpriteMesh(MeshComponent& mesh);
        // a Sprite Skin's mesh (S94 F49): the sprite's layout plus bone ids and weights
        static void prepareSkinnedSpriteMesh(MeshComponent& mesh);
        // a Tilemap Layer's quad (S50): positions (0, 0)..(1, 1), UV (qx, 1 - qy), the instances'
        // matrices place it
        static void prepareTileLayerMesh(MeshComponent& mesh);
        // S52: a sprite's pixel-art batching inputs (MeshComponent::batchAttributes) its shader
        // (the scene's default when the mesh names none) reads, and their neutral values after the
        // geometry the builders made. The export's shader list takes the same (ShaderVariantCollector)
        static uint8_t spriteBatchAttributes(const MeshComponent& mesh, bool pixelSnap, const std::string& sceneMeshShader);
        static void fillSpriteBatchAttributes(MeshComponent& mesh);
        // How many joints the skinned vertices name: their largest bone id plus one (0 without
        // skinned vertices). A palette shorter than that is read past its end
        static size_t skinJointCount(MeshComponent& mesh);
        static void prepareMeshPolygonMesh(MeshComponent& mesh);
        // a Decal Projector's Mesh: one submesh of triangles, positions, UVs, normals, colours
        static void prepareDecalMesh(MeshComponent& mesh);
        static void prepareTilemapMesh(MeshComponent& mesh);
        // Both terrain submeshes (full and half resolution) draw with this layout
        static void prepareTerrainMesh(MeshComponent& mesh);
        // A texture rect other than the whole texture turns on the texture rect path (update())
        static bool usesTextureRect(const Submesh& submesh);
        // Puts the fields a model load must keep (Submesh::overrideFields) on a loaded submesh
        static void applySubmeshOverride(const Submesh& saved, Submesh& submesh);
        // The SubmeshOverrideFlags of the material fields that differ between the two: what a
        // runtime material write (Mesh::setMaterial) must flag for a model load to keep it
        static uint64_t changedMaterialFields(const Material& from, const Material& to);
        // The edited lobes over the ones a load made: all of them (one override bit), but a map
        // that is still the file's keeps the loaded texture, which knows how to make its pixels
        // (a map packed from two of the file's images, TexturePack)
        static void restorePbrExtensions(const MaterialPbrExtensions& saved, OutOfLineValue<MaterialPbrExtensions>& loaded);
        // true when a frame of another size needs the sprite rebuilt for its texture scale factor
        static bool changesSpriteInset(const SpriteComponent& sprite, const Rect& oldRect, const Rect& newRect);
        // true when a legacy sprite with a native axis (#549: width or height 0) shows a frame of
        // another size (a normalized rect)
        static bool changesSpriteAutoSize(const SpriteComponent& sprite, const MeshComponent& mesh, const Rect& newRect);
        // The handedness (tangent w) of the flat 2D meshes (sprite, sprite grid, MeshPolygon,
        // Tilemap: N = +Z, T = +X along u): the bitangent cross(N, T) * w points up the image,
        // where v shrinks, so normal maps read OpenGL style (green up), as Lit. v shrinks toward
        // +y exactly when flipY is on (world cameras): +1 then, -1 without flipY (UI cameras)
        static float flatTangentHandedness(bool flipY);
        // Flip X (S94 F29): a sprite quad's x span and u span mirrored about its pivot, and the
        // tangent of its quads (flipped: along -X, the handedness turned with it)
        static void flipSpriteX(const SpriteComponent& sprite, float& x0, float& x1, float& u0, float& u1);
        static Vector4 spriteTangent(const SpriteComponent& sprite);

        bool setFoliagePreviewEntity(Entity entity);
        bool hasPendingFoliageUpdates() const;

        // Foliage ownership, for editor shader collection and selection.
        std::vector<Entity> getFoliageEntities(Entity terrainEntity) const;
        // The instances one detail layer (foliageLayers[layer]) holds now, over its resident cells (MCP readback)
        size_t getFoliageInstanceCount(Entity terrainEntity, size_t layer) const;
        // why the layer draws nothing (a map without CPU-readable pixels), or empty
        std::string getFoliageError(Entity terrainEntity, size_t layer) const;
        Entity getFoliageOwner(Entity foliageEntity) const;
        // Loads again what foliage draws from a model file that changed on disk
        void reloadFoliageMesh(const std::string& filename);
        // Retries the failed loads of a file that appeared or changed on disk
        void retryFailedModelLoads(const std::string& filename);
        // Reads the mesh's .mesh asset (MeshComponent::meshAsset) into its geometry now, as update
        // does when the path changes; false (logged) when the file cannot be read
        bool loadMeshAsset(MeshComponent& mesh);
        // The meshes of this scene showing the .mesh at `path` read it again on the next update
        void invalidateMeshAsset(const std::string& path);

        void createPlane(MeshComponent& mesh, float width=1, float depth=1, unsigned int tiles=1);
        // createPlane split into segments x segments quads (1..255), for a surface the vertex
        // stage displaces (library:water's WAVES); no vertex colour
        void createGrid(MeshComponent& mesh, float width=1, float depth=1, unsigned int segments=64, unsigned int tiles=1);
        void createWall(MeshComponent& mesh, float width=1, float height=1, unsigned int tiles=1);
        void createBox(MeshComponent& mesh, float width=1, float height=1, float depth=1, unsigned int tiles=1);
        void createSphere(MeshComponent& mesh, float radius=1, unsigned int slices=36, unsigned int stacks=18);
        void createCylinder(MeshComponent& mesh, float baseRadius=1, float topRadius=1, float height=2, unsigned int slices=36, unsigned int stacks=18);
        void createCapsule(MeshComponent& mesh, float baseRadius=1, float topRadius=1, float height=2, unsigned int slices=36, unsigned int stacks=18);
        void createTorus(MeshComponent& mesh, float radius=1, float ringRadius=0.5, unsigned int sides=36, unsigned int rings=16);
        // S105 R16: a mesh one of the create* above made (as a scene keeps it: its buffers, not its
        // shape) made again with or without its lightmap UV set, as contributeBakedLighting says.
        // The shape is read back from the geometry; false (nothing changed) when no primitive
        // gives that geometry. The editor calls it when the flag changes.
        bool rebuildPrimitiveLightmap(MeshComponent& mesh);
        // Unity's Mesh.vertices / normals / uv / colors / triangles: one triangle submesh from
        // per-vertex arrays. normals: smooth (area weighted) from the triangles when empty; uvs
        // (0, 0) and colours white when empty; indices: 0-based, three a triangle, the vertices in
        // order when empty (32-bit past 65536 vertices). dynamic: the GPU buffers are rewritten in
        // place while the vertex and index counts stay (geometry rebuilt every frame). False, with
        // `error` naming the fix, when the arrays do not fit together (the mesh is left as it was).
        // #332 Material.load: a copy of the material of a .material asset ("assets/" optional) as a
        // mesh of the running scenes uses it (cooked scenes carry each submesh's material with
        // its asset path); false when no mesh of them links that asset. A linear walk of the meshes
        static bool findLinkedMaterial(const std::string& path, Material& out);
        // #978: a linked .material (incoming.name set) on a renderer whose picture is its
        // component's (a Sprite, a Tilemap, a tilemap layer) leaves the renderer its own base colour
        // texture, as Unity feeds a SpriteRenderer's sprite per renderer: one material serves
        // sprites of different textures and atlas frames. A renderer without a texture of its own
        // (no image, and not a sheet sprite) takes the file's. Every other field, and any other renderer, takes the file's values
        static void keepRendererTexture(EntityRegistry* registry, Entity entity, const Material& current, Material& incoming);
        // the renderers keepRendererTexture serves: a Sprite, a Tilemap or a tilemap layer
        static bool drawsComponentTexture(EntityRegistry* registry, Entity entity);
        // reserveVertices, reserveIndices (dynamic only): room kept in the buffers, so a later call
        // that fits is written in place (Mesh::setGeometry)
        bool createMesh(MeshComponent& mesh, const std::vector<Vector3>& positions, const std::vector<Vector3>& normals,
                        const std::vector<Vector2>& uvs, const std::vector<Vector4>& colors, const std::vector<uint32_t>& indices,
                        bool dynamic, std::string& error, unsigned int reserveVertices = 0, unsigned int reserveIndices = 0);
        bool canMergeStaticModel(const ModelComponent& model, std::string* reason = nullptr) const;
        bool canEditModelHierarchy(const ModelComponent& model, std::string* reason = nullptr) const;
        // Whether a part or local group can move without breaking the model's animation.
        bool canEditModelPart(const ModelComponent& model, Entity part, std::string* reason = nullptr) const;
        // Where the file puts each node (by glTF index): its parent's entity, or the model on the flat path
        std::map<int, Entity> getModelNodeDefaultParents(Entity modelEntity, const ModelComponent& model) const;
        // The glTF node name, empty when the file has none or the model is not loaded
        static std::string getModelNodeName(const ModelComponent& model, int nodeIdx);
        // Collapse Single Root (spec S94 F51): the scene's one root node an FBX import marks (the
        // scene's extras) as the model's own GameObject: its transform is the model entity's, its
        // children hang from the model entity. -1 without the marker, or when the node cannot be
        // the model's (not the scene's only root, or a joint of a skin).
        static constexpr const char* GLTF_COLLAPSED_ROOT_KEY = "jasperengineModelRoot";
        static int getCollapsedRootNode(const tinygltf::Model& gltf);
        // Removed Parts (#1061, ModelComponent::removedParts): which nodes a list leaves out, from
        // the nodes' names, children and the collapsed root (-1: none). An entry is a node's path
        // relative to the model root (anim::modelNodePaths), else a node name the file has once; it
        // leaves out its node and every node under it. `nodes` is by glTF index; `unmatched` the
        // entries no node matched (kept: a later file may have them); `matched` each entry's node or -1
        struct RemovedParts {
            std::vector<bool> nodes;
            std::vector<int> matched;
            std::vector<std::string> unmatched;
            bool any() const {
                for (bool node : nodes) if (node) return true;
                return false;
            }
        };
        static RemovedParts resolveRemovedParts(const std::vector<std::string>& names, const std::vector<std::vector<int>>& children,
                                                int collapsedRoot, const std::vector<std::string>& parts);
        static RemovedParts resolveRemovedParts(const tinygltf::Model& gltf, const std::vector<std::string>& parts);
        // Why `removed` (resolveRemovedParts' nodes of `gltf`) cannot be left out of `model`, with what
        // to do instead; empty when it can. `clipEntities`: the model's own clip GameObjects exist
        // (their tracks point at the nodes' GameObjects). A load leaves the list out when it gets one.
        static std::string removedPartsRefusal(const tinygltf::Model& gltf, const ModelComponent& model,
                                               const std::vector<bool>& removed, bool clipEntities);
        // The path the list names node `nodeIdx` of `gltf` by (anim::modelNodePaths); empty when out of range
        static std::string getModelNodePath(const tinygltf::Model& gltf, int nodeIdx);
        // Keep Only This Part: the entries that leave out every node but `nodeIdx`, the nodes above it
        // (they hold it) and the nodes under it; the highest node of each branch left out, in file order
        static std::vector<std::string> removedPartsKeepingOnly(const tinygltf::Model& gltf, int nodeIdx);
        // The one rule of a model's root values (spec S94 F51), for a new model and for a placed one
        // whose import collapsed its root: each of the GameObject's position, rotation and scale
        // still at its default (zero, identity, one) takes the root's value; one the scene set keeps
        // its own (a Unity instance stores only what it overrides). Returns the fields taken.
        // release is its reverse, for a root that becomes a GameObject of its own again: a field
        // holding the root's value goes back to its default. Returns the fields given back.
        static constexpr uint8_t ROOT_POSITION = 1;
        static constexpr uint8_t ROOT_ROTATION = 2;
        static constexpr uint8_t ROOT_SCALE = 4;
        static uint8_t takeRootTransform(Transform& transform, const Matrix4& root);
        static uint8_t releaseRootTransform(Transform& transform, const Matrix4& root);
        // What the rule does, or did, to a placed GameObject's Transform, without changing it: the
        // fields it takes (collapsing) or gives back, counting a field that already holds the root's
        // value as moved. False without a Transform.
        static bool previewRootTransform(Scene* scene, Entity entity, const Matrix4& root, bool collapsing, uint8_t& moved);
        // The local Transform a load gives the GameObject of node `nodeIdx` of `gltf`: in the node
        // hierarchy its node's own values, as a flat part its node's whole matrix under the model
        // (a skinned node and a collapsed root stay at identity: the skeleton or the model places them)
        Matrix4 getModelPartRest(const std::shared_ptr<tinygltf::Model>& gltf, int nodeIdx, bool nodeHierarchy);
        // The same rule for a part a reimport keeps (the editor's ModelLoadCmd): each of its
        // position, rotation and scale still at the old file's value takes the new file's; one the
        // scene set keeps its own. Returns the fields taken (ROOT_POSITION...).
        static uint8_t takePartTransform(Transform& part, const Matrix4& oldRest, const Matrix4& newRest);
        // The fields of a part's Transform that hold `rest`'s values (ROOT_POSITION...)
        static uint8_t restFields(const Transform& part, const Matrix4& rest);
        // What a model's submesh was built from (Submesh::sourcePrimitive): the primitive of its
        // node's mesh, or an OBJ's .mtl material, its material's name, and an FBX import's material
        // slot (-1 without). The loads list them last first (submesh i of n is primitive n-1-i; an
        // OBJ follows its .mtl newmtl order reversed, not its usemtl order, #569): the scenes'
        // per-submesh values depend on that order, so it stays, and this says which submesh is
        // which. False for a mesh no model load built or a model whose file is not loaded.
        struct SubmeshSource {
            int node = -1;
            int primitive = -1;
            std::string material;
            int fbxSlot = -1;
        };
        bool getSubmeshSource(Entity meshEntity, unsigned int submesh, SubmeshSource& out) const;
        bool hasCustomMeshParenting(Entity modelEntity, const ModelComponent& model) const;

        // Canonical form of a model path: the same file spelled in different ways maps to one key.
        static std::string getModelFilenameKey(const std::string& filename);
        // The key that starts the ids of the textures a model makes, which scenes store: a file
        // in the assets directory by its path there, never this machine's absolute path
        static std::string getModelTextureKey(const std::string& filename);
        // A model texture id ("<model key>|...") as getModelTextureKey keys it now. Scenes saved
        // before ids were relative carry the model's absolute path: inside assetsRoot it becomes
        // relative; from a project since moved, the longest tail of it that names a file in
        // assetsRoot. Any other id is returned unchanged.
        static std::string migrateModelTextureId(const std::string& id, const std::string& assetsRoot);
        // The file a reader loads for a model (S53 R12, every parse site asks here): its cooked
        // .glb when there is one (CookedModels: the export's index, the editor's cook cache),
        // else an FBX's imported .glb, else the file itself. A cooked .glb keeps the source's
        // image URIs: they resolve against the source's directory.
        static std::string getImportedModelPath(const std::string& filename);
        // The .glb an FBX is imported into: in the editor's import cache (System::getImportPath),
        // next to the FBX in an exported game (<name>.fbx.glb)
        static std::string getFbxImportPath(const std::string& filename);
        // Parses a model file through getImportedModelPath (a cooked .glb or an FBX's import is
        // read instead, with texture and buffer URIs still relative to the source): every glTF
        // parse site goes through it
        static bool readGLTFFile(tinygltf::TinyGLTF& loader, tinygltf::Model* model, std::string* err, std::string* warn, const std::string& filename);
        // readGLTFFile, then normalizeGLTF: the model as core glTF
        static bool loadGLTFFile(tinygltf::TinyGLTF& loader, tinygltf::Model* model, std::string* err, std::string* warn, const std::string& filename);

        // Submesh edits (Submesh::overrideFields) carried across a load, keyed by the ordinal of
        // the primitive that built each one. The loaders do this themselves; it is public for the
        // editor, which destroys the generated mesh entities before reloading.
        typedef std::map<unsigned int, Submesh> SubmeshOverrides;
        SubmeshOverrides collectSubmeshOverrides(Entity entity, const ModelComponent& model) const;
        void applySubmeshOverrides(const SubmeshOverrides& overrides, Entity entity, const ModelComponent& model) const;

        // bakeSceneRoot: the entity does not carry the file's scene root transform (a foliage
        // chunk), so a lone mesh node bakes its whole global transform into the vertices
        bool loadGLTF(Entity entity, const std::string filename, bool asyncLoad=false, bool skipEntities=false, bool changeRootTransform=true, bool bakeSceneRoot=false);
        bool loadOBJ(Entity entity, const std::string filename, bool asyncLoad=false);
        // A copy a system places and draws instanced (a foliage or spline chunk; the editor's
        // shader variant collector probes one the same way): an .obj, or a glTF/FBX with its node
        // transforms baked and no skeleton, at rest as static geometry (no skin, the blend shapes'
        // default weights baked), since instancing with blend shapes needs more vertex inputs than
        // a GPU has. asyncLoad: on the Background path, false while it loads (foliage prototypes,
        // T5 R6; isAsyncModelLoadPending says which)
        bool loadPlacedModel(Entity entity, const std::string& path, bool asyncLoad = false);

        // A game's loading thread (Engine::startAsyncThread) owns a scene the frames do not run, and
        // loads into it what the main thread does: the whole entity tree. A running scene is the main
        // thread's: this thread only reads the file, into ModelPool, and `commit` makes the tree on the
        // main thread in a coming frame (MainThreadQueue; not if the scene or entity is gone by then).
        // False when the file cannot be read.
        bool isLoadOnMainThread() const;
        bool prepareLoadOnMainThread(Entity entity, const std::string& filename, std::function<void()> commit);

        // Parses a model file into ModelPool without a scene, for SceneManager::preloadScene().
        // False while it loads; data then holds the model, or stays empty when it failed.
        static bool preloadModel(const std::string& filename, std::shared_ptr<void>& data);
        static void cancelPreloadModel(const std::string& filename);
        // Drops a preloaded model and its images from the pools, unless a scene uses them
        static void releasePreloadedModel(const std::string& filename);
        // Drops the cached parse and images of a file that changed on disk, even while in use
        // (and the file's sub-clips in AnimationClipPool), for a reload of the entities using it
        // that follows (their images are gone from the pools)
        static void invalidateModelFile(const std::string& filename);
        // Drops only the cached parse and the file's sub-clips: they are built again from the file
        // (animation clips spec 9.R13) while the entities that use it, not reloaded, keep showing
        // their images. A later invalidateModelFile still drops those images.
        static void invalidateModelParse(const std::string& filename);

        // the name of the buffers a load appends to a pooled parse (converted, baked copies): not
        // the file's, so they stay when the file's bytes are released (ModelCpuData)
        static constexpr const char* kSyntheticBufferName = "JasperEngineSynthetic";

        // Loads of a pooled tinygltf::Model take turns under this mutex: loadGLTF appends
        // synthetic buffers to it, so a reader of the shared model (the sub-clip builder) holds it too
        static std::recursive_mutex& getPooledGLTFMutex();
        // Parses a glTF/GLB/FBX (its import) into `model` without decoding images and without
        // ModelPool, on any thread
        static bool parseGLTFFile(const std::string& filename, tinygltf::Model& model, std::string* err);

        // Animation clips spec 9.R3: a model on or under an entity with an Animation Player loads in
        // the node-hierarchy layout (one entity per glTF node: the paths sub-clips address), and so
        // does a model with Preserve Hierarchy (S94 F44)
        bool isNodeHierarchyForced(Entity entity) const;
        // The model is forced into the node-hierarchy layout but loaded in another one: reloading
        // its file (the editor's ModelLoadCmd) rebuilds it
        bool needsNodeHierarchyReload(Entity entity) const;
        // A loaded model in the legacy layout (no node hierarchy) that the node-hierarchy layout
        // would change: not an OBJ, not a merged static model (those animate only at the root).
        // needsNodeHierarchyReload without the player condition; the editor's one rule for it.
        static bool isLegacyLayout(const ModelComponent& model);
        // A loaded model in the legacy layout whose entity stands in for the glTF scene root (a
        // lone mesh, or a skin without the node hierarchy): true with that node's global matrix.
        // The node hierarchy gives the root node an entity of its own, so a switch takes it off
        // the model entity (local * inverse(sceneRoot)) to keep everything where it was.
        bool getLegacyRootTransform(Entity entity, Matrix4& sceneRoot);

        // Caps the resolution glTF images are decoded to on the CALLING thread (0 = full resolution).
        // Used by the thumbnail worker so previews don't decode/upload full-size 4K maps.
        static void setImageDecodeMaxDimension(int dimension);
        // What a load on the calling thread adds to the ids of a model's embedded images: ""
        // at full resolution, "|max<N>" for a load capped by setImageDecodeMaxDimension (a
        // thumbnail's preview). The preview's pixels are another image than the scene's: under
        // the scene's ids it shared (and freed) the scene's pooled pixels and took over the
        // generator that makes them again, bound to the preview's model (BF15).
        static std::string getImageKeySuffix();

        // tests: JASPER_MESH_LOAD_HOLD_FILE=<path> holds the first load (RenderSystem::loadMesh)
        // of the meshes of a scene that loaded a model in the background, while that file exists:
        // what else loads the same model meanwhile (a Project window thumbnail) comes first
        static bool isMeshLoadHeld(const Scene* scene);

        void createInstancedMesh(Entity entity);
        // an EXT_mesh_gpu_instancing node's copies as the entity's instances (S53 R3)
        void applyGLTFInstances(Entity entity, const std::vector<GltfInstance>& instances);
        void removeInstancedMesh(Entity entity);
        bool hasInstancedMesh(Entity entity) const;

        void clearBoneMapping(ModelComponent& model);
        void clearAnimationMapping(ModelComponent& model);
        void clearMeshNodeMapping(ModelComponent& model);
        void destroyModel(ModelComponent& model);

        void resetModelToBindPose(Entity entity, ModelComponent& model);

        bool raycastTerrainSurface(const Ray& ray, TerrainComponent& terrain, Transform& transform, Vector3& worldPoint, bool ignoreHoles = false);
        // T1 R23, DC10: a height edit refits the node ranges over the rectangle and their ancestors
        // instead of rebuilding the tree, and the surface revision follows (MeshSystemTerrainEdit.cpp)
        void refitTerrainNodes(TerrainComponent& terrain, int rectX, int rectY, int rectW, int rectH);
        // What the terrain's edit state holds for this frame; nowSeconds is any steady clock
        void flushTerrainEdit(TerrainComponent& terrain, double nowSeconds);
        // Height and normal in terrain-local space, the surface the foliage scatter uses
        // (static and read-only: particle collisions call it from the job system's workers)
        static void sampleTerrainSurface(TerrainComponent& terrain, float localX, float localZ, float& height, Vector3& normal);

        // Heightmap lookups as the terrain vertex shader does them (so collider, ray casts,
        // height queries and brushes meet the rendered surface): linear filtering with texel
        // centres at (i + 0.5) / size, clamped to the edge texels.
        // Texel coordinate of a terrain-local position along one axis of a size-texel map
        static float terrainTexelCoord(float local, float terrainSize, int size);
        // Normalized [0,1] height of the R channel (8 or 16-bit) at a texel coordinate
        static float sampleTerrainHeightTexels(const unsigned char* pixels, int width, int height, int channels, int bytesPerChannel, float texelX, float texelY);
        // Normalized [0,1] height at a terrain-local position; 0 without pixels
        static float sampleTerrainHeight(const unsigned char* pixels, int width, int height, int channels, int bytesPerChannel, float terrainSize, float localX, float localZ);

        // The part entities of a model whose geometry is on child entities (one per glTF mesh
        // node, ModelComponent::meshNodesMapping) that exist and have a mesh, in node-index
        // order; empty for any other entity (a model on its own mesh too)
        std::vector<Entity> getModelParts(Entity model) const;

        bool hasPendingAsyncModelLoads() const;
        // Test hook: each asynchronous parse of a model file waits this long first, so a load is still
        // running when a test acts (0, the default: none)
        static void setModelLoadDelayForTest(int milliseconds);
        // The editor's answer for an FBX model about to load: true while its import is queued or
        // converting, so the load waits (no error) until retryFailedModelLoads runs it. None in a
        // game, where the check costs nothing.
        static void setModelImportGate(std::function<bool(const std::string& filename)> gate);
        static bool isModelImportPending(const std::string& filename);
        // The editor's answer for any model about to load: true while the cook it draws from changes
        // its geometry (Scale Factor, lossy compression) and has not landed, so the model does not
        // load its source at another size (#1138). Asked every frame while true (the model stays
        // loading); none in a game.
        static void setModelCookGate(std::function<bool(const std::string& filename)> gate);
        static bool isModelCookPending(const std::string& filename);
        void cancelAsyncModelLoads();
        static void cancelAllAsyncModelLoads();
        bool isAsyncModelLoadPending(Entity entity, const std::string& filename) const;
        void cancelAsyncModelLoad(Entity entity, const std::string& filename);

        bool createOrUpdateSprite(SpriteComponent& sprite, MeshComponent& mesh, SpriteSkinComponent* skin = nullptr);
        bool createOrUpdateTerrain(TerrainComponent& terrain, MeshComponent& mesh, Transform& transform);
        bool createOrUpdateMeshPolygon(MeshPolygonComponent& polygon, MeshComponent& mesh);
        // Decal Projectors (docs/specs/decal-projector.md; MeshSystemDecal.cpp): each one's Mesh
        // built again when it or a surface in its box changed; nothing at all without one
        void updateDecalProjectors();
        bool createOrUpdateDecalProjector(Entity entity, DecalProjectorComponent& projector, MeshComponent& mesh);
        bool createOrUpdateTilemap(TilemapComponent& tilemap, MeshComponent& mesh);
        bool createOrUpdateModel(Entity entity, ModelComponent& model, MeshComponent& mesh);

        // Hot reload of a model file (S05 R11). parseModelForReload reads and parses it again
        // on any thread (throws with the parser's error); on the main thread,
        // modelHierarchyMatches says whether its nodes (names and parents) are the loaded
        // ones, and adoptModelReload puts the parse and its textures in the pools. Then every
        // MeshSystem's reloadModelFile rebuilds the meshes, skins, morphs and animations of
        // the ModelComponents using the file on their existing GameObjects (transforms, added
        // components and submesh overrides are kept).
        struct ModelReload;
        static std::shared_ptr<ModelReload> parseModelForReload(const std::string& filename);
        static bool modelHierarchyMatches(const ModelReload& reload, std::string& why);
        static void adoptModelReload(const std::shared_ptr<ModelReload>& reload);
        // The components of `filename` load again (true: there was one)
        bool reloadModelFile(const std::string& filename);
        // The same, after the GameObjects the load generated are destroyed: a hierarchy that
        // changed is created again from the file (what was edited on those GameObjects goes)
        bool rebuildModelFile(const std::string& filename);

        void calculateMeshAABB(MeshComponent& mesh);
        void calculateSpriteAABB(MeshComponent& mesh);

        void load() override;
        void draw() override;
        void destroy() override;
        void update(double dt) override;

        void onComponentAdded(Entity entity, ComponentId componentId) override;
        void onComponentRemoved(Entity entity, ComponentId componentId) override;
    };

}

#endif //MESHSYSTEM_H
