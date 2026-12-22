// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// S94 P2 (draw order and materials, docs/specs/S94-rendering-anim-gaps.md) on the GPU:
//   RenderBlendGpu: Blend Mode Custom's factors reach the pipeline (F9, AC9: Dst Color, Src
//     Color is a 2x multiply of the target);
//   RenderQueueGpu: a mesh whose submeshes differ in sort priority draws each priority in its
//     place (F6, AC6: an opaque hull at priority 1 with depth write off draws after an opaque
//     plane drawn later at priority 0, which erased it before); a Render On Top mesh draws over
//     the world and still hides itself (#379);
//   MaterialPropertyBlockGpu: Property Overrides win over the material (F7, AC7) for a library
//     shader's parameter and texture and the built-in Lit's colour, a submesh's over the Mesh's;
//   RenderShadowGpu: a project shader's own depth program (@depth, <name>_depth.*) clips its
//     shadow (F10, AC10);
//   ShaderVariantGpu: @require vertexnormals feeds a_normal without the v_normal varying
//     (F13, AC13), @require vertexuv1 a_texcoord1 without v_uv1 (#382);
//   TextureReadyGpu: Texture::isReady (Lua Texture.ready) is true once the GPU texture exists
//     (F12, AC12);
//   ExtraPassGpu: a material's extra pass takes the Mesh's shader uniforms and the material's
//     global bindings (#374), and its TRANSPARENT order draws it in the transparent queue (#375);
//   ShaderVariantGpu.MeshColourReachesTheShadersMainColour: Mesh.color writes a shader's main
//     colour @property (#358); LibraryShaderMainTextureTakesTheBaseColourTexture: an unset main
//     @texture draws the material's base colour texture (#47); ToonAlphaClipAndNormalMap:
//     library:toon's ALPHA_CLIP and NORMAL_MAP (#98); LitTilingAndOffset: the built-in Lit's
//     Tiling and Offset (#592).
//   DrawOrderGpu: exactly coplanar surfaces show the same one whatever the order their GPU
//     objects were made in (#1001: the opaque sort keyed them by address), equal materials the
//     later one, and the order follows a material changed at run time.
// Pixels are read where a world point lands (glcore and Vulkan alike).

#include "Engine.h"
#include "Scene.h"
#include "component/CameraComponent.h"
#include "component/MeshComponent.h"
#include "object/Camera.h"
#include "object/Light.h"
#include "object/Mesh.h"
#include "object/Model.h"
#include "object/Primitive.h"
#include "pool/TextureDataPool.h"
#include "pool/TexturePool.h"
#include "render/SystemRender.h"
#include "shader/ShaderGlobals.h"
#include "shader/ShaderManifest.h"
#include "shader/ShaderVariantCompiler.h"
#include "subsystem/RenderSystem.h"
#include "texture/CookedTextures.h"
#include "texture/Ktx2.h"
#include "texture/Texture.h"

#include "GpuEnvironment.h"
#include "LogCapture.h"
#include "Readback.h"
#include "TempDir.h"
#include "TextureLoadTestAccess.h"
#include "support/AsyncReceipts.h"

#include <gtest/gtest.h>

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace DrawMaterialsGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    struct DrawPixel { int r = 0, g = 0, b = 0; };

    class DrawMaterialsScene : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};

        void SetUp() override{
            scene.setBackgroundColor(0.0f, 0.0f, 0.0f, 1.0f);
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            camera.setPosition(0.0f, 4.0f, 0.01f);
            camera.setTarget(0.0f, 0.0f, 0.0f);
            camera.activate();
            Engine::setScene(&scene);
        }

        void TearDown() override{
            Engine::removeScene(&scene);
            ShaderManifests::setForkReader(nullptr);
            ShaderManifests::clearForks();
        }

        bool settle(){
            Scene* current = &scene;
            return GpuEnvironment::runFrames([current](){ return current->getSystem<RenderSystem>()->isAllLoaded(); });
        }

        // the mean colour of a 5 x 5 block where a world point is drawn (0..255)
        DrawPixel at(const Vector3& world){
            Framebuffer& target = GpuEnvironment::target();
            const int width = (int)target.getWidth();
            const int height = (int)target.getHeight();
            std::vector<uint8_t> rgba;
            EXPECT_TRUE(readTexture(target.getRender().getColorTexture(), width, height, rgba));
            const CameraComponent& view = scene.getComponent<CameraComponent>(scene.getCamera());
            const Vector4 clip = view.viewProjectionMatrix * Vector4(world.x, world.y, world.z, 1.0f);
            const int cx = (int)std::lround((clip.x / clip.w * 0.5f + 0.5f) * (float)width);
            const int cy = (int)std::lround((0.5f - clip.y / clip.w * 0.5f) * (float)height);
            DrawPixel sum;
            int count = 0;
            for (int y = cy - 2; y <= cy + 2; y++){
                for (int x = cx - 2; x <= cx + 2; x++){
                    if (x < 0 || y < 0 || x >= width || y >= height || rgba.size() < ((size_t)y * width + x + 1) * 4)
                        continue;
                    const size_t i = ((size_t)y * width + x) * 4;
                    sum.r += rgba[i];
                    sum.g += rgba[i + 1];
                    sum.b += rgba[i + 2];
                    count++;
                }
            }
            if (count > 0){
                sum.r /= count;
                sum.g /= count;
                sum.b /= count;
            }
            return sum;
        }

        // a solid RGBA texture of its own id (TextureData points at the pixels: they live on)
        static Texture solidTexture(const std::string& id, uint8_t r, uint8_t g, uint8_t b){
            static std::map<std::string, std::vector<uint8_t>> kept;
            std::vector<uint8_t>& pixels = kept[id];
            pixels.clear();
            for (int i = 0; i < 4; i++){
                pixels.push_back(r);
                pixels.push_back(g);
                pixels.push_back(b);
                pixels.push_back(255);
            }
            Texture texture;
            texture.setData(id, TextureData(2, 2, (unsigned int)pixels.size(), ColorFormat::RGBA, 4, pixels.data()));
            return texture;
        }
    };

    // Two horizontal quads in one mesh, each its own submesh (offsets into one index buffer):
    // submesh 0 of half size `inner` at height y0, submesh 1 of half size `outer` at y1
    void makeTwoQuadMesh(MeshComponent& mesh, float inner, float y0, float outer, float y1){
        mesh.buffer.clear();
        mesh.buffer.addAttribute(AttributeType::POSITION, 3);
        mesh.buffer.addAttribute(AttributeType::TEXCOORD1, 2);
        mesh.buffer.addAttribute(AttributeType::NORMAL, 3);
        Attribute* position = mesh.buffer.getAttribute(AttributeType::POSITION);
        Attribute* uv = mesh.buffer.getAttribute(AttributeType::TEXCOORD1);
        Attribute* normal = mesh.buffer.getAttribute(AttributeType::NORMAL);
        for (const auto& [half, y] : {std::pair<float, float>{inner, y0}, std::pair<float, float>{outer, y1}}){
            mesh.buffer.addVector3(position, Vector3(-half, y, -half));
            mesh.buffer.addVector3(position, Vector3(-half, y, half));
            mesh.buffer.addVector3(position, Vector3(half, y, half));
            mesh.buffer.addVector3(position, Vector3(half, y, -half));
            for (const Vector2& corner : {Vector2(0, 0), Vector2(0, 1), Vector2(1, 1), Vector2(1, 0)})
                mesh.buffer.addVector2(uv, corner);
            for (int v = 0; v < 4; v++)
                mesh.buffer.addVector3(normal, Vector3(0.0f, 1.0f, 0.0f));
        }
        static const uint16_t indices[] = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
        mesh.indices.clear();
        mesh.indices.setValues(0, mesh.indices.getAttribute(AttributeType::INDEX), 12, (char*)&indices[0], sizeof(uint16_t));
        mesh.indices.setRenderAttributes(false);
        mesh.numSubmeshes = 2;
        for (unsigned int s = 0; s < 2; s++){
            Attribute index;
            index.setBufferName("indices");
            index.setDataType(AttributeDataType::UNSIGNED_SHORT);
            index.setElements(1);
            index.setCount(6);
            index.setOffset(s * 6 * sizeof(uint16_t));
            index.setNormalized(false);
            mesh.submeshes[s].attributes[AttributeType::INDEX] = index;
            mesh.submeshes[s].primitiveType = PrimitiveType::TRIANGLES;
        }
        mesh.needReload = true;
    }

    class RenderBlendGpu : public DrawMaterialsScene {};
    class RenderQueueGpu : public DrawMaterialsScene {};
    class MaterialPropertyBlockGpu : public DrawMaterialsScene {};
    class RenderShadowGpu : public DrawMaterialsScene {};
    class ShaderVariantGpu : public DrawMaterialsScene {};
    class TextureReadyGpu : public DrawMaterialsScene {};
    class ExtraPassGpu : public DrawMaterialsScene {};

    // the library's sources, as a project fork would copy them
    std::string drawLibrarySource(const std::string& key){
        auto found = ShaderVariantCompiler::getLibrarySources().find(key);
        return found != ShaderVariantCompiler::getLibrarySources().end() ? found->second : std::string();
    }

}

// F9, AC9: Blend Dst Color, Src Color (Unity's "multiply x2"): the target becomes 2 x src x dst
TEST_F(RenderBlendGpu, CustomDstColorSrcColor){
    JASPER_REQUIRE_GPU();
    // the target the quad blends over: a grey floor drawn first (opaque, farther)
    Primitive floor(&scene);
    floor.createPlane(8.0f, 8.0f);
    floor.setPosition(0.0f, -2.0f, 0.0f);
    floor.setReceiveLights(false);
    // dark: a 2x multiply over it differs from the quad's own colour (over 0.5 it would not)
    floor.setColor(0.25f, 0.25f, 0.25f);
    Primitive quad(&scene);
    quad.createPlane(2.0f, 2.0f);
    quad.setReceiveLights(false);
    quad.setColor(0.6f, 0.4f, 0.8f);
    ASSERT_TRUE(settle());
    const DrawPixel dst = at(Vector3(3.0f, -2.0f, 0.0f));
    const DrawPixel src = at(Vector3(0.0f, 0.0f, 0.0f));

    Material material = quad.getMaterial();
    material.blendMode = MaterialBlendMode::CUSTOM;
    material.blendSrc = MaterialBlendFactor::DST_COLOR;
    material.blendDst = MaterialBlendFactor::SRC_COLOR;
    material.blendSrcAlpha = MaterialBlendFactor::ZERO;
    material.blendDstAlpha = MaterialBlendFactor::ONE;
    quad.setMaterial(material);
    ASSERT_TRUE(settle());
    const DrawPixel blended = at(Vector3(0.0f, 0.0f, 0.0f));
    EXPECT_LT(dst.r, 100) << "the target is dark";
    auto expected = [](int s, int d){ return std::min(255, (int)std::lround(2.0 * s * d / 255.0)); };
    EXPECT_NEAR(blended.r, expected(src.r, dst.r), 3) << "src " << src.r << " dst " << dst.r;
    EXPECT_NEAR(blended.g, expected(src.g, dst.g), 3) << "src " << src.g << " dst " << dst.g;
    EXPECT_NEAR(blended.b, expected(src.b, dst.b), 3) << "src " << src.b << " dst " << dst.b;
    EXPECT_NO_ENGINE_ERRORS();
}

// F6, AC6: the hull (submesh 1, priority 1, depth write off) draws after the floor drawn later
// at priority 0; equal priorities keep the mesh one entry
TEST_F(RenderQueueGpu, SubmeshPriorityHullDrawsAfterOpaques){
    JASPER_REQUIRE_GPU();
    Mesh character(&scene);
    MeshComponent& mesh = character.getComponent<MeshComponent>();
    makeTwoQuadMesh(mesh, 0.3f, 1.0f, 0.8f, 1.2f);
    character.setReceiveLights(false);
    Material body;
    body.baseColorFactor = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
    body.alphaMode = MaterialAlphaMode::ALPHA_OPAQUE;
    Material hull = body;
    hull.baseColorFactor = Vector4(1.0f, 0.0f, 0.0f, 1.0f);
    hull.blendMode = MaterialBlendMode::NONE;
    hull.depthWrite = MaterialDepthWrite::DISABLED;
    character.setMaterial(0, body);
    character.setMaterial(1, hull);
    // farther: a later distance band, drawn after the character at priority 0
    Primitive floor(&scene);
    floor.createPlane(8.0f, 8.0f);
    floor.setPosition(0.0f, -4.0f, 0.0f);
    floor.setReceiveLights(false);
    floor.setColor(0.0f, 1.0f, 0.0f);
    ASSERT_TRUE(settle());
    // equal priorities: one entry, the hull erased by the floor
    EXPECT_FALSE(mesh.splitPriorities);

    hull.sortPriority = 1;
    character.setMaterial(1, hull);
    ASSERT_TRUE(settle());
    EXPECT_TRUE(mesh.splitPriorities);
    const DrawPixel hullOnly = at(Vector3(0.6f, 1.2f, 0.0f));
    EXPECT_GT(hullOnly.r, 200) << "the hull is erased by the floor drawn after it";
    EXPECT_LT(hullOnly.g, 40);
    const DrawPixel bodyPixel = at(Vector3(0.0f, 1.2f, 0.0f));
    EXPECT_GT(bodyPixel.r, 200) << "the hull (no depth test failure: it is in front) covers the body";
    // past the hull's footprint on the screen
    const DrawPixel floorPixel = at(Vector3(2.6f, -4.0f, 0.0f));
    EXPECT_GT(floorPixel.g, 200);
    EXPECT_NO_ENGINE_ERRORS();
}

// F7, AC7: two meshes with the same material draw their own override colours; a library
// texture override; the built-in Lit's colour, a submesh's over the Mesh's
TEST_F(MaterialPropertyBlockGpu, OverrideWinsOverMaterial){
    JASPER_REQUIRE_GPU();
    Material shared;
    shared.shader = "library:unlit";
    shared.shaderParams = {{"baseColor", Vector4(1.0f, 1.0f, 1.0f, 1.0f)}};
    Primitive a(&scene), b(&scene), c(&scene), d(&scene);
    const float xs[] = {-2.4f, -0.8f, 0.8f, 2.4f};
    Primitive* quads[] = {&a, &b, &c, &d};
    for (int i = 0; i < 4; i++){
        quads[i]->createPlane(1.2f, 1.2f);
        quads[i]->setPosition(xs[i], 0.0f, 0.0f);
        quads[i]->setReceiveLights(false);
    }
    a.setMaterial(shared);
    b.setMaterial(shared);
    c.setMaterial(shared);
    d.setColor(1.0f, 1.0f, 1.0f);

    ShaderPropertyOverrides red;
    red.values = {{"baseColor", Vector4(1.0f, 0.0f, 0.0f, 1.0f)}};
    ShaderPropertyOverrides green;
    green.values = {{"baseColor", Vector4(0.0f, 1.0f, 0.0f, 1.0f)}};
    a.setPropertyBlock(red);
    b.setPropertyBlock(green);
    // c: the material's colour, its base map overridden (blue)
    ShaderPropertyOverrides map;
    map.textures = {{"u_baseTexture", solidTexture("p2-override-blue", 0, 0, 255)}};
    c.setPropertyBlock(map);
    // d (built-in Lit): the Mesh's colour, then its submesh's wins
    ShaderPropertyOverrides lit;
    lit.values = {{"baseColorFactor", Vector4(1.0f, 0.0f, 1.0f, 1.0f)}};
    d.setPropertyBlock(lit);
    ASSERT_TRUE(settle());

    const DrawPixel pa = at(Vector3(xs[0], 0.0f, 0.0f));
    const DrawPixel pb = at(Vector3(xs[1], 0.0f, 0.0f));
    const DrawPixel pc = at(Vector3(xs[2], 0.0f, 0.0f));
    const DrawPixel pd = at(Vector3(xs[3], 0.0f, 0.0f));
    EXPECT_GT(pa.r, 200);
    EXPECT_LT(pa.g, 40);
    EXPECT_LT(pb.r, 40);
    EXPECT_GT(pb.g, 200);
    EXPECT_LT(pc.r, 40);
    EXPECT_GT(pc.b, 200);
    EXPECT_GT(pd.r, 200);
    EXPECT_LT(pd.g, 40);
    EXPECT_GT(pd.b, 200);

    ShaderPropertyOverrides submeshYellow;
    submeshYellow.values = {{"baseColorFactor", Vector4(1.0f, 1.0f, 0.0f, 1.0f)}};
    d.setPropertyBlock(submeshYellow, 0);
    // a cleared block: the material again
    a.setPropertyBlock(ShaderPropertyOverrides());
    ASSERT_TRUE(settle());
    const DrawPixel yellow = at(Vector3(xs[3], 0.0f, 0.0f));
    EXPECT_GT(yellow.r, 200);
    EXPECT_GT(yellow.g, 200);
    EXPECT_LT(yellow.b, 40);
    const DrawPixel white = at(Vector3(xs[0], 0.0f, 0.0f));
    EXPECT_GT(white.g, 200);
    EXPECT_GT(white.b, 200);
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {

    // shaders/HalfClip: library:unlit's sources as a project shader with its own depth program,
    // which leaves out the half of the quad at u > 0.5
    bool readHalfClip(const std::string& path, std::string& content){
        if (path == "shaders/HalfClip.frag"){
            content = drawLibrarySource("library/unlit.frag");
            return !content.empty();
        }
        if (path == "shaders/HalfClip.vert"){
            content = drawLibrarySource("library/surface.vert");
            return !content.empty();
        }
        if (path == "shaders/HalfClip_depth.vert"){
            content = "#version 450\n#define SURFACE_DEPTH_VARYINGS\n#include \"includes/surface_depth_vs.glsl\"\n";
            return true;
        }
        if (path == "shaders/HalfClip_depth.frag"){
            content = "#version 450\n#define SURFACE_DEPTH_DISCARD\n#include \"includes/surface_depth_fs.glsl\"\n"
                      "bool surfaceDepthDiscard(vec2 uv, vec4 color){ return uv.x > 0.5; }\n";
            return true;
        }
        return false;
    }

}

// F10, AC10: the occluder's shadow on the floor is cut where its own depth program discards
TEST_F(RenderShadowGpu, ProjectShaderDepthProgramClipsShadow){
    JASPER_REQUIRE_GPU();
    ShaderManifests::setForkReader(readHalfClip);
    ShaderManifests::clearForks();
    Primitive floor(&scene);
    floor.createPlane(10.0f, 10.0f);
    floor.setPosition(0.0f, -1.0f, 0.0f);
    floor.setColor(0.8f, 0.8f, 0.8f);
    Primitive occluder(&scene);
    occluder.createPlane(2.0f, 2.0f);
    occluder.setPosition(0.0f, 1.0f, 0.0f);
    Material material = occluder.getMaterial();
    material.shader = "shaders/HalfClip";
    occluder.setMaterial(material);
    Light sun(&scene);
    sun.setType(LightType::DIRECTIONAL);
    sun.setDirection(0.0f, -1.0f, 0.0f);
    sun.setIntensity(2.0f);
    sun.setShadows(true);
    // seen from the side, below the occluder: the floor's lit and shadowed parts
    camera.setPosition(0.0f, 2.0f, 6.0f);
    camera.setTarget(0.0f, -1.0f, 0.0f);
    ASSERT_TRUE(settle());

    // the plane's u runs along x: the half at u <= 0.5 (x < 0) casts, the other does not
    const DrawPixel shadowed = at(Vector3(-0.5f, -1.0f, 0.0f));
    const DrawPixel clipped = at(Vector3(0.5f, -1.0f, 0.0f));
    const DrawPixel open = at(Vector3(3.5f, -1.0f, 0.0f));
    EXPECT_LT(shadowed.r + 30, open.r) << "the kept half casts no shadow";
    EXPECT_NEAR(clipped.r, open.r, 12) << "the discarded half still casts a shadow (the depth program is not the shader's)";
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {

    // shaders/VertexNormal: lights in its vertex stage from a_normal (@require vertexnormals),
    // its fragment stage reads no v_normal
    bool readVertexNormal(const std::string& path, std::string& content){
        if (path == "shaders/VertexNormal.vert"){
            content = "#version 450\n#define SURFACE_VERTEX\n#include \"includes/surface_vs.glsl\"\n"
                      "out vec3 v_light;\n"
                      "void surfaceVertex(vec3 worldPosition, vec3 worldNormal, vec4 color, vec2 uv){ v_light = worldNormal * 0.5 + 0.5; }\n";
            return true;
        }
        if (path == "shaders/VertexNormal.frag"){
            content = "#version 450\n// @shader mesh\n// @require vertexnormals\n// @state blend=opaque\n"
                      "in vec3 v_light;\n"
                      "out vec4 g_finalColor;\n"
                      "#include \"includes/output.glsl\"\n"
                      "void main(){ g_finalColor = finalizeColor(vec4(v_light, 1.0)); }\n";
            return true;
        }
        return false;
    }

}

// F13, AC13: the box's side faces the camera (normal +Z): the colour is that normal, not the +Y
// stand-in a mesh without normals gets; it builds with no v_normal read in the fragment stage
TEST_F(ShaderVariantGpu, VertexNormalsWithoutVarying){
    JASPER_REQUIRE_GPU();
    ShaderManifests::setForkReader(readVertexNormal);
    ShaderManifests::clearForks();
    std::shared_ptr<const ShaderManifest> manifest = ShaderManifests::get("shaders/VertexNormal");
    ASSERT_TRUE(manifest && manifest->present);
    EXPECT_FALSE(manifest->hasErrors());
    EXPECT_EQ(manifest->require & ShaderRequire_Normals, 0u);
    Primitive box(&scene);
    box.createBox(2.0f, 2.0f, 2.0f);
    box.setReceiveLights(false);
    Material material = box.getMaterial();
    material.shader = "shaders/VertexNormal";
    box.setMaterial(material);
    camera.setPosition(0.0f, 0.0f, 6.0f);
    camera.setTarget(0.0f, 0.0f, 0.0f);
    ASSERT_TRUE(settle());
    const DrawPixel face = at(Vector3(0.0f, 0.0f, 1.0f));
    // (0.5, 0.5, 1) linear: blue the largest; the +Y stand-in would make green the largest
    EXPECT_GT(face.b, face.g + 30) << "r " << face.r << " g " << face.g << " b " << face.b;
    const MeshComponent& mesh = box.getComponent<MeshComponent>();
    ASSERT_TRUE(mesh.submeshes[0].shader);
    EXPECT_NE(mesh.submeshes[0].shader->shaderData.getAttrIndex(AttributeType::NORMAL), -1) << "no a_normal input";
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {

    // shaders/VertexUV: shows its uv from the vertex stage (@require vertexuv1), its fragment
    // stage reads no v_uv1
    bool readVertexUV(const std::string& path, std::string& content){
        if (path == "shaders/VertexUV.vert"){
            content = "#version 450\n#define SURFACE_VERTEX\n#include \"includes/surface_vs.glsl\"\n"
                      "out vec3 v_uvColor;\n"
                      "void surfaceVertex(vec3 worldPosition, vec3 worldNormal, vec4 color, vec2 uv){ v_uvColor = vec3(uv, 0.0); }\n";
            return true;
        }
        if (path == "shaders/VertexUV.frag"){
            content = "#version 450\n// @shader mesh\n// @require vertexuv1\n// @state blend=opaque\n"
                      "in vec3 v_uvColor;\n"
                      "out vec4 g_finalColor;\n"
                      "#include \"includes/output.glsl\"\n"
                      "void main(){ g_finalColor = finalizeColor(vec4(v_uvColor, 1.0)); }\n";
            return true;
        }
        return false;
    }

}

// #382: the vertex stage reads the plane's UVs (they differ across it), not the 0 a shader that
// does not require them gets; it builds with no v_uv1 read in the fragment stage
TEST_F(ShaderVariantGpu, VertexUVWithoutVarying){
    JASPER_REQUIRE_GPU();
    ShaderManifests::setForkReader(readVertexUV);
    ShaderManifests::clearForks();
    std::shared_ptr<const ShaderManifest> manifest = ShaderManifests::get("shaders/VertexUV");
    ASSERT_TRUE(manifest && manifest->present);
    EXPECT_FALSE(manifest->hasErrors());
    Primitive plane(&scene);
    plane.createPlane(4.0f, 4.0f);
    plane.setReceiveLights(false);
    Material material = plane.getMaterial();
    material.shader = "shaders/VertexUV";
    plane.setMaterial(material);
    ASSERT_TRUE(settle());
    const DrawPixel a = at(Vector3(-1.5f, 0.0f, -1.5f));
    const DrawPixel b = at(Vector3(1.5f, 0.0f, 1.5f));
    EXPECT_GT(std::abs(a.r - b.r) + std::abs(a.g - b.g), 120) << "uv reads 0: a " << a.r << "," << a.g << " b " << b.r << "," << b.g;
    const MeshComponent& mesh = plane.getComponent<MeshComponent>();
    ASSERT_TRUE(mesh.submeshes[0].shader);
    EXPECT_NE(mesh.submeshes[0].shader->shaderData.getAttrIndex(AttributeType::TEXCOORD1), -1) << "no a_texcoord1 input";
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {

    // an extra pass drawing library:unlit over its whole submesh, whatever the depth
    MaterialPass unlitPass(MaterialPassOrder order){
        MaterialPass pass;
        pass.shader = "library:unlit";
        pass.blendMode = MaterialBlendMode::NONE;
        pass.depthTest = MaterialDepthTest::ALWAYS;
        pass.depthWrite = MaterialDepthWrite::DISABLED;
        pass.order = order;
        return pass;
    }

}

// #374: the pass's member it does not set takes the Mesh's shader uniform (a value per object),
// and a member the material binds to a shader global follows the global, as the main draw's do
TEST_F(ExtraPassGpu, UniformsFallBackToMeshAndGlobals){
    JASPER_REQUIRE_GPU();
    Primitive quad(&scene);
    quad.createPlane(2.0f, 2.0f);
    quad.setReceiveLights(false);
    Material material = quad.getMaterial();
    material.baseColorFactor = Vector4(1.0f, 0.0f, 0.0f, 1.0f);
    material.extraPass = unlitPass(MaterialPassOrder::AFTER);
    quad.setMaterial(material);
    quad.setShaderUniform("baseColor", Vector4(0.0f, 1.0f, 0.0f, 1.0f));
    ASSERT_TRUE(settle());
    const DrawPixel fallback = at(Vector3(0.0f, 0.0f, 0.0f));
    EXPECT_LT(fallback.r, 40) << "the pass drew its manifest default, not the Mesh's value";
    EXPECT_GT(fallback.g, 200);
    EXPECT_LT(fallback.b, 40);

    ShaderGlobals::setVector(ShaderGlobals::propertyToID("extraPassTestColor"), Vector4(0.0f, 0.0f, 1.0f, 1.0f));
    material.shaderGlobalBindings = {{"baseColor", "extraPassTestColor"}};
    quad.setMaterial(material);
    ASSERT_TRUE(settle());
    const DrawPixel bound = at(Vector3(0.0f, 0.0f, 0.0f));
    EXPECT_LT(bound.r, 40);
    EXPECT_LT(bound.g, 40) << "the pass ignored the material's global binding";
    EXPECT_GT(bound.b, 200);

    // a change of the global alone reaches it
    ShaderGlobals::setVector(ShaderGlobals::propertyToID("extraPassTestColor"), Vector4(1.0f, 0.0f, 1.0f, 1.0f));
    ASSERT_TRUE(settle());
    const DrawPixel changed = at(Vector3(0.0f, 0.0f, 0.0f));
    EXPECT_GT(changed.r, 200);
    EXPECT_GT(changed.b, 200);
    ShaderGlobals::resetToDefaults();
    EXPECT_NO_ENGINE_ERRORS();
}

// #375: an After pass of an opaque floor is painted over by an opaque quad drawn later (sort
// priority 1); a TRANSPARENT pass draws in the transparent queue, after it
TEST_F(ExtraPassGpu, TransparentOrderDrawsAfterOpaques){
    JASPER_REQUIRE_GPU();
    Primitive floor(&scene);
    floor.createPlane(8.0f, 8.0f);
    floor.setReceiveLights(false);
    Material material = floor.getMaterial();
    material.baseColorFactor = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
    MaterialPass veil = unlitPass(MaterialPassOrder::AFTER);
    veil.shaderParams = {{"baseColor", Vector4(0.0f, 1.0f, 0.0f, 1.0f)}};
    material.extraPass = veil;
    floor.setMaterial(material);
    Primitive blocker(&scene);
    blocker.createPlane(1.0f, 1.0f);
    blocker.setPosition(0.0f, 1.0f, 0.0f);
    blocker.setReceiveLights(false);
    Material red = blocker.getMaterial();
    red.baseColorFactor = Vector4(1.0f, 0.0f, 0.0f, 1.0f);
    red.sortPriority = 1;
    blocker.setMaterial(red);
    ASSERT_TRUE(settle());
    const DrawPixel after = at(Vector3(0.0f, 1.0f, 0.0f));
    EXPECT_GT(after.r, 200) << "the After pass draws right after its floor, under the later quad";
    EXPECT_LT(after.g, 40);
    EXPECT_GT(at(Vector3(2.5f, 0.0f, 0.0f)).g, 200) << "the pass covers the floor";

    veil.order = MaterialPassOrder::TRANSPARENT_QUEUE;
    material.extraPass = veil;
    floor.setMaterial(material);
    ASSERT_TRUE(settle());
    const DrawPixel queued = at(Vector3(0.0f, 1.0f, 0.0f));
    EXPECT_LT(queued.r, 40) << "the TRANSPARENT pass was not drawn after the opaque queue";
    EXPECT_GT(queued.g, 200);
    EXPECT_GT(at(Vector3(2.5f, 0.0f, 0.0f)).g, 200) << "the pass is drawn once, in the transparent queue";

    // a camera that does not sort (hierarchy order) draws it as After: still drawn
    camera.setTransparentSort(false);
    ASSERT_TRUE(settle());
    EXPECT_GT(at(Vector3(2.5f, 0.0f, 0.0f)).g, 200) << "a camera without sorting dropped the pass";
    EXPECT_GT(at(Vector3(0.0f, 1.0f, 0.0f)).r, 200) << "in hierarchy order the quad drawn later covers it";
    EXPECT_NO_ENGINE_ERRORS();
}

// #379: a Render On Top mesh draws over the wall in front of it, its own nearer quad (submesh 0,
// drawn first) still hiding its farther one where they overlap
TEST_F(RenderQueueGpu, RenderOnTopKeepsSelfOcclusion){
    JASPER_REQUIRE_GPU();
    Mesh item(&scene);
    MeshComponent& mesh = item.getComponent<MeshComponent>();
    makeTwoQuadMesh(mesh, 0.3f, 0.5f, 0.8f, 0.0f);
    item.setReceiveLights(false);
    Material nearQuad;
    nearQuad.baseColorFactor = Vector4(0.0f, 1.0f, 0.0f, 1.0f);
    Material farQuad = nearQuad;
    farQuad.baseColorFactor = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
    item.setMaterial(0, nearQuad);
    item.setMaterial(1, farQuad);
    Primitive wall(&scene);
    wall.createPlane(8.0f, 8.0f);
    wall.setPosition(0.0f, 2.0f, 0.0f);
    wall.setReceiveLights(false);
    wall.setColor(1.0f, 0.0f, 0.0f);
    ASSERT_TRUE(settle());
    EXPECT_GT(at(Vector3(0.0f, 2.0f, 0.0f)).r, 200) << "the wall in front hides the item";

    item.setRenderOnTop(true);
    EXPECT_TRUE(mesh.renderOnTop);
    ASSERT_TRUE(settle());
    const DrawPixel centre = at(Vector3(0.0f, 0.5f, 0.0f));
    EXPECT_LT(centre.r, 40) << "the item is not drawn over the wall";
    EXPECT_GT(centre.g, 200) << "its farther quad covers its nearer one: no self-occlusion";
    const DrawPixel rim = at(Vector3(0.6f, 0.0f, 0.0f));
    EXPECT_GT(rim.b, 200) << "its farther quad, outside the nearer one";
    EXPECT_GT(at(Vector3(0.7f, 2.0f, 0.0f)).r, 200) << "the wall past the item";

    // the clip-space remap: in order, inside the front share of the depth range
    const Matrix4 mvp = scene.getComponent<CameraComponent>(scene.getCamera()).viewProjectionMatrix;
    const Matrix4 top = RenderSystem::renderOnTopMVP(mvp);
    auto ndcZ = [](const Matrix4& m, const Vector3& p){ const Vector4 c = m * Vector4(p.x, p.y, p.z, 1.0f); return c.z / c.w; };
    EXPECT_LT(ndcZ(top, Vector3(0.0f, 0.5f, 0.0f)), ndcZ(top, Vector3(0.0f, 0.0f, 0.0f)));
    EXPECT_LE(ndcZ(top, Vector3(0.0f, -50.0f, 0.0f)), -1.0f + 2.0f * RenderSystem::RENDER_ON_TOP_DEPTH_SHARE + 1e-4f);
    item.setRenderOnTop(false);
    ASSERT_TRUE(settle());
    EXPECT_GT(at(Vector3(0.0f, 2.0f, 0.0f)).r, 200) << "off again: the wall hides it";
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {

    // shaders/FlatClass: a varying of its own declared flat (#330), from the vertex colour
    bool readFlatClass(const std::string& path, std::string& content){
        if (path == "shaders/FlatClass.vert"){
            content = "#version 450\n#define SURFACE_VERTEX\n#include \"includes/surface_vs.glsl\"\n"
                      "flat out vec3 v_class;\n"
                      "void surfaceVertex(vec3 worldPosition, vec3 worldNormal, vec4 color, vec2 uv){ v_class = color.rgb; }\n";
            return true;
        }
        if (path == "shaders/FlatClass.frag"){
            content = "#version 450\n// @shader mesh\n// @require color\n// @state blend=opaque\n"
                      "in vec4 v_color;\nflat in vec3 v_class;\n"
                      "out vec4 g_finalColor;\n"
                      "#include \"includes/output.glsl\"\n"
                      "void main(){ g_finalColor = finalizeColor(vec4(v_class * v_color.a, 1.0)); }\n";
            return true;
        }
        return false;
    }

}

// #330: the surface path takes a fork's own flat varyings (SURFACE_VERTEX): a quad whose four
// vertices carry one colour draws that colour, built on every backend's cross-compile
TEST_F(ShaderVariantGpu, FlatVaryingOfItsOwn){
    JASPER_REQUIRE_GPU();
    ShaderManifests::setForkReader(readFlatClass);
    ShaderManifests::clearForks();
    Primitive plane(&scene);
    plane.createPlane(4.0f, 4.0f);
    plane.setReceiveLights(false);
    plane.setColor(0.0f, 1.0f, 0.0f);
    Material material = plane.getMaterial();
    material.shader = "shaders/FlatClass";
    material.baseColorFactor = Vector4(0.0f, 1.0f, 0.0f, 1.0f);
    plane.setMaterial(material);
    ASSERT_TRUE(settle());
    const MeshComponent& mesh = plane.getComponent<MeshComponent>();
    EXPECT_NE(mesh.submeshes[0].customShaderId, 0u) << "the shader did not build";
    EXPECT_NO_ENGINE_ERRORS();
}

// F12, AC12: not ready before its GPU texture is made, ready after load() and an upload
TEST_F(TextureReadyGpu, ReadyAfterLoad){
    JASPER_REQUIRE_GPU();
    Texture texture = solidTexture("p2-ready-texture", 10, 20, 30);
    EXPECT_FALSE(texture.isReady());
    texture.load();
    EXPECT_FALSE(texture.isReady()) << "load() decodes; the GPU texture is made by a draw or getRender";
    ASSERT_NE(texture.getRender(), nullptr);
    EXPECT_TRUE(texture.isReady());
    texture.destroy();
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {

    // shaders/TintMain: a colour marked main times the vertex colour; shaders/NoColour: no colour
    // to write and no read of the material's base colour (#358)
    bool readMeshColour(const std::string& path, std::string& content){
        if (path == "shaders/TintMain.vert" || path == "shaders/NoColour.vert"){
            content = drawLibrarySource("library/surface.vert");
            return !content.empty();
        }
        const bool tint = path == "shaders/TintMain.frag";
        if (tint || path == "shaders/NoColour.frag"){
            content = std::string("#version 450\n// @shader mesh\n// @require color\n// @state blend=opaque\n") +
                      (tint ? "// @property tint color (1, 1, 1, 1) \"Tint\" main\n" : "// @property glow color (1, 1, 1, 1)\n") +
                      "uniform u_fs_customParams { vec4 " + (tint ? "tint" : "glow") + "; } customParams;\n"
                      "in vec4 v_color;\n"
                      "out vec4 g_finalColor;\n"
                      "#include \"includes/output.glsl\"\n"
                      "void main(){ g_finalColor = finalizeColor(customParams." + (tint ? "tint" : "glow") + " * v_color); }\n";
            return true;
        }
        return false;
    }

}

// #358: Mesh.color writes the main colour of a library or project shader (which never read the
// material's base colour, so the colour did nothing), and a shader with none says so once
TEST_F(ShaderVariantGpu, MeshColourReachesTheShadersMainColour){
    JASPER_REQUIRE_GPU();
    ShaderManifests::setForkReader(readMeshColour);
    ShaderManifests::clearForks();
    Primitive unlit(&scene);
    unlit.createPlane(1.5f, 1.5f);
    unlit.setPosition(-2.0f, 0.0f, 0.0f);
    Material material = unlit.getMaterial();
    material.shader = "library:unlit";
    unlit.setMaterial(material);
    Primitive tinted(&scene);
    tinted.createPlane(1.5f, 1.5f);
    tinted.setPosition(2.0f, 0.0f, 0.0f);
    material = tinted.getMaterial();
    material.shader = "shaders/TintMain";
    tinted.setMaterial(material);
    Primitive plain(&scene);
    plain.createPlane(1.5f, 1.5f);
    plain.setPosition(0.0f, 0.0f, 2.0f);
    material = plain.getMaterial();
    material.shader = "shaders/NoColour";
    plain.setMaterial(material);
    camera.setPosition(0.0f, 8.0f, 0.01f);
    ASSERT_TRUE(settle());

    LogCapture log;
    unlit.setColor(1.0f, 0.0f, 0.0f);
    tinted.setColor(0.0f, 1.0f, 0.0f);
    plain.setColor(0.0f, 0.0f, 1.0f);
    plain.setColor(0.0f, 0.0f, 1.0f);
    ASSERT_TRUE(settle());
    const DrawPixel red = at(Vector3(-2.0f, 0.0f, 0.0f));
    EXPECT_GT(red.r, 200);
    EXPECT_LT(red.g, 40) << "library:unlit kept its white base colour";
    const DrawPixel green = at(Vector3(2.0f, 0.0f, 0.0f));
    EXPECT_GT(green.g, 200);
    EXPECT_LT(green.r, 40) << "the main colour was not written";
    EXPECT_NEAR(unlit.getColor().x, 1.0f, 1e-4f);
    EXPECT_NEAR(tinted.getColor().y, 1.0f, 1e-4f);
    EXPECT_NEAR(tinted.getColor().x, 0.0f, 1e-4f);
    EXPECT_EQ(log.count(D_LOG_WARN, "Mesh color: shader 'shaders/NoColour'"), 1u);
    EXPECT_EQ(log.count(D_LOG_WARN, "Mesh color"), 1u);
    EXPECT_NO_ENGINE_ERRORS();
}

// #47: a model's texture is its material's base colour texture; switched to a library shader,
// whose main @texture (u_baseTexture) nothing sets, it keeps drawing that texture, one changed
// after the load too; a texture set on the shader's slot wins
TEST_F(ShaderVariantGpu, LibraryShaderMainTextureTakesTheBaseColourTexture){
    JASPER_REQUIRE_GPU();
    Primitive plane(&scene);
    plane.createPlane(6.0f, 6.0f);
    plane.setReceiveLights(false);
    Material material = plane.getMaterial();
    material.baseColorTexture = solidTexture("p47-red", 255, 0, 0);
    material.shader = "library:unlit";
    plane.setMaterial(material);
    ASSERT_TRUE(settle());
    DrawPixel pixel = at(Vector3(0.0f, 0.0f, 0.0f));
    EXPECT_GT(pixel.r, 200);
    EXPECT_LT(pixel.g, 40) << "library:unlit drew its white default, not the model's texture";

    material = plane.getMaterial();
    material.baseColorTexture = solidTexture("p47-blue", 0, 0, 255);
    plane.setMaterial(material);
    ASSERT_TRUE(settle());
    pixel = at(Vector3(0.0f, 0.0f, 0.0f));
    EXPECT_GT(pixel.b, 200);
    EXPECT_LT(pixel.r, 40) << "the base colour texture changed after the load";

    material = plane.getMaterial();
    material.shaderTextures.push_back({"u_baseTexture", solidTexture("p47-green", 0, 255, 0)});
    plane.setMaterial(material);
    ASSERT_TRUE(settle());
    pixel = at(Vector3(0.0f, 0.0f, 0.0f));
    EXPECT_GT(pixel.g, 200);
    EXPECT_LT(pixel.b, 40) << "the shader's own texture wins";
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {

    // A mobile cook on a GPU with no ASTC. Hold the worker after the file read, so the first
    // frame must return with the texture still pending, even on a very fast machine.
    struct HeldAstcDecode {
        TempDir dir;
        const bool async = Engine::isAsyncLoading();
        const bool hadOverride = SystemRender::hasTextureFormatSupportOverride();
        const TextureFormatSupport original = SystemRender::getTextureFormatSupport();
        const std::string source;
        std::promise<void> release;
        std::shared_ptr<std::atomic<int>> decodes = std::make_shared<std::atomic<int>>(0);

        explicit HeldAstcDecode(const std::string& path): source(path){
            // The pool outlives each test. Stop earlier requests before counting our own.
            TextureDataPool::markSceneSwitch();
            TextureDataPool::cancelUnaskedLoads();

            // One LDR void-extent block, opaque red (TextureFallback).
            const std::vector<uint8_t> block = {0xfc, 0xfd, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                                0xff, 0xff, 0, 0, 0, 0, 0xff, 0xff};
            Ktx2::WriteDesc desc;
            desc.format = GpuTextureFormat::ASTC_6x6;
            // Keep a 36px tail in front of the 72px image. A synchronous load needs both.
            desc.width = desc.height = 72;
            std::vector<uint8_t> pixels;
            for (int i = 0; i < 12 * 12; i++)
                pixels.insert(pixels.end(), block.begin(), block.end());
            desc.levels.push_back(pixels);
            desc.levels.emplace_back(pixels.data(), pixels.size() / 4);
            std::vector<uint8_t> file;
            std::string error;
            EXPECT_TRUE(Ktx2::write(desc, file, error)) << error;
            CookedTextureEntry entry;
            entry.file = dir.write("red.ktx2", std::string(file.begin(), file.end())).generic_string();
            entry.format = "ASTC_6x6";
            entry.width = entry.height = 72;
            entry.levels = 2;
            entry.bytes = file.size();
            entry.tailBytes = file.size() - pixels.size();
            CookedTextures::setProvider([entry, path](const std::string& name, CookedTextureEntry& out){
                if (name != path)
                    return false;
                out = entry;
                return true;
            }, "mobile");
            TextureFormatSupport support = original;
            support.set(desc.format, false);
            SystemRender::setTextureFormatSupportOverride(&support);
            Engine::setAsyncLoading(false);
            const auto frame = std::this_thread::get_id();
            jasperengine::test::setTextureDecodeHook([path, frame, count = decodes, gate = release.get_future().share()](const std::string& image){
                if (image != path)
                    return;
                if (std::this_thread::get_id() == frame){
                    *count = -1;
                    return;
                }
                ++*count;
                gate.wait();
            });
        }

        ~HeldAstcDecode(){
            // A broken promise opens the gate too, including on an assertion failure.
            release = std::promise<void>();
            jasperengine::test::setTextureDecodeHook(nullptr);
            Engine::setAsyncLoading(async);
            SystemRender::setTextureFormatSupportOverride(hadOverride ? &original : nullptr);
            CookedTextures::setProvider(nullptr, "");
        }

        void start(Primitive& plane){
            plane.createPlane(6.0f, 6.0f);
            plane.setReceiveLights(false);
            Material material = plane.getMaterial();
            material.shader = "library:unlit";
            material.shaderTextures.emplace_back("u_baseTexture", Texture(source));
            plane.setMaterial(material);
            const Texture& texture = material.shaderTextures.front().second;
            const uint32_t before = Texture::getLoadingAnswerCount();
            ASSERT_TRUE(GpuEnvironment::runFrames([&](){
                return texture.isReady() || (decodes->load() != 0 && Texture::getLoadingAnswerCount() != before);
            }));
            ASSERT_EQ(decodes->load(), 1) << "the draw decoded the image itself";
            EXPECT_FALSE(texture.isReady());
            EXPECT_TRUE(TextureDataPool::isLoading(texture.getId()));
            EXPECT_FALSE(Engine::isAsyncLoading());
        }
    };
}

// #1274: HOME can arrive while a cold shader texture is being decoded. Even with synchronous
// resource loads, the mesh can wait for another frame and a scene switch can drop the work.
TEST_F(ShaderVariantGpu, AShaderAstcFallbackLetsTheFrameAndPauseFinish){
    JASPER_REQUIRE_GPU();
    Primitive plane(&scene);
    HeldAstcDecode held("shader/pause.png");
    ASSERT_NO_FATAL_FAILURE(held.start(plane));
    Engine::systemPause();
    TextureDataPool::markSceneSwitch();
    EXPECT_EQ(TextureDataPool::cancelUnaskedLoads(), 1u);
    EXPECT_FALSE(TextureDataPool::isLoading(held.source));
    EXPECT_GT(TextureLoadTestAccess::stoppingCount(), 0u);
    // A view loss can follow a pause. The pool must cancel the pending join without
    // waiting for this worker to finish decoding or for a frame to take the result.
    TextureDataPool::requestShutdown();
    EXPECT_EQ(TextureLoadTestAccess::stoppingCount(), 0u);
    TextureDataPool::cancelShutdown();
    Engine::systemResume();
    Engine::systemFocusChanged(true);
    Engine::systemFocus(true);
    held.release.set_value();
    // The mesh asks again. The stopped job must not publish over the new one.
    ASSERT_TRUE(settle());
    EXPECT_EQ(held.decodes->load(), 2);
    const DrawPixel pixel = at(Vector3(0.0f, 0.0f, 0.0f));
    EXPECT_GT(pixel.r, 200);
    EXPECT_LT(pixel.g, 40);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(ShaderVariantGpu, ASynchronousReaderTakesTheShaderAstcDecode){
    JASPER_REQUIRE_GPU();
    Primitive plane(&scene);
    HeldAstcDecode held("shader/shared.png");
    ASSERT_NO_FATAL_FAILURE(held.start(plane));
    // The worker has the bytes. A second read of the same id would now fail.
    ASSERT_TRUE(std::filesystem::remove(held.dir.file("red.ktx2")));
    held.release.set_value();
    Texture reader(held.source);
    const TextureLoadResult result = reader.load();
    ASSERT_EQ(result.state, ResourceLoadState::Finished) << result.errorMessage;
    ASSERT_TRUE(result.data);
    EXPECT_EQ(result.data->at(0).getGpuFormat(), GpuTextureFormat::RGBA8);
    EXPECT_EQ(result.data->at(0).getWidth(), 72);
    ASSERT_TRUE(settle());
    EXPECT_EQ(held.decodes->load(), 1);
    EXPECT_TRUE(reader.isReady());
    EXPECT_NO_ENGINE_ERRORS();
}

// An async read started with the 36px tail. Turning async off before taking it must
// finish this image, leaving neither a short result nor a second copy in the queue.
TEST_F(ShaderVariantGpu, ASynchronousReaderFinishesTheAsyncAstcMips){
    JASPER_REQUIRE_GPU();
    HeldAstcDecode held("shader/mips.png");
    Texture streamed(held.source);
    Engine::setAsyncLoading(true);
    ASSERT_EQ(streamed.load().state, ResourceLoadState::Loading);
    ASSERT_TRUE(GpuEnvironment::runFrames([&](){ return held.decodes->load() == 1; }));
    Engine::setAsyncLoading(false);
    held.release.set_value();
    Texture reader(held.source);
    const TextureLoadResult result = reader.load();
    ASSERT_EQ(result.state, ResourceLoadState::Finished) << result.errorMessage;
    ASSERT_TRUE(result.data);
    EXPECT_EQ(result.data->at(0).getWidth(), 72);
    EXPECT_EQ(result.data->at(0).getLevels().size(), 2u);
    TextureDataPool::markSceneSwitch();
    EXPECT_EQ(TextureDataPool::cancelUnaskedLoads(), 0u);
    EXPECT_NO_ENGINE_ERRORS();
}

// The other order: a loading thread is already reading this file when the draw asks.
TEST_F(ShaderVariantGpu, AShaderCanWaitAFrameForASynchronousAstcReader){
    JASPER_REQUIRE_GPU();
    HeldAstcDecode held("shader/first.png");
    TextureLoadResult result;
    std::atomic<bool> done{false};
    std::thread reader([&](){
        result = TextureDataPool::loadFromFile(held.source, {held.source}, 1);
        done = true;
    });
    EXPECT_TRUE(GpuEnvironment::runFrames([&](){ return held.decodes->load() != 0 || done.load(); }));
    Primitive plane(&scene);
    held.start(plane);
    EXPECT_FALSE(done.load());
    held.release.set_value();
    reader.join();
    ASSERT_EQ(result.state, ResourceLoadState::Finished) << result.errorMessage;
    ASSERT_TRUE(settle());
    EXPECT_EQ(held.decodes->load(), 1);
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {

    // a 2 x 2 texture of one RGBA colour (kept alive for the GPU upload)
    Texture rgbaTexture(const std::string& id, uint8_t r, uint8_t g, uint8_t b, uint8_t a){
        static std::map<std::string, std::vector<uint8_t>> kept;
        std::vector<uint8_t>& pixels = kept[id];
        pixels.clear();
        for (int i = 0; i < 4; i++){
            pixels.insert(pixels.end(), {r, g, b, a});
        }
        Texture texture;
        texture.setData(id, TextureData(2, 2, (unsigned int)pixels.size(), ColorFormat::RGBA, 4, pixels.data()));
        return texture;
    }

}

// #98: library:toon's ALPHA_CLIP cuts out what its base map's alpha leaves under the cutoff, and
// its NORMAL_MAP turns the normal the lights read (a map leaning the surface away from the sun
// darkens it)
TEST_F(ShaderVariantGpu, ToonAlphaClipAndNormalMap){
    JASPER_REQUIRE_GPU();
    Light sun(&scene);
    sun.setType(LightType::DIRECTIONAL);
    sun.setDirection(0.0f, -1.0f, 0.0f);
    sun.setIntensity(3.0f);
    Primitive cut(&scene);
    cut.createPlane(1.5f, 1.5f);
    cut.setPosition(-2.0f, 0.0f, 0.0f);
    Material material = cut.getMaterial();
    material.shader = "library:toon";
    material.shaderFeatures = {"ALPHA_CLIP"};
    material.shaderTextures.push_back({"u_baseTexture", rgbaTexture("p98-clear", 255, 255, 255, 0)});
    cut.setMaterial(material);
    Primitive flat(&scene);
    flat.createPlane(1.5f, 1.5f);
    flat.setPosition(0.0f, 0.0f, 0.0f);
    material = flat.getMaterial();
    material.shader = "library:toon";
    flat.setMaterial(material);
    Primitive bumped(&scene);
    bumped.createPlane(1.5f, 1.5f);
    bumped.setPosition(2.0f, 0.0f, 0.0f);
    material = bumped.getMaterial();
    material.shader = "library:toon";
    material.shaderFeatures = {"NORMAL_MAP"};
    // tangent-space (1, 0, 0): the surface turned side-on to the sun
    material.shaderTextures.push_back({"u_normalTexture", rgbaTexture("p98-lean", 255, 128, 128, 255)});
    bumped.setMaterial(material);
    camera.setPosition(0.0f, 8.0f, 0.01f);
    ASSERT_TRUE(settle());

    const DrawPixel clipped = at(Vector3(-2.0f, 0.0f, 0.0f));
    EXPECT_LT(clipped.r + clipped.g + clipped.b, 30) << "the clear base map is not cut out";
    const DrawPixel lit = at(Vector3(0.0f, 0.0f, 0.0f));
    const DrawPixel leaning = at(Vector3(2.0f, 0.0f, 0.0f));
    EXPECT_GT(lit.r, 150);
    EXPECT_LT(leaning.r + 60, lit.r) << "the normal map does not turn the normal: lit " << lit.r << " leaning " << leaning.r;
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {

    // 2 x 1: red on the left half of u, green on the right, sampled nearest
    Texture halvesTexture(){
        static std::vector<uint8_t> pixels = {255, 0, 0, 255, 0, 255, 0, 255};
        Texture texture;
        texture.setData("p592-halves", TextureData(2, 1, (unsigned int)pixels.size(), ColorFormat::RGBA, 4, pixels.data()));
        texture.setMinFilter(TextureFilter::NEAREST);
        texture.setMagFilter(TextureFilter::NEAREST);
        return texture;
    }

}

namespace {

    // a 6 x 6 quad on the XZ plane (u along x) with two UV sets, both 0..1, in a glTF beside it
    std::string twoUvSetQuad(TempDir& dir){
        const float positions[12] = {-3, 0, -3, 3, 0, -3, 3, 0, 3, -3, 0, 3};
        const float normals[12] = {0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0};
        const float uvs[8] = {0, 0, 1, 0, 1, 1, 0, 1};
        const uint16_t indices[6] = {0, 2, 1, 0, 3, 2};
        std::string bin;
        bin.append(reinterpret_cast<const char*>(positions), sizeof(positions));
        bin.append(reinterpret_cast<const char*>(normals), sizeof(normals));
        bin.append(reinterpret_cast<const char*>(uvs), sizeof(uvs));
        bin.append(reinterpret_cast<const char*>(uvs), sizeof(uvs));
        bin.append(reinterpret_cast<const char*>(indices), sizeof(indices));
        dir.write("quad.bin", bin);
        const std::string gltf = R"({"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
            "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2, "TEXCOORD_1": 3}, "indices": 4, "material": 0}]}],
            "materials": [{"doubleSided": true, "pbrMetallicRoughness": {"metallicFactor": 0, "roughnessFactor": 1}}],
            "buffers": [{"uri": "quad.bin", "byteLength": 172}],
            "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 48}, {"buffer": 0, "byteOffset": 48, "byteLength": 48},
                            {"buffer": 0, "byteOffset": 96, "byteLength": 32}, {"buffer": 0, "byteOffset": 128, "byteLength": 32},
                            {"buffer": 0, "byteOffset": 160, "byteLength": 12}],
            "accessors": [{"bufferView": 0, "componentType": 5126, "count": 4, "type": "VEC3", "min": [-3, 0, -3], "max": [3, 0, 3]},
                          {"bufferView": 1, "componentType": 5126, "count": 4, "type": "VEC3"},
                          {"bufferView": 2, "componentType": 5126, "count": 4, "type": "VEC2"},
                          {"bufferView": 3, "componentType": 5126, "count": 4, "type": "VEC2"},
                          {"bufferView": 4, "componentType": 5123, "count": 6, "type": "SCALAR"}]})";
        return dir.write("quad.gltf", gltf).generic_string();
    }

    MeshComponent* firstSubmeshMesh(Scene& scene){
        auto meshes = scene.getComponentArray<MeshComponent>();
        for (size_t i = 0; i < meshes->size(); i++){
            if (meshes->getComponentFromIndex(i).numSubmeshes > 0)
                return &meshes->getComponentFromIndex(i);
        }
        return nullptr;
    }

}

// #592: the built-in Lit's Tiling and Offset (Material::uvTransform) move the maps of the first UV
// set; at the defaults nothing is allocated and no variant changes; a tiled submesh draws outside
// GPU instancing batches; Stochastic Tiling still applies through the material's rect
TEST_F(ShaderVariantGpu, LitTilingAndOffset){
    JASPER_REQUIRE_GPU();
    const bool instancing = Engine::isGpuInstancingEnabled();
    Engine::setGpuInstancingEnabled(true);
    Primitive plane(&scene);
    plane.createPlane(6.0f, 6.0f);
    plane.setReceiveLights(false);
    Material material = plane.getMaterial();
    material.baseColorTexture = halvesTexture();
    plane.setMaterial(material);
    // over 64 vertices: GPU instancing, not the dynamic batching of small meshes (the plane's)
    Primitive ball(&scene);
    ball.createSphere(0.5f, 16, 16);
    ball.setPosition(0.0f, 0.0f, 20.0f);
    ball.setMaterial(material);
    ASSERT_TRUE(settle());
    // the plane's u runs along x: x = -1.5 is u = 0.25 (red), x = 1.5 is u = 0.75 (green)
    DrawPixel left = at(Vector3(-1.5f, 0.0f, 0.0f));
    EXPECT_GT(left.r, 200);
    EXPECT_LT(left.g, 40);
    // at the defaults: no texture rect variant, nothing allocated, its draws batch
    const MeshComponent& mesh = plane.getComponent<MeshComponent>();
    EXPECT_FALSE(mesh.submeshes[0].hasTextureRect);
    EXPECT_FALSE(mesh.submeshes[0].material.uvTransform.isSet());
    EXPECT_NE(ball.getComponent<MeshComponent>().submeshes[0].batch, nullptr) << "an untiled mesh takes the GPU instancing variants";

    material = plane.getMaterial();
    material.uvTransform.edit().offset = Vector2(0.5f, 0.0f);
    plane.setMaterial(material);
    ASSERT_TRUE(settle());
    left = at(Vector3(-1.5f, 0.0f, 0.0f));
    EXPECT_GT(left.g, 200) << "the offset did not move the map";
    EXPECT_LT(left.r, 40);
    EXPECT_TRUE(mesh.submeshes[0].hasTextureRect);
    Material ballMaterial = ball.getMaterial();
    ballMaterial.uvTransform.edit().scale = Vector2(2.0f, 2.0f);
    ball.setMaterial(ballMaterial);
    ASSERT_TRUE(settle());
    EXPECT_EQ(ball.getComponent<MeshComponent>().submeshes[0].batch, nullptr) << "a tiled submesh draws alone (its rect is per draw)";

    // tiled twice: u 0.125 reads 0.25 (red), u 0.375 reads 0.75 (green)
    material = plane.getMaterial();
    material.uvTransform.edit().offset = Vector2(0.0f, 0.0f);
    material.uvTransform.edit().scale = Vector2(2.0f, 1.0f);
    plane.setMaterial(material);
    ASSERT_TRUE(settle());
    const DrawPixel first = at(Vector3(-2.25f, 0.0f, 0.0f));
    const DrawPixel second = at(Vector3(-0.75f, 0.0f, 0.0f));
    EXPECT_GT(first.r, 200);
    EXPECT_GT(second.g, 200) << "the map is not tiled twice";
    EXPECT_LT(second.r, 40);

    material = plane.getMaterial();
    material.stochasticTiling = true;
    plane.setMaterial(material);
    ASSERT_TRUE(settle());
    EXPECT_NE(mesh.submeshes[0].shaderProperties & shaderPropertyBit(5), 0u)
        << "Stochastic Tiling left off by the material's Tiling";
    Engine::setGpuInstancingEnabled(instancing);
    EXPECT_NO_ENGINE_ERRORS();
}

// #592: the second UV set (lightmaps, secondary maps) is not moved by the material's Tiling and
// Offset, the first is
TEST_F(ShaderVariantGpu, LitTilingLeavesTheSecondUvSet){
    JASPER_REQUIRE_GPU();
    TempDir dir;
    Model model(&scene);
    ASSERT_TRUE(model.loadModel(twoUvSetQuad(dir)));
    ASSERT_TRUE(settle());
    MeshComponent* mesh = firstSubmeshMesh(scene);
    ASSERT_NE(mesh, nullptr);
    Material& material = mesh->submeshes[0].material;
    material.baseColorTexture = halvesTexture();
    material.uvTransform.edit().offset = Vector2(0.5f, 0.0f);
    // the base colour on the second UV set: the offset does not reach it
    material.baseColorTexCoord = 1;
    mesh->receiveLights = false;
    mesh->needReload = true;
    ASSERT_TRUE(settle());
    DrawPixel left = at(Vector3(-1.5f, 0.0f, 0.0f));
    EXPECT_GT(left.r, 200) << "the second UV set was moved";
    EXPECT_LT(left.g, 40);
    // on the first: moved
    mesh->submeshes[0].material.baseColorTexCoord = 0;
    mesh->needReload = true;
    ASSERT_TRUE(settle());
    left = at(Vector3(-1.5f, 0.0f, 0.0f));
    EXPECT_GT(left.g, 200) << "the first UV set was not moved";
    EXPECT_NO_ENGINE_ERRORS();
}

namespace {

    // #1001: exactly coplanar surfaces of different materials draw in an order of their content
    // (shader, textures, colour), the same in every run: the opaque sort keyed them by the heap
    // addresses of their GPU objects, so which one showed changed from one Play session to the next
    class DrawOrderGpu : public DrawMaterialsScene {
    protected:
        std::vector<std::unique_ptr<Primitive>> made;

        Primitive& plane(float x, float z, unsigned int tiles){
            made.push_back(std::make_unique<Primitive>(&scene));
            Primitive& surface = *made.back();
            surface.createPlane(2.0f, 2.0f, tiles);
            surface.setPosition(x, 0.0f, z);
            surface.setReceiveLights(false);
            return surface;
        }

        static void paint(Primitive& surface, const Texture& texture){
            Material material = surface.getMaterial();
            material.baseColorTexture = texture;
            surface.setMaterial(material);
        }

        static Vector3 pairAt(int set){ return Vector3(-6.0f + (float)(set % 4) * 4.0f, 0.0f, -6.0f + (float)(set / 4) * 4.0f); }
        static Vector3 tripleAt(int set){ return Vector3(-6.0f + (float)set * 4.0f, 0.0f, 10.0f); }

        // Draws 16 coplanar pairs and 4 coplanar triples, each surface with a texture of its own,
        // and answers which surface of each set shows (its index in the set). `swapped` makes
        // every surface in the reverse order, after unrelated allocations: other addresses, and
        // another submission order, for the same content
        std::vector<int> drawCoplanarSets(bool swapped){
            std::vector<std::unique_ptr<std::vector<uint8_t>>> unrelated;
            for (int i = 0; swapped && i < 97; i++)
                unrelated.push_back(std::make_unique<std::vector<uint8_t>>(32 + (size_t)i * 24));
            struct Surface { Vector3 at; std::string id; uint8_t r, g, b; };
            std::vector<Surface> surfaces;
            for (int set = 0; set < 16; set++){
                const uint8_t shade = (uint8_t)(set * 8);
                surfaces.push_back({pairAt(set), "p1001-pair" + std::to_string(set) + "a", 220, shade, 0});
                surfaces.push_back({pairAt(set), "p1001-pair" + std::to_string(set) + "b", 0, shade, 220});
            }
            for (int set = 0; set < 4; set++){
                surfaces.push_back({tripleAt(set), "p1001-triple" + std::to_string(set) + "a", 220, 0, 0});
                surfaces.push_back({tripleAt(set), "p1001-triple" + std::to_string(set) + "b", 0, 220, 0});
                surfaces.push_back({tripleAt(set), "p1001-triple" + std::to_string(set) + "c", 0, 0, 220});
            }
            for (size_t n = 0; n < surfaces.size(); n++){
                const Surface& next = surfaces[swapped ? surfaces.size() - 1 - n : n];
                paint(plane(next.at.x, next.at.z, 1), solidTexture(next.id, next.r, next.g, next.b));
            }
            EXPECT_TRUE(settle());
            std::vector<int> shown;
            for (int set = 0; set < 16; set++){
                const DrawPixel pixel = at(pairAt(set));
                shown.push_back(pixel.r > pixel.b ? 0 : 1);
            }
            for (int set = 0; set < 4; set++){
                const DrawPixel pixel = at(tripleAt(set));
                shown.push_back(pixel.r >= pixel.g && pixel.r >= pixel.b ? 0 : (pixel.g >= pixel.b ? 1 : 2));
            }
            // the next run makes its GPU textures again (at other addresses)
            made.clear();
            EXPECT_TRUE(settle());
            TexturePool::clearUnused();
            return shown;
        }
    };

}

TEST_F(DrawOrderGpu, CoplanarSurfacesShowTheSameWhateverTheAllocationOrder){
    JASPER_REQUIRE_GPU();
    camera.setPosition(0.0f, 40.0f, 0.01f);
    const std::vector<int> first = drawCoplanarSets(false);
    const std::vector<int> second = drawCoplanarSets(true);
    ASSERT_EQ(first.size(), 20u);
    EXPECT_EQ(first, second) << "a coplanar set showed another surface when its GPU objects were made in another order";
    EXPECT_NO_ENGINE_ERRORS();
}

// Equal materials: no content tells the surfaces apart, the submission order decides, and the
// later one shows (the depth test passes on equal depth). The two planes take the same halves
// texture with another tiling: u 0.375 is red on one, green on the other
TEST_F(DrawOrderGpu, EqualMaterialsShowTheLaterSurface){
    JASPER_REQUIRE_GPU();
    camera.setPosition(0.0f, 12.0f, 0.01f);
    for (int run = 0; run < 2; run++){
        std::vector<std::unique_ptr<std::vector<uint8_t>>> unrelated;
        for (int i = 0; run == 1 && i < 97; i++)
            unrelated.push_back(std::make_unique<std::vector<uint8_t>>(32 + (size_t)i * 24));
        paint(plane(0.0f, 0.0f, 1), halvesTexture());
        paint(plane(0.0f, 0.0f, 2), halvesTexture());
        ASSERT_TRUE(settle());
        const DrawPixel pixel = at(Vector3(-0.25f, 0.0f, 0.0f));
        EXPECT_GT(pixel.g, 200) << "run " << run << ": the plane made first shows";
        EXPECT_LT(pixel.r, 40) << "run " << run;
        made.clear();
        ASSERT_TRUE(settle());
        TexturePool::clearUnused();
    }
    EXPECT_NO_ENGINE_ERRORS();
}

// The order follows the material as it is now: two coplanar surfaces that trade textures at run
// time (a material swap, as Lua's setMaterial) trade places too, so the same texture shows
TEST_F(DrawOrderGpu, TradedTexturesKeepWhichTextureShows){
    JASPER_REQUIRE_GPU();
    camera.setPosition(0.0f, 40.0f, 0.01f);
    std::vector<Primitive*> red, blue;
    for (int set = 0; set < 16; set++){
        const Vector3 where = pairAt(set);
        red.push_back(&plane(where.x, where.z, 1));
        paint(*red.back(), solidTexture("p1001-trade" + std::to_string(set) + "a", 220, 0, 0));
        blue.push_back(&plane(where.x, where.z, 1));
        paint(*blue.back(), solidTexture("p1001-trade" + std::to_string(set) + "b", 0, 0, 220));
    }
    ASSERT_TRUE(settle());
    std::vector<bool> redShows;
    for (int set = 0; set < 16; set++){
        const DrawPixel pixel = at(pairAt(set));
        redShows.push_back(pixel.r > pixel.b);
    }
    for (int set = 0; set < 16; set++){
        paint(*red[set], solidTexture("p1001-trade" + std::to_string(set) + "b", 0, 0, 220));
        paint(*blue[set], solidTexture("p1001-trade" + std::to_string(set) + "a", 220, 0, 0));
    }
    ASSERT_TRUE(settle());
    for (int set = 0; set < 16; set++){
        const DrawPixel pixel = at(pairAt(set));
        EXPECT_EQ(pixel.r > pixel.b, redShows[set]) << "set " << set << ": the order kept the textures' old places";
    }
    EXPECT_NO_ENGINE_ERRORS();
}

}  // namespace DrawMaterialsGpuTest_cpp
