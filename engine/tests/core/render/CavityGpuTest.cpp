// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// S100 Cavity on the headless device (docs/specs/S100-cavity.md R1-R8, AC1-AC8): convex edges
// get lighter, concave creases darker, by one multiply draw inside the colour pass. Most tests draw
// the same frame with Cavity off and on and assert on the per-pixel difference (on minus off) at
// points projected from the scene, so the property each criterion names is explicit and holds on
// every backend: an edge brightens, a face centre stays, a seam between two objects stays, a smooth
// sphere shows no triangle lines. The numeric scenes use unlit materials, so a pixel moves only by
// Cavity. A few goldens of a rock, a smooth sphere and a bevelled cube pin the look
// (engine/tests/core/golden/cavity_*.png; JASPER_TEST_UPDATE_GOLDEN=1 writes them on glcore and
// Vulkan matches them).
// The CORTAO tests below reuse these projections, test meshes and frame cost measurements.

#include "Engine.h"
#include "Scene.h"
#include "SceneSettings.h"
#include "component/CameraComponent.h"
#include "component/MeshComponent.h"
#include "component/TerrainComponent.h"
#include "device/QualityResolver.h"
#include "object/Camera.h"
#include "object/Light.h"
#include "object/Mesh.h"
#include "object/Primitive.h"
#include "object/environment/Skybox.h"
#include "object/ui/Image.h"
#include "pool/ShaderPool.h"
#include "profiler/GpuMemory.h"
#include "render/CameraRender.h"
#include "render/CortaoLut.h"
#include "render/FramebufferRender.h"
#include "render/ObjectRender.h"
#include "render/PipelineState.h"
#include "render/RenderStats.h"
#include "render/SSAOFrameStats.h"
#include "render/SSAOVariants.h"
#include "render/ShaderRender.h"
#include "render/SystemRender.h"
#include "render/TextureRender.h"
#include "shader/RuntimeShaderCompiler.h"
#include "shader/ShaderManifest.h"
#include "shader/ShaderUniforms.h"
#include "shader/ShaderVariantCompiler.h"
#include "sokol/SokolSystem.h"
#include "subsystem/MeshSystem.h"
#include "subsystem/RenderSystem.h"
#include "texture/Material.h"
#include "texture/TextureData.h"

#include "GpuEnvironment.h"
#include "ImageCompare.h"
#include "LogCapture.h"
#include "Readback.h"
#include "TerrainGpuFixture.h"
#include "support/AllocationCounter.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace CavityGpuTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    // how far (levels of 255, the mean of R, G and B) Cavity must move a pixel to count as a ridge
    // or a valley, and how far a pixel it must leave alone may move
    constexpr double CAVITY_VISIBLE = 6.0;
    constexpr double CAVITY_NEUTRAL = 2.0;

    struct CavityFrame {
        int width = 0;
        int height = 0;
        std::vector<uint8_t> rgba;

        bool valid() const{
            return width > 0 && height > 0 && rgba.size() == (size_t)width * height * 4;
        }
        const uint8_t* at(int x, int y) const{
            x = std::clamp(x, 0, width - 1);
            y = std::clamp(y, 0, height - 1);
            return &rgba[((size_t)y * width + x) * 4];
        }
        double luma(int x, int y) const{
            const uint8_t* p = at(x, y);
            return ((double)p[0] + (double)p[1] + (double)p[2]) / 3.0;
        }
    };

    CavityFrame cavityReadTarget(Framebuffer& target = GpuEnvironment::target()){
        CavityFrame frame;
        frame.width = (int)target.getWidth();
        frame.height = (int)target.getHeight();
        if (!readTexture(target.getRender().getColorTexture(), frame.width, frame.height, frame.rgba))
            frame.rgba.clear();
        return frame;
    }

    // what Cavity did to a pixel: on minus off
    double cavityDelta(const CavityFrame& on, const CavityFrame& off, int x, int y){
        return on.luma(x, y) - off.luma(x, y);
    }

    // the most brightened (or darkened) pixel within r of (x, y)
    double cavityWindowMax(const CavityFrame& on, const CavityFrame& off, int x, int y, int r){
        double best = -255.0;
        for (int j = y - r; j <= y + r; j++)
            for (int i = x - r; i <= x + r; i++)
                best = std::max(best, cavityDelta(on, off, i, j));
        return best;
    }

    double cavityWindowMin(const CavityFrame& on, const CavityFrame& off, int x, int y, int r){
        double best = 255.0;
        for (int j = y - r; j <= y + r; j++)
            for (int i = x - r; i <= x + r; i++)
                best = std::min(best, cavityDelta(on, off, i, j));
        return best;
    }

    // the largest channel difference over the whole frame, its mean, and the share of pixels whose
    // largest channel moved by more than 8
    struct CavityDifference {
        int maxDiff = 0;
        double meanDiff = 0.0;
        double changed = 0.0;
    };

    CavityDifference cavityDifferenceOf(const CavityFrame& a, const CavityFrame& b){
        CavityDifference d;
        if (!a.valid() || a.rgba.size() != b.rgba.size()){
            d.maxDiff = 255;
            d.meanDiff = 255.0;
            d.changed = 1.0;
            return d;
        }
        double sum = 0.0;
        size_t changed = 0;
        for (size_t i = 0; i + 3 < a.rgba.size(); i += 4){
            int largest = 0;
            for (int c = 0; c < 3; c++)
                largest = std::max(largest, std::abs((int)a.rgba[i + c] - (int)b.rgba[i + c]));
            d.maxDiff = std::max(d.maxDiff, largest);
            sum += largest;
            changed += largest > 8 ? 1 : 0;
        }
        const double pixels = (double)(a.rgba.size() / 4);
        d.meanDiff = sum / pixels;
        d.changed = (double)changed / pixels;
        return d;
    }

    // what Cavity did over the whole frame: the sum of the brightening and of the darkening
    // (levels times pixels)
    struct CavityEnergy {
        double light = 0.0;
        double dark = 0.0;
    };

    CavityEnergy cavityEnergyOf(const CavityFrame& on, const CavityFrame& off){
        CavityEnergy energy;
        if (!on.valid() || on.rgba.size() != off.rgba.size())
            return energy;
        for (int y = 0; y < on.height; y++){
            for (int x = 0; x < on.width; x++){
                const double d = cavityDelta(on, off, x, y);
                if (d > 0.0)
                    energy.light += d;
                else
                    energy.dark -= d;
            }
        }
        return energy;
    }

    // The mean of on - off over the rows y0..y1 at each column cx - half .. cx + half: the profile
    // across an edge that runs straight down the frame at cx
    std::vector<double> cavityColumnProfile(const CavityFrame& on, const CavityFrame& off, int cx, int y0, int y1, int half){
        std::vector<double> profile;
        const int rows = std::max(1, y1 - y0 + 1);
        for (int x = cx - half; x <= cx + half; x++){
            double sum = 0.0;
            for (int y = y0; y <= y1; y++)
                sum += cavityDelta(on, off, x, y);
            profile.push_back(sum / rows);
        }
        return profile;
    }

    // the width of the run around the profile's peak where it is at least share x peak
    int cavityPeakWidth(const std::vector<double>& profile, double share, double& peak){
        if (profile.empty()){
            peak = 0.0;
            return 0;
        }
        const size_t top = (size_t)(std::max_element(profile.begin(), profile.end()) - profile.begin());
        peak = profile[top];
        if (peak <= 0.0)
            return 0;
        size_t left = top, right = top;
        while (left > 0 && profile[left - 1] >= share * peak)
            left--;
        while (right + 1 < profile.size() && profile[right + 1] >= share * peak)
            right++;
        return (int)(right - left + 1);
    }

    // How much on - off varies down each column of the profile (the edge runs straight down it,
    // so a smooth bevel is the same in every row there): the mean of the columns' standard deviations
    double cavityColumnNoise(const CavityFrame& on, const CavityFrame& off, int cx, int y0, int y1, int half){
        double total = 0.0;
        int columns = 0;
        for (int x = cx - half; x <= cx + half; x++){
            double sum = 0.0, squares = 0.0;
            int n = 0;
            for (int y = y0; y <= y1; y++){
                const double d = cavityDelta(on, off, x, y);
                sum += d;
                squares += d * d;
                n++;
            }
            if (n < 2)
                continue;
            const double mean = sum / n;
            total += std::sqrt(std::max(0.0, squares / n - mean * mean));
            columns++;
        }
        return columns > 0 ? total / columns : 0.0;
    }

    // and across it: the mean absolute second difference of the profile (steps of a coarse kernel)
    double cavityProfileRoughness(const std::vector<double>& profile){
        if (profile.size() < 3)
            return 0.0;
        double sum = 0.0;
        for (size_t i = 1; i + 1 < profile.size(); i++)
            sum += std::abs(profile[i + 1] - 2.0 * profile[i] + profile[i - 1]);
        return sum / (double)(profile.size() - 2);
    }

    // A line detector along a row (dx = 1) or a column (dy = 1) of on - off: how far a pixel stands
    // out of the mean of its neighbours 3 pixels away on both sides, the largest over the span
    double cavityLineStrength(const CavityFrame& on, const CavityFrame& off, int x0, int y0, int dx, int dy, int count){
        double strongest = 0.0;
        for (int k = 3; k < count - 3; k++){
            const int x = x0 + k * dx, y = y0 + k * dy;
            const double centre = cavityDelta(on, off, x, y);
            const double around = 0.5 * (cavityDelta(on, off, x - 3 * dx, y - 3 * dy) + cavityDelta(on, off, x + 3 * dx, y + 3 * dy));
            strongest = std::max(strongest, std::abs(centre - around));
        }
        return strongest;
    }

    // A flat-shaded polygon of a hand-made mesh: convex, its points in order around it (either
    // way), and its outward unit normal, which every one of its vertices gets
    struct CavityPolygon {
        std::vector<Vector3> points;
        Vector3 normal;
    };

    // fills the Mesh's single submesh with the polygons, wound counter-clockwise seen from their
    // normal (the engine's front faces), with the attributes a Primitive has
    void cavityFillPolygons(Scene& scene, Entity entity, const std::vector<CavityPolygon>& polygons, bool normals = true){
        MeshComponent& mesh = scene.getComponent<MeshComponent>(entity);
        mesh.submeshes[0].primitiveType = PrimitiveType::TRIANGLES;
        mesh.numSubmeshes = 1;
        mesh.buffer.clear();
        mesh.buffer.addAttribute(AttributeType::POSITION, 3);
        mesh.buffer.addAttribute(AttributeType::TEXCOORD1, 2);
        if (normals)
            mesh.buffer.addAttribute(AttributeType::NORMAL, 3);
        mesh.buffer.addAttribute(AttributeType::COLOR, 4);
        std::vector<uint16_t> indices;
        size_t base = 0;
        for (const CavityPolygon& polygon : polygons){
            std::vector<Vector3> points = polygon.points;
            const Vector3 turn = (points[1] - points[0]).crossProduct(points[2] - points[0]);
            if (turn.dotProduct(polygon.normal) < 0.0f)
                std::reverse(points.begin(), points.end());
            for (const Vector3& point : points){
                mesh.buffer.addVector3(AttributeType::POSITION, point);
                mesh.buffer.addVector2(AttributeType::TEXCOORD1, Vector2(0.0f, 0.0f));
                if (normals)
                    mesh.buffer.addVector3(AttributeType::NORMAL, polygon.normal);
                mesh.buffer.addVector4(AttributeType::COLOR, Vector4(1.0f, 1.0f, 1.0f, 1.0f));
            }
            for (size_t k = 1; k + 1 < points.size(); k++){
                indices.push_back((uint16_t)base);
                indices.push_back((uint16_t)(base + k));
                indices.push_back((uint16_t)(base + k + 1));
            }
            base += points.size();
        }
        mesh.indices.clear();
        mesh.indices.setValues(0, mesh.indices.getAttribute(AttributeType::INDEX), indices.size(), (char*)indices.data(), sizeof(uint16_t));
        scene.getSystem<MeshSystem>()->calculateMeshAABB(mesh);
    }

    Vector3 cavityAxes(int i, float a, int j, float b, int k, float c){
        float v[3] = {0.0f, 0.0f, 0.0f};
        v[i] = a;
        v[j] = b;
        v[k] = c;
        return Vector3(v[0], v[1], v[2]);
    }

    // A cube of side 2h whose 12 edges are cut by 45-degree chamfers of width b, and its 8
    // corners by triangles: 26 flat faces
    std::vector<CavityPolygon> cavityBevelledCube(float h, float b){
        std::vector<CavityPolygon> polygons;
        const float in = h - b;
        for (int k = 0; k < 3; k++){
            const int u = (k + 1) % 3, v = (k + 2) % 3;
            for (float s : {-1.0f, 1.0f}){
                CavityPolygon face;
                face.points = {cavityAxes(k, s * h, u, in, v, in), cavityAxes(k, s * h, u, in, v, -in),
                               cavityAxes(k, s * h, u, -in, v, -in), cavityAxes(k, s * h, u, -in, v, in)};
                face.normal = cavityAxes(k, s, u, 0.0f, v, 0.0f);
                polygons.push_back(face);
            }
        }
        const float diagonal = 1.0f / std::sqrt(2.0f);
        for (int i = 0; i < 3; i++){
            for (int j = i + 1; j < 3; j++){
                const int k = 3 - i - j;
                for (float si : {-1.0f, 1.0f}){
                    for (float sj : {-1.0f, 1.0f}){
                        CavityPolygon chamfer;
                        chamfer.points = {cavityAxes(i, si * h, j, sj * in, k, in), cavityAxes(i, si * h, j, sj * in, k, -in),
                                          cavityAxes(i, si * in, j, sj * h, k, -in), cavityAxes(i, si * in, j, sj * h, k, in)};
                        chamfer.normal = cavityAxes(i, si * diagonal, j, sj * diagonal, k, 0.0f);
                        polygons.push_back(chamfer);
                    }
                }
            }
        }
        const float corner = 1.0f / std::sqrt(3.0f);
        for (float sx : {-1.0f, 1.0f}){
            for (float sy : {-1.0f, 1.0f}){
                for (float sz : {-1.0f, 1.0f}){
                    CavityPolygon triangle;
                    triangle.points = {Vector3(sx * h, sy * in, sz * in), Vector3(sx * in, sy * h, sz * in), Vector3(sx * in, sy * in, sz * h)};
                    triangle.normal = Vector3(sx * corner, sy * corner, sz * corner);
                    polygons.push_back(triangle);
                }
            }
        }
        return polygons;
    }

    // A low-poly rock: an icosahedron split once (80 faces), each vertex pushed in or out by a
    // smooth function of where it is (so a vertex shared by faces moves the same in all), flat shaded
    std::vector<CavityPolygon> cavityRock(float radius){
        const float t = (1.0f + std::sqrt(5.0f)) * 0.5f;
        std::vector<Vector3> v = {Vector3(-1, t, 0), Vector3(1, t, 0), Vector3(-1, -t, 0), Vector3(1, -t, 0),
                                  Vector3(0, -1, t), Vector3(0, 1, t), Vector3(0, -1, -t), Vector3(0, 1, -t),
                                  Vector3(t, 0, -1), Vector3(t, 0, 1), Vector3(-t, 0, -1), Vector3(-t, 0, 1)};
        for (Vector3& p : v)
            p.normalize();
        const int faces[20][3] = {{0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4},
                                  {11, 10, 2}, {10, 7, 6}, {7, 1, 8}, {3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8},
                                  {3, 8, 9}, {4, 9, 5}, {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1}};
        auto surface = [radius](Vector3 p){
            p.normalize();
            const float bump = 1.0f + 0.14f * std::sin(p.x * 7.1f + p.y * 3.3f) * std::cos(p.z * 5.7f + p.x * 1.9f);
            return p * (radius * bump);
        };
        auto middle = [](const Vector3& a, const Vector3& b){
            return (a + b) * 0.5f;
        };
        std::vector<CavityPolygon> polygons;
        auto add = [&](const Vector3& a, const Vector3& b, const Vector3& c){
            CavityPolygon triangle;
            triangle.points = {surface(a), surface(b), surface(c)};
            Vector3 normal = (triangle.points[1] - triangle.points[0]).crossProduct(triangle.points[2] - triangle.points[0]);
            normal.normalize();
            const Vector3 centroid = (triangle.points[0] + triangle.points[1] + triangle.points[2]) * (1.0f / 3.0f);
            if (normal.dotProduct(centroid) < 0.0f)
                normal = normal * -1.0f;
            triangle.normal = normal;
            polygons.push_back(triangle);
        };
        for (const auto& face : faces){
            const Vector3& a = v[face[0]];
            const Vector3& b = v[face[1]];
            const Vector3& c = v[face[2]];
            const Vector3 ab = middle(a, b), bc = middle(b, c), ca = middle(c, a);
            add(a, ab, ca);
            add(b, bc, ab);
            add(c, ca, bc);
            add(ab, bc, ca);
        }
        return polygons;
    }

    // A step seen from +z: a floor (y = 0, z 0..1), a riser facing the camera (z = 0, y 0..0.5) and
    // a top (y = 0.5, z -0.8..0), each 1.2 wide: a concave crease along (x, 0, 0) and a convex edge
    // along (x, 0.5, 0), both horizontal on the screen of a camera on the z axis
    std::vector<CavityPolygon> cavityStep(){
        const float w = 0.6f;
        return {
            {{Vector3(-w, 0.0f, 0.0f), Vector3(w, 0.0f, 0.0f), Vector3(w, 0.0f, 1.0f), Vector3(-w, 0.0f, 1.0f)}, Vector3(0.0f, 1.0f, 0.0f)},
            {{Vector3(-w, 0.0f, 0.0f), Vector3(w, 0.0f, 0.0f), Vector3(w, 0.5f, 0.0f), Vector3(-w, 0.5f, 0.0f)}, Vector3(0.0f, 0.0f, 1.0f)},
            {{Vector3(-w, 0.5f, -0.8f), Vector3(w, 0.5f, -0.8f), Vector3(w, 0.5f, 0.0f), Vector3(-w, 0.5f, 0.0f)}, Vector3(0.0f, 1.0f, 0.0f)},
        };
    }

    // the built-in Lit without lighting: one colour on every face, so only Cavity moves a pixel
    Material cavityUnlit(float r, float g, float b){
        Material material;
        material.baseColorFactor = Vector4(r, g, b, 1.0f);
        material.metallicFactor = 0.0f;
        material.roughnessFactor = 1.0f;
        material.lighting = MaterialLighting::NONE;
        return material;
    }

    Material cavityLibrary(const char* shader, float grey){
        Material material;
        material.shader = shader;
        material.metallicFactor = 0.0f;
        material.roughnessFactor = 1.0f;
        ShaderUniforms::set(material.shaderParams, "baseColor", Vector4(grey, grey, grey, 1.0f));
        return material;
    }

    PostProcessingSettings cavityOn(CavityType type){
        PostProcessingSettings settings;
        settings.cavityEnabled = true;
        settings.cavityType = type;
        return settings;
    }

    // A 4 x 4 image of one colour (a TextureData made from memory points at its pixels)
    TextureData cavitySolidImage(uint8_t r, uint8_t g, uint8_t b){
        static std::vector<uint8_t> pixels;
        pixels.clear();
        for (int i = 0; i < 16; i++)
            pixels.insert(pixels.end(), {r, g, b, 255});
        return TextureData(4, 4, (unsigned int)pixels.size(), ColorFormat::RGBA, 4, pixels.data());
    }

    // what a frame is made of (AC4): its passes in order with their colour attachments, its draws,
    // the variants its meshes drew with, the main thread's allocations in a steady frame, its pixels
    struct CavityFrameCost {
        std::vector<std::string> passes;
        uint32_t draws = 0;
        std::vector<std::string> shaders;
        uint64_t allocations = 0;
        uint64_t image = 0;     // FNV-1a of the target's pixels
    };

    std::string cavityDescribe(const CavityFrameCost& cost){
        std::ostringstream out;
        out << "draws " << cost.draws << ", allocations " << cost.allocations << ", image " << cost.image << "\n";
        for (const std::string& pass : cost.passes)
            out << "  pass " << pass << "\n";
        for (const std::string& shader : cost.shaders)
            out << "  shader " << shader << "\n";
        return out.str();
    }

    // the rock, the smooth sphere and the bevelled cube of the goldens on a floor, lit by a sun
    struct CavityShowcase {
        Primitive floor;
        Mesh rock;
        Primitive sphere;
        Mesh cube;
        Light sun;

        explicit CavityShowcase(Scene& scene): floor(&scene), rock(&scene), sphere(&scene), cube(&scene), sun(&scene){
            floor.createPlane(8.0f, 8.0f);
            floor.setMaterial(litMaterial(0.55f, 0.55f, 0.55f));
            cavityFillPolygons(scene, rock.getEntity(), cavityRock(0.55f));
            rock.setMaterial(litMaterial(0.55f, 0.45f, 0.35f));
            rock.setPosition(-1.55f, 0.48f, 0.1f);
            sphere.createSphere(0.55f, 24, 16);
            sphere.setMaterial(litMaterial(0.35f, 0.5f, 0.7f));
            sphere.setPosition(0.0f, 0.55f, 0.0f);
            cavityFillPolygons(scene, cube.getEntity(), cavityBevelledCube(0.45f, 0.08f));
            cube.setMaterial(litMaterial(0.7f, 0.6f, 0.3f));
            cube.setPosition(1.55f, 0.45f, 0.0f);
            cube.setRotation(0.0f, 30.0f, 0.0f);
            sun.setType(LightType::DIRECTIONAL);
            sun.setDirection(-0.4f, -1.0f, -0.6f);
            sun.setIntensity(1.5f);
            sun.setShadows(false);
        }

        static Material litMaterial(float r, float g, float b){
            Material material;
            material.baseColorFactor = Vector4(r, g, b, 1.0f);
            material.metallicFactor = 0.0f;
            material.roughnessFactor = 0.8f;
            return material;
        }
    };

    class CavityGpu : public ::testing::Test {
    protected:
        Scene scene;
        Camera camera{&scene};
        bool viewChanged = false;

        void SetUp() override{
            scene.setBackgroundColor(0.1f, 0.1f, 0.12f, 1.0f);
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
            frontView();
            camera.setFarClip(100.0f);
            camera.activate();
            Engine::setScene(&scene);
        }

        void TearDown() override{
            Engine::removeScene(&scene);
            if (viewChanged && GpuEnvironment::isReady())
                GpuEnvironment::resetView();
        }

        // the camera of most tests: on the z axis, a little above, looking at the unit cube's middle
        void frontView(){
            camera.setPosition(0.0f, 1.4f, 3.4f);
            camera.setTarget(0.0f, 0.5f, 0.0f);
        }

        void setView(int width, int height){
            GpuEnvironment::setView(width, height, width, height, Scaling::STRETCH);
            viewChanged = true;
        }

        RenderSystem& renderSystem(){
            return *scene.getSystem<RenderSystem>();
        }

        CavityStatus status(){
            return renderSystem().getCavityStatus();
        }

        // frames until everything is loaded and no mesh waits for a variant (turning Cavity on or
        // off may reload the meshes' depth programs), then a few more
        bool render(const std::function<bool()>& passesReady = nullptr){
            Scene* current = &scene;
            const auto settled = [current, &passesReady](){
                if (!current->getSystem<RenderSystem>()->isAllLoaded())
                    return false;
                auto meshes = current->getComponentArray<MeshComponent>();
                for (size_t i = 0; i < meshes->size(); i++){
                    const MeshComponent& mesh = meshes->getComponentFromIndex(i);
                    if (mesh.needReload || mesh.needVariantReload)
                        return false;
                }
                return !passesReady || passesReady();
            };
            const bool ready = GpuEnvironment::runFrames(settled, 600);
            if (!passesReady)
                GpuEnvironment::drawFrames(2);
            return ready && settled();
        }

        void renderWith(const PostProcessingSettings& settings){
            scene.setPostProcessing(settings);
            EXPECT_TRUE(render()) << "the scene never finished loading";
        }

        CavityFrame frameWith(const PostProcessingSettings& settings){
            renderWith(settings);
            return cavityReadTarget();
        }

        CavityFrame frameOff(){
            return frameWith(PostProcessingSettings());
        }

        // the target pixel a world point is drawn at (rows top first)
        bool project(const Vector3& world, int& x, int& y){
            const Vector4 clip = camera.getViewProjectionMatrix() * Vector4(world.x, world.y, world.z, 1.0f);
            if (clip.w <= 0.0f)
                return false;
            const float width = (float)GpuEnvironment::target().getWidth();
            const float height = (float)GpuEnvironment::target().getHeight();
            x = (int)std::lround((clip.x / clip.w * 0.5f + 0.5f) * width);
            y = (int)std::lround((1.0f - (clip.y / clip.w * 0.5f + 0.5f)) * height);
            return x >= 0 && y >= 0 && x < (int)width && y < (int)height;
        }

        // The largest change within 3 pixels of the outline of a box turned 45 degrees about y
        // (its side corners, half a diagonal from its centre), over the middle 60% of its height,
        // seen by a level camera (the corners are vertical on screen)
        double silhouetteChange(const CavityFrame& on, const CavityFrame& off, const Vector3& centre, float halfDiagonal, float halfHeight){
            double worst = 0.0;
            for (float side : {-1.0f, 1.0f}){
                int x = 0, top = 0, bottom = 0, unused = 0;
                EXPECT_TRUE(project(centre + Vector3(side * halfDiagonal, 0.6f * halfHeight, 0.0f), x, top));
                EXPECT_TRUE(project(centre + Vector3(side * halfDiagonal, -0.6f * halfHeight, 0.0f), unused, bottom));
                for (int y = top; y <= bottom; y++)
                    for (int i = -3; i <= 3; i++)
                        worst = std::max(worst, std::abs(cavityDelta(on, off, x + i, y)));
            }
            return worst;
        }

        // the drawn frame's Cavity status says it drew once
        void expectDrawn(const char* what){
            const CavityStatus drawn = status();
            EXPECT_TRUE(drawn.active) << what << ": Cavity was not drawn";
            EXPECT_EQ(drawn.draws, 1u) << what;
        }

        // #1197: over these frames, the depth/normal targets the scene made, the fewest and most
        // alive after a frame, and the frames whose status did not say Cavity was drawn
        struct CavityTargetRun {
            uint32_t created = 0;
            uint32_t fewestAlive = UINT32_MAX;
            uint32_t mostAlive = 0;
            int inactiveFrames = 0;
        };
        CavityTargetRun runCavityTargets(int frames){
            CavityTargetRun run;
            const uint32_t before = renderSystem().getSceneInputDetails().targetsCreated;
            for (int i = 0; i < frames; i++){
                GpuEnvironment::drawFrames(1);
                const uint32_t alive = renderSystem().getSceneInputDetails().targets;
                run.fewestAlive = std::min(run.fewestAlive, alive);
                run.mostAlive = std::max(run.mostAlive, alive);
                if (!status().active)
                    run.inactiveFrames++;
            }
            run.created = renderSystem().getSceneInputDetails().targetsCreated - before;
            return run;
        }

        // a still view keeps one target and reports Cavity drawn in every frame
        void expectSteadyTarget(const char* what){
            const CavityTargetRun run = runCavityTargets(60);
            EXPECT_EQ(run.created, 0u) << what << ": targets made again while the size stays";
            EXPECT_EQ(run.fewestAlive, 1u) << what;
            EXPECT_EQ(run.mostAlive, 1u) << what;
            EXPECT_EQ(run.inactiveFrames, 0) << what << ": the status did not report the drawn Cavity";
        }

        uint32_t targetsCreated(){
            return renderSystem().getSceneInputDetails().targetsCreated;
        }

        uint32_t targetsAlive(){
            return renderSystem().getSceneInputDetails().targets;
        }

        size_t cameraOrder(Entity entity){
            return scene.getComponentArray<CameraComponent>()->getIndex(entity);
        }

        // A unit cube standing on y = 0, turned 45 degrees: its front vertical edge (0, y, 0.7071)
        // runs straight down the middle of the front view's frame, between two faces in view
        static constexpr float CUBE_EDGE_Z = 0.70710678f;
        void makeFrontCube(Primitive& cube, const Material& material){
            cube.createBox(1.0f, 1.0f, 1.0f);
            cube.setPosition(0.0f, 0.5f, 0.0f);
            cube.setRotation(0.0f, 45.0f, 0.0f);
            cube.setMaterial(material);
        }

        // what Cavity did at the front cube's edge (the most brightened pixel near its middle)
        // and at the centres of its two faces in view (the larger change of the two)
        struct CubeReading {
            double ridge = 0.0;
            double faces = 0.0;
        };
        CubeReading readFrontCube(const CavityFrame& on, const CavityFrame& off){
            CubeReading reading;
            int x = 0, y = 0;
            EXPECT_TRUE(project(Vector3(0.0f, 0.5f, CUBE_EDGE_Z), x, y));
            reading.ridge = cavityWindowMax(on, off, x, y, 4);
            for (float side : {-1.0f, 1.0f}){
                EXPECT_TRUE(project(Vector3(side * 0.35355f, 0.5f, 0.35355f), x, y));
                reading.faces = std::max(reading.faces, std::abs(cavityDelta(on, off, x, y)));
            }
            return reading;
        }

        // the frame as drawn now, for AC4
        CavityFrameCost recordCost(){
            // a reader asks for the passes' details: the frames after record them
            SystemRender::getPassList(SystemRender::FRAME_STATS_FRAME, false);
            GpuEnvironment::drawFrames(2);
            uint64_t least = UINT64_MAX;
            for (int i = 0; i < 5; i++){
                testsupport::ThreadAllocationCount count;
                Engine::systemDraw();
                least = std::min(least, count.count());
            }
            CavityFrameCost cost;
            cost.allocations = testsupport::countsAllocations() ? least : 0;
            cost.draws = Engine::getFrameStats().drawCalls;
            const PassList list = SystemRender::getPassList(SystemRender::FRAME_STATS_FRAME, false);
            for (const PassRecord& pass : list.passes)
                cost.passes.push_back(std::string(pass.label) + " (" + std::to_string(pass.numColors) + " colour)");
            const CavityFrame frame = cavityReadTarget();
            uint64_t hash = 1469598103934665603ull;
            for (uint8_t byte : frame.rgba){
                hash ^= byte;
                hash *= 1099511628211ull;
            }
            cost.image = hash;
            std::set<std::string> shaders;
            auto meshes = scene.getComponentArray<MeshComponent>();
            for (size_t i = 0; i < meshes->size(); i++){
                const MeshComponent& mesh = meshes->getComponentFromIndex(i);
                for (unsigned int s = 0; s < mesh.numSubmeshes; s++){
                    shaders.insert(ShaderPool::getShaderStr(ShaderType::MESH, mesh.submeshes[s].shaderProperties));
                    if (mesh.submeshes[s].depthShaderProperties != 0)
                        shaders.insert(ShaderPool::getShaderStr(ShaderType::DEPTH, mesh.submeshes[s].depthShaderProperties));
                }
            }
            cost.shaders.assign(shaders.begin(), shaders.end());
            return cost;
        }

        // the colour attachments of the frame's sampled depth pre-pass (0 when there is none)
        int prepassColors(){
            SystemRender::getPassList(SystemRender::FRAME_STATS_FRAME, false);
            GpuEnvironment::drawFrames(2);
            const PassList list = SystemRender::getPassList(SystemRender::FRAME_STATS_FRAME, false);
            for (const PassRecord& pass : list.passes){
                if (std::string(pass.label) == "depth pre-pass")
                    return pass.numColors;
            }
            return 0;
        }

        // the showcase from above and in front, for the goldens
        void showcaseView(){
            camera.setPosition(0.0f, 2.0f, 5.2f);
            camera.setTarget(0.0f, 0.4f, 0.0f);
        }

        // AC1: the golden of the showcase with these settings, which must differ from Cavity off
        void expectShowcaseGolden(const PostProcessingSettings& settings, const char* golden){
            PostProcessingSettings off = settings;
            off.cavityEnabled = false;
            const CavityFrame without = frameWith(off);
            const CavityFrame with = frameWith(settings);
            expectDrawn(golden);
            EXPECT_GOLDEN(golden);
            const CavityDifference difference = cavityDifferenceOf(with, without);
            EXPECT_GT(difference.changed, 0.002) << golden << ": Cavity changed almost nothing (mean " << difference.meanDiff << ")";
        }
    };

    // The test step has a long right-angle crease and a flat floor. At 320 x 180 one orthographic
    // pixel spans one centimetre. The centre of the crease is more than a radius from every end.
    class CortaoGpu : public CavityGpu {
    protected:
        Light sun{&scene};
        static constexpr uint32_t VIEW = SystemRender::FRAME_STATS_FRAME;

        void SetUp() override{
            CavityGpu::SetUp();
            sun.setType(LightType::DIRECTIONAL);
            sun.setDirection(-0.4f, -1.0f, -0.6f);
            sun.setIntensity(1.0f);
            sun.setShadows(false);
            scene.setLitQuality(LitQuality::STANDARD);
        }

        void orthoView(int w, int h){
            setView(w, h);
            camera.setOrtho(-1.6f, 1.6f, -0.9f, 0.9f, 0.1f, 50.0f);
            camera.setPosition(0.0f, 2.4f, 2.4f);
            camera.setTarget(0.0f, 0.0f, 0.0f);
            scene.setSSAOMethod(SSAOMethod::CORTAO);
            scene.setSSAOEnabled(true);
            scene.setSSAORadius(0.3f);
            scene.setSSAOIntensity(1.0f);
            scene.setSSAODebug(true);
        }

        void stepView(Mesh& step, int w = 320, int h = 180){
            orthoView(w, h);
            cavityFillPolygons(scene, step.getEntity(), cavityStep());
            step.setMaterial(CavityShowcase::litMaterial(0.7f, 0.7f, 0.7f));
        }

        SSAOFrameStats ao(){
            return renderSystem().getViewSSAOStats(VIEW);
        }

        bool ready(){
            return render([this](){
                const SSAOFrameStats stats = ao();
                if (!stats.active || !stats.effective || std::string_view(stats.effective) != "cortao")
                    return false;
                // The next two settled frames record their attachments.
                SystemRender::getPassList(VIEW, false);
                return true;
            });
        }

        static PassRecord pass(const PassList& list, std::string_view name){
            for (const PassRecord& record : list.passes){
                if (record.label == name)
                    return record;
            }
            ADD_FAILURE() << "missing pass " << name;
            return {};
        }

        // Preserve the attachment's native row order, including the bottom-up GL depth convention.
        static CavityFrame rgbaOf(const PassRecord& record, int attachment = 0){
            CavityFrame frame;
            frame.width = record.width;
            frame.height = record.height;
            TextureRender source;
            const PassAttachment& color = record.colors[attachment];
            if (source.backend.createImageAliasView(color.image, color.mip, "CORTAO readback") &&
                !readTexture(source, frame.width, frame.height, frame.rgba))
                frame.rgba.clear();
            source.destroyTexture();
            return frame;
        }

        static double row(const CavityFrame& frame, int x, int y){
            double sum = 0.0;
            for (int i = -20; i <= 20; ++i)
                sum += frame.luma(x + i, y);
            return sum / 41.0;
        }

        void expectFailedDepthNormals(bool startWithClassic){
            Mesh step(&scene);
            stepView(step);
            auto active = [this](){ return renderSystem().isAllLoaded() && ao().active; };
            auto classicFrame = [&](){
                scene.setSSAOMethod(SSAOMethod::CLASSIC);
                EXPECT_TRUE(GpuEnvironment::runFrames(active));
                EXPECT_STREQ(ao().effective, "classic");
                return cavityReadTarget();
            };
            CavityFrame classic;
            if (startWithClassic){
                classic = classicFrame();
                ASSERT_TRUE(classic.valid());
                ASSERT_EQ(ao().receivers, 1u);
            }

            // Reject only the step's built-in depth program with the normals output.
            MeshShaderEnvironment environment;
            environment.cavityNormals = true;
            SubmeshShaderInputs inputs;
            inputs.normal = true;
            const uint64_t properties = RenderSystem::getSubmeshShaderVariant(environment, inputs).depthProperties;
            ShaderPool::remove(ShaderType::DEPTH, properties);
            const ShaderKey broken = ShaderPool::getShaderKey(ShaderType::DEPTH, properties);
            std::atomic<int> attempts{0};
            ShaderPool::setShaderBuilder([&](ShaderKey request){
                if (request == broken){
                    ++attempts;
                    return ShaderBuildResult({}, ResourceLoadState::Failed);
                }
                return RuntimeShaderCompiler::request(request);
            });
            struct BuilderReset{
                uint64_t properties;
                ~BuilderReset(){
                    ShaderPool::setShaderBuilder(nullptr);
                    ShaderPool::remove(ShaderType::DEPTH, properties);
                }
            } reset{properties};
            scene.setSSAOMethod(SSAOMethod::CORTAO);
            scene.setSSAOTemporal(true);
            if (startWithClassic){
                GpuEnvironment::drawFrames(1);
                EXPECT_EQ(cavityDifferenceOf(classic, cavityReadTarget()).maxDiff, 0) << "lost the loaded step on the switch";
            }
            ASSERT_TRUE(GpuEnvironment::runFrames(active));
            EXPECT_EQ(prepassColors(), 1);
            EXPECT_EQ(attempts.load(), 1);
            EXPECT_TRUE(scene.getComponent<MeshComponent>(step.getEntity()).loaded);
            EXPECT_EQ(ao().receivers, 1u);
            EXPECT_STREQ(ao().requested, "cortao");
            EXPECT_STREQ(ao().effective, "classic");
            EXPECT_STREQ(ao().reason, "fallback");
            EXPECT_STREQ(ao().normalSource, "reconstructed");
            EXPECT_FALSE(ao().historyValid);
            EXPECT_EQ(scene.getSSAOMethod(), SSAOMethod::CORTAO);
            EXPECT_TRUE(scene.isSSAOTemporal());
            const CavityFrame fallback = cavityReadTarget();
            ASSERT_TRUE(fallback.valid());
            int x = 0, y = 0;
            ASSERT_TRUE(project(Vector3(0.0f, 0.0f, 0.65f), x, y));
            EXPECT_GT(fallback.luma(x, y), fallback.luma(0, y) + CAVITY_VISIBLE) << "floor disappeared into the background";
            if (!startWithClassic)
                classic = classicFrame();
            EXPECT_EQ(cavityDifferenceOf(classic, fallback).maxDiff, 0);
            if (startWithClassic){
                // A repaired shader must reach both consumers without toggling
                // a scene setting or recompiling a broken program each frame.
                scene.setPostProcessing(cavityOn(CavityType::BOTH));
                GpuEnvironment::drawFrames(3);
                EXPECT_EQ(attempts.load(), 1);
                EXPECT_STREQ(ao().effective, "classic");
                ShaderPool::setShaderBuilder(nullptr);
                ShaderPool::remove(ShaderType::DEPTH, properties);
                ASSERT_TRUE(GpuEnvironment::runFrames([this](){
                    return ao().active && std::string_view(ao().effective) == "cortao" && status().active;
                }, 120));
                EXPECT_EQ(prepassColors(), 2);
                EXPECT_STREQ(ao().normalSource, "prepass");
                EXPECT_STREQ(status().normals, "prepass");
            }
            const LogCapture captured = LogCapture::sinceTestStart();
            EXPECT_EQ(captured.errors().size(), 1u) << captured.describeErrors();
            EXPECT_TRUE(captured.contains("Shader build failed: " + ShaderPool::getShaderStr(ShaderType::DEPTH, properties)));
        }
    };

}

// AC5: with the default settings (Both) a unit cube's convex edge is brighter than its faces, whose
// centres keep their colour; a step's inner corner is darker, its outer edge brighter. The cube's
// edge is vertical on screen and the step's are horizontal, so the left-right and the up-down taps
// both count, and a backend whose screen-up is flipped swaps the step's ridge and valley (R3)
TEST_F(CavityGpu, DefaultsBrightenCubeEdgesAndDarkenInnerCorners){
    JASPER_REQUIRE_GPU();
    Primitive cube(&scene);
    makeFrontCube(cube, cavityUnlit(0.3f, 0.3f, 0.3f));
    Mesh step(&scene);
    cavityFillPolygons(scene, step.getEntity(), cavityStep());
    step.setMaterial(cavityUnlit(0.3f, 0.3f, 0.3f));
    step.setVisible(false);

    const CavityFrame cubeOff = frameOff();
    const CavityFrame cubeOn = frameWith(cavityOn(CavityType::BOTH));
    expectDrawn("cube");
    const CubeReading reading = readFrontCube(cubeOn, cubeOff);
    EXPECT_GE(reading.ridge, CAVITY_VISIBLE) << "the cube's convex edge is not brighter";
    EXPECT_LE(reading.faces, CAVITY_NEUTRAL) << "the centre of a flat face changed";

    cube.setVisible(false);
    step.setVisible(true);
    const CavityFrame stepOff = frameOff();
    const CavityFrame stepOn = frameWith(cavityOn(CavityType::BOTH));
    expectDrawn("step");
    int x = 0, y = 0;
    ASSERT_TRUE(project(Vector3(0.0f, 0.0f, 0.0f), x, y));
    EXPECT_LE(cavityWindowMin(stepOn, stepOff, x, y, 4), -CAVITY_VISIBLE) << "the inner corner is not darker";
    ASSERT_TRUE(project(Vector3(0.0f, 0.5f, 0.0f), x, y));
    EXPECT_GE(cavityWindowMax(stepOn, stepOff, x, y, 4), CAVITY_VISIBLE) << "the step's outer edge is not brighter";
    ASSERT_TRUE(project(Vector3(0.0f, 0.25f, 0.0f), x, y));
    EXPECT_LE(std::abs(cavityDelta(stepOn, stepOff, x, y)), CAVITY_NEUTRAL) << "the riser's centre changed";
    ASSERT_TRUE(project(Vector3(0.0f, 0.0f, 0.55f), x, y));
    EXPECT_LE(std::abs(cavityDelta(stepOn, stepOff, x, y)), CAVITY_NEUTRAL) << "the floor's centre changed";
    EXPECT_NO_ENGINE_ERRORS();
}

// R3, R4: each type on its own brightens the convex edge and leaves the faces; the status reports
// the type and the World samples as drawn (the default 8, none for Screen)
TEST_F(CavityGpu, EachTypeBrightensTheEdgeAndReportsItself){
    JASPER_REQUIRE_GPU();
    Primitive cube(&scene);
    makeFrontCube(cube, cavityUnlit(0.3f, 0.3f, 0.3f));
    const CavityFrame off = frameOff();
    const struct { CavityType type; const char* name; int samples; } types[] = {
        {CavityType::SCREEN, "Screen", 0}, {CavityType::WORLD, "World", 8}, {CavityType::BOTH, "Both", 8}};
    for (const auto& c : types){
        SCOPED_TRACE(c.name);
        const CavityFrame on = frameWith(cavityOn(c.type));
        expectDrawn(c.name);
        const CavityStatus drawn = status();
        EXPECT_EQ(drawn.type, c.type);
        EXPECT_EQ(drawn.worldSamples, c.samples);
        const CubeReading reading = readFrontCube(on, off);
        EXPECT_GE(reading.ridge, CAVITY_VISIBLE);
        EXPECT_LE(reading.faces, CAVITY_NEUTRAL);
    }
    EXPECT_NO_ENGINE_ERRORS();
}

// AC2 (D4): a smooth-shaded low-poly sphere in Screen mode with SSR off (the pre-pass normals)
// shows no line along its triangle edges: along rows and columns through its middle no pixel
// stands out of its neighbours. The faceted rock beside it, flat shaded, does show its edges
// (the detector's red control, and flat meshes keep flat normals)
TEST_F(CavityGpu, SmoothSphereShowsNoTriangleEdges){
    JASPER_REQUIRE_GPU();
    camera.setPosition(0.0f, 0.0f, 5.0f);
    camera.setTarget(0.0f, 0.0f, 0.0f);
    Primitive sphere(&scene);
    sphere.createSphere(1.0f, 24, 14);
    sphere.setPosition(1.1f, 0.0f, 0.0f);
    sphere.setMaterial(cavityUnlit(0.3f, 0.3f, 0.3f));
    Mesh rock(&scene);
    cavityFillPolygons(scene, rock.getEntity(), cavityRock(0.9f));
    rock.setPosition(-1.3f, 0.0f, 0.0f);
    rock.setMaterial(cavityUnlit(0.3f, 0.3f, 0.3f));

    const CavityFrame off = frameOff();
    const CavityFrame on = frameWith(cavityOn(CavityType::SCREEN));
    expectDrawn("Screen");
    EXPECT_STREQ(status().normals, "prepass");

    // the middle of a disc of the given centre and on-screen radius, along rows and columns at
    // a quarter and a half of the radius from its centre, 60% of the chord wide
    auto strongestLine = [&](const Vector3& centre, float worldRadius){
        int cx = 0, cy = 0, ex = 0, ey = 0;
        EXPECT_TRUE(project(centre, cx, cy));
        EXPECT_TRUE(project(centre + Vector3(worldRadius, 0.0f, 0.0f), ex, ey));
        const int r = std::abs(ex - cx);
        double strongest = 0.0;
        for (float share : {-0.5f, -0.25f, 0.0f, 0.25f, 0.5f}){
            const int offset = (int)std::lround(share * r);
            const int half = (int)std::lround(0.6 * std::sqrt((double)r * r - (double)offset * offset));
            strongest = std::max(strongest, cavityLineStrength(on, off, cx - half, cy + offset, 1, 0, 2 * half + 1));
            strongest = std::max(strongest, cavityLineStrength(on, off, cx + offset, cy - half, 0, 1, 2 * half + 1));
        }
        return strongest;
    };
    const double sphereLines = strongestLine(Vector3(1.1f, 0.0f, 0.0f), 1.0f);
    const double rockLines = strongestLine(Vector3(-1.3f, 0.0f, 0.0f), 0.85f);
    std::printf("[measured] strongest line: smooth sphere %.2f, faceted rock %.2f\n", sphereLines, rockLines);
    EXPECT_LE(sphereLines, 4.0) << "the smooth sphere shows lines (its triangle edges)";
    EXPECT_GE(rockLines, 8.0) << "the faceted rock shows no lines along its edges";
    EXPECT_NO_ENGINE_ERRORS();
}

// AC3 (R3): in Screen mode no line appears where two objects meet. Both cases have other normals
// on the two sides of the boundary (the front box is turned 45 degrees, its faces against the back
// box's front): a box whose back corner touches the other box's front, and one well in front of
// it. Within 3 pixels of the front box's silhouette nothing changes; its own front edge, one mesh's
// convex edge at the same distance, still brightens (the red control)
TEST_F(CavityGpu, ScreenDrawsNoLineBetweenTouchingOrOverlappingObjects){
    JASPER_REQUIRE_GPU();
    // level with the boxes' middle: the silhouette's corners are vertical on screen
    camera.setPosition(0.0f, 0.5f, 4.0f);
    camera.setTarget(0.0f, 0.5f, 0.0f);
    Primitive back(&scene);
    back.createBox(2.4f, 1.6f, 0.4f);
    back.setPosition(0.0f, 0.5f, -0.6f);
    back.setMaterial(cavityUnlit(0.3f, 0.3f, 0.3f));
    Primitive front(&scene);
    front.createBox(0.5f, 0.5f, 0.5f);
    front.setRotation(0.0f, 45.0f, 0.0f);
    front.setMaterial(cavityUnlit(0.6f, 0.6f, 0.6f));
    const float halfDiagonal = 0.25f * std::sqrt(2.0f);

    // touching: the back corner on the back box's front (z = -0.4); then 0.8 in front of it
    const struct { const char* name; float z; } cases[] = {{"touching", -0.4f + halfDiagonal}, {"in front", 0.4f + halfDiagonal}};
    for (const auto& c : cases){
        SCOPED_TRACE(c.name);
        front.setPosition(0.0f, 0.5f, c.z);
        const CavityFrame off = frameOff();
        const CavityFrame on = frameWith(cavityOn(CavityType::SCREEN));
        expectDrawn(c.name);
        const Vector3 centre(0.0f, 0.5f, c.z);
        const double outline = silhouetteChange(on, off, centre, halfDiagonal, 0.25f);
        int x = 0, y = 0;
        ASSERT_TRUE(project(centre + Vector3(0.0f, 0.0f, halfDiagonal), x, y));
        const double ridge = cavityWindowMax(on, off, x, y, 3);
        std::printf("[measured] %s: silhouette change %.1f, front edge ridge %.1f\n", c.name, outline, ridge);
        EXPECT_LE(outline, CAVITY_NEUTRAL) << "a line where the two boxes meet";
        EXPECT_GE(ridge, CAVITY_VISIBLE) << "the front box's own edge shows no line";
    }
    EXPECT_NO_ENGINE_ERRORS();
}

// R3 (the depth-step mask): a box half a metre in front of a wall shows no line at its outline,
// whether at 15 m (a 3% depth gap) or at 5 m (10%); its own convex front edge, at the same
// distance, still shows one (the red control)
TEST_F(CavityGpu, ScreenDrawsNoLineAtASmallDepthGap){
    JASPER_REQUIRE_GPU();
    camera.setPosition(0.0f, 1.0f, 0.0f);
    camera.setTarget(0.0f, 1.0f, -10.0f);
    Primitive wall(&scene);
    wall.createWall(40.0f, 20.0f);
    wall.setMaterial(cavityUnlit(0.3f, 0.3f, 0.3f));
    Primitive box(&scene);
    box.createBox(0.6f, 0.6f, 0.6f);
    box.setRotation(0.0f, 45.0f, 0.0f);
    box.setMaterial(cavityUnlit(0.6f, 0.6f, 0.6f));
    const float halfDiagonal = 0.3f * std::sqrt(2.0f);

    for (float distance : {15.0f, 5.0f}){
        SCOPED_TRACE(distance);
        wall.setPosition(0.0f, 1.0f, -distance);
        // its side corners (the outline) half a metre in front of the wall
        const Vector3 centre(0.4f, 1.0f, -distance + 0.5f);
        box.setPosition(centre.x, centre.y, centre.z);
        const CavityFrame off = frameOff();
        const CavityFrame on = frameWith(cavityOn(CavityType::SCREEN));
        expectDrawn("depth gap");
        const double outline = silhouetteChange(on, off, centre, halfDiagonal, 0.3f);
        int x = 0, y = 0;
        ASSERT_TRUE(project(centre + Vector3(0.0f, 0.0f, halfDiagonal), x, y));
        const double ridge = cavityWindowMax(on, off, x, y, 2);
        std::printf("[measured] %.0f m: outline change %.1f, front edge ridge %.1f\n", distance, outline, ridge);
        EXPECT_LE(outline, CAVITY_NEUTRAL) << "a line at the outline of a box half a metre in front of the wall";
        EXPECT_GE(ridge, CAVITY_VISIBLE) << "the box's own convex edge shows no line";
    }
    EXPECT_NO_ENGINE_ERRORS();
}

// AC6 (R3): Screen lines keep their apparent width (their width over the frame's height) from
// 720p to 2160p; they neither vanish at 4K nor smear at 720p. Line Width 2 keeps the 720p taps
// (1.33 px) off the 1-pixel minimum
TEST_F(CavityGpu, ScreenLinesKeepTheirApparentWidthFrom720pTo2160p){
    JASPER_REQUIRE_GPU();
    Primitive cube(&scene);
    makeFrontCube(cube, cavityUnlit(0.3f, 0.3f, 0.3f));
    PostProcessingSettings settings = cavityOn(CavityType::SCREEN);
    settings.cavityScreenWidth = 2.0f;

    double apparent[2] = {0.0, 0.0};
    double peaks[2] = {0.0, 0.0};
    int widths[2] = {0, 0};
    const int heights[2] = {720, 2160};
    for (int k = 0; k < 2; k++){
        SCOPED_TRACE(heights[k]);
        setView(heights[k] * 16 / 9, heights[k]);
        const CavityFrame off = frameOff();
        const CavityFrame on = frameWith(settings);
        expectDrawn("Screen");
        int cx = 0, y0 = 0, y1 = 0, unused = 0;
        ASSERT_TRUE(project(Vector3(0.0f, 0.65f, CUBE_EDGE_Z), cx, y0));
        ASSERT_TRUE(project(Vector3(0.0f, 0.35f, CUBE_EDGE_Z), unused, y1));
        const std::vector<double> profile = cavityColumnProfile(on, off, cx, y0, y1, heights[k] / 20);
        widths[k] = cavityPeakWidth(profile, 0.5, peaks[k]);
        apparent[k] = (double)widths[k] / heights[k];
    }
    std::printf("[measured] Screen line: 720p %d px (peak %.1f), 2160p %d px (peak %.1f)\n", widths[0], peaks[0], widths[1], peaks[1]);
    EXPECT_GE(peaks[0], CAVITY_VISIBLE) << "no line at 720p";
    EXPECT_GE(peaks[1], CAVITY_VISIBLE) << "the line vanishes at 2160p";
    EXPECT_LE(widths[0], 720 / 50) << "the line smears at 720p";
    ASSERT_GT(apparent[0], 0.0);
    const double ratio = apparent[1] / apparent[0];
    EXPECT_GE(ratio, 0.6) << "the line is thinner at 2160p";
    EXPECT_LE(ratio, 1.67) << "the line is thicker at 2160p";
    EXPECT_NO_ENGINE_ERRORS();
}

// AC7 (R4): World 4, 8 and 16 samples give the same bevel width (the kernel's mean radius does not
// depend on the count), and 16 is smoother than 4: less variation down the bevel (the edge runs
// straight down the frame) and fewer steps across it. No pixel cap, so the bevel is ~20 px wide
TEST_F(CavityGpu, WorldSampleCountsKeepTheBevelWidth){
    JASPER_REQUIRE_GPU();
    Primitive cube(&scene);
    makeFrontCube(cube, cavityUnlit(0.3f, 0.3f, 0.3f));
    const CavityFrame off = frameOff();

    const int counts[3] = {4, 8, 16};
    int widths[3] = {0, 0, 0};
    double peaks[3] = {0.0, 0.0, 0.0};
    double roughness[3] = {0.0, 0.0, 0.0};
    for (int k = 0; k < 3; k++){
        SCOPED_TRACE(counts[k]);
        PostProcessingSettings settings = cavityOn(CavityType::WORLD);
        settings.cavityWorldRadius = 0.15f;
        settings.cavityMaxPixelRadius = 0.0f;
        settings.cavityWorldSamples = counts[k];
        const CavityFrame on = frameWith(settings);
        expectDrawn("World");
        EXPECT_EQ(status().worldSamples, counts[k]);
        int cx = 0, y0 = 0, y1 = 0, unused = 0;
        ASSERT_TRUE(project(Vector3(0.0f, 0.7f, CUBE_EDGE_Z), cx, y0));
        ASSERT_TRUE(project(Vector3(0.0f, 0.3f, CUBE_EDGE_Z), unused, y1));
        const int half = 60;
        const std::vector<double> profile = cavityColumnProfile(on, off, cx, y0, y1, half);
        widths[k] = cavityPeakWidth(profile, 0.5, peaks[k]);
        roughness[k] = cavityColumnNoise(on, off, cx, y0, y1, half) + cavityProfileRoughness(profile);
    }
    std::printf("[measured] World bevel width 4/8/16: %d/%d/%d px, peak %.1f/%.1f/%.1f, roughness %.2f/%.2f/%.2f\n",
                widths[0], widths[1], widths[2], peaks[0], peaks[1], peaks[2], roughness[0], roughness[1], roughness[2]);
    for (int k = 0; k < 3; k++)
        EXPECT_GE(peaks[k], CAVITY_VISIBLE) << counts[k] << " samples drew no bevel";
    const double tolerance = std::max(3.0, 0.25 * widths[1]);
    EXPECT_LE(std::abs(widths[0] - widths[1]), tolerance) << "4 samples change the bevel's width";
    EXPECT_LE(std::abs(widths[2] - widths[1]), tolerance) << "16 samples change the bevel's width";
    EXPECT_LE(roughness[2], 0.9 * roughness[0] + 0.3) << "16 samples are not smoother than 4";
    EXPECT_LE(roughness[2], roughness[1] + 0.3) << "16 samples are rougher than 8";
    EXPECT_NO_ENGINE_ERRORS();
}

// AC8: Cavity multiplies whatever the material drew: the built-in Lit, Toon, Unlit and Fake Lit
// cubes all get a brighter top-front edge (a horizontal edge: the up-down taps)
TEST_F(CavityGpu, LitToonUnlitAndLibraryShadersShowCavity){
    JASPER_REQUIRE_GPU();
    camera.setPosition(0.0f, 1.8f, 6.5f);
    camera.setTarget(0.0f, 0.5f, 0.0f);
    Light sun(&scene);
    sun.setType(LightType::DIRECTIONAL);
    sun.setDirection(-0.3f, -1.0f, -0.5f);
    sun.setIntensity(1.0f);
    sun.setShadows(false);
    Material lit = cavityUnlit(0.3f, 0.3f, 0.3f);
    lit.lighting = MaterialLighting::AUTO;
    const struct { const char* name; Material material; float x; } cubes[] = {
        {"Lit", lit, -2.4f},
        {"Toon", cavityLibrary("library:toon", 0.3f), -0.8f},
        {"Unlit", cavityLibrary("library:unlit", 0.3f), 0.8f},
        {"Fake Lit", cavityLibrary("library:fake_lit", 0.3f), 2.4f},
    };
    std::vector<std::unique_ptr<Primitive>> primitives;
    for (const auto& c : cubes){
        auto cube = std::make_unique<Primitive>(&scene);
        cube->createBox(1.0f, 1.0f, 1.0f);
        cube->setPosition(c.x, 0.5f, 0.0f);
        cube->setMaterial(c.material);
        primitives.push_back(std::move(cube));
    }
    const CavityFrame off = frameOff();
    const CavityFrame on = frameWith(cavityOn(CavityType::BOTH));
    expectDrawn("materials");
    for (const auto& c : cubes){
        int x = 0, y = 0;
        ASSERT_TRUE(project(Vector3(c.x, 1.0f, 0.5f), x, y)) << c.name;
        EXPECT_GE(cavityWindowMax(on, off, x, y, 4), CAVITY_VISIBLE) << c.name << " shows no cavity on its edge";
    }
    EXPECT_NO_ENGINE_ERRORS();
}

// AC8 (D1): what draws after Cavity keeps its pixels: an alpha-blended quad (opaque in colour) and
// a UI image over the cube's edge, and a half-transparent box over the background. The cube's
// edge still brightens where nothing covers it
TEST_F(CavityGpu, TransparentObjectsAndUIOverAnEdgeKeepTheirPixels){
    JASPER_REQUIRE_GPU();
    Primitive cube(&scene);
    makeFrontCube(cube, cavityUnlit(0.3f, 0.3f, 0.3f));

    // magenta, in the transparent queue, over the edge's upper part
    Primitive glass(&scene);
    glass.createWall(0.4f, 0.3f);
    glass.setPosition(0.0f, 0.78f, 1.2f);
    Material magenta = cavityUnlit(1.0f, 0.0f, 1.0f);
    magenta.blendMode = MaterialBlendMode::ALPHA;
    glass.setMaterial(magenta);
    glass.setTransparent(true);

    // green, a UI image over its lower part (either pivot covers the edge)
    Image hud(&scene);
    hud.setTexture("cavity-gpu-hud", cavitySolidImage(0, 255, 0));
    hud.setSize(1, 1);
    hud.setScale(0.4f);
    hud.setPosition(-0.1f, 0.15f, 1.2f);

    // cyan, half transparent, over the background beside the cube
    Primitive ghost(&scene);
    ghost.createBox(0.5f, 0.5f, 0.5f);
    ghost.setPosition(1.4f, 0.5f, 0.0f);
    Material cyan = cavityUnlit(0.0f, 0.8f, 0.8f);
    cyan.baseColorFactor.w = 0.5f;
    cyan.blendMode = MaterialBlendMode::ALPHA;
    ghost.setMaterial(cyan);
    ghost.setTransparent(true);

    const CavityFrame off = frameOff();
    const CavityFrame on = frameWith(cavityOn(CavityType::BOTH));
    expectDrawn("covered");

    int edgeX = 0, unused = 0, ghostLeft = 0;
    ASSERT_TRUE(project(Vector3(0.0f, 0.5f, CUBE_EDGE_Z), edgeX, unused));
    ASSERT_TRUE(project(Vector3(1.1f, 0.5f, 0.0f), ghostLeft, unused));
    auto isMagenta = [](const uint8_t* p){ return p[0] > 180 && p[2] > 180 && p[1] < 60; };
    auto isGreen = [](const uint8_t* p){ return p[1] > 180 && p[0] < 60 && p[2] < 60; };
    struct Region { const char* name; size_t pixels = 0; size_t overEdge = 0; double worst = 0.0; };
    Region glassRegion{"the alpha-blended quad"}, hudRegion{"the UI image"}, ghostRegion{"the half-transparent box"};
    for (int y = 1; y < off.height - 1; y++){
        for (int x = 1; x < off.width - 1; x++){
            Region* region = nullptr;
            // two pixels in from its border, so no colour mixed at its edge counts
            auto inside = [&](const std::function<bool(const uint8_t*)>& is){
                for (int j = -2; j <= 2; j++)
                    for (int i = -2; i <= 2; i++)
                        if (!is(off.at(x + i, y + j)))
                            return false;
                return true;
            };
            if (inside(isMagenta))
                region = &glassRegion;
            else if (inside(isGreen))
                region = &hudRegion;
            else if (x > ghostLeft && std::abs(off.luma(x, y) - off.luma(off.width - 1, y)) > 6.0)
                region = &ghostRegion;
            if (!region)
                continue;
            region->pixels++;
            region->overEdge += std::abs(x - edgeX) <= 2 ? 1 : 0;
            for (int c = 0; c < 3; c++)
                region->worst = std::max(region->worst, std::abs((double)on.at(x, y)[c] - (double)off.at(x, y)[c]));
        }
    }
    for (const Region* region : {&glassRegion, &hudRegion, &ghostRegion}){
        EXPECT_GT(region->pixels, 100u) << region->name << " is not in the frame";
        EXPECT_LE(region->worst, 1.0) << region->name << " changed with Cavity";
    }
    EXPECT_GT(glassRegion.overEdge, 0u) << "the quad does not cover the edge";
    EXPECT_GT(hudRegion.overEdge, 0u) << "the UI image does not cover the edge";

    // the edge between the two covers
    int x = 0, y = 0;
    ASSERT_TRUE(project(Vector3(0.0f, 0.02f, CUBE_EDGE_Z), x, y));
    int top = 0;
    ASSERT_TRUE(project(Vector3(0.0f, 0.98f, CUBE_EDGE_Z), x, top));
    double ridge = -255.0;
    for (int row = top; row <= y; row++){
        bool covered = false;
        for (int i = -3; i <= 3; i++){
            const uint8_t* p = off.at(x + i, row);
            covered = covered || isMagenta(p) || isGreen(p);
        }
        if (!covered)
            ridge = std::max(ridge, cavityWindowMax(on, off, x, row, 2));
    }
    EXPECT_GE(ridge, CAVITY_VISIBLE) << "the uncovered edge is not brighter";
    EXPECT_NO_ENGINE_ERRORS();
}

// AC8 (R6): a stencil-tested submesh (an orange quad drawn only inside a stencil mask) is not in
// the depth pre-pass; in front of the cube's edge it must not show that edge's cavity
TEST_F(CavityGpu, StencilTestedSubmeshShowsNoForeignCavity){
    JASPER_REQUIRE_GPU();
    Primitive cube(&scene);
    makeFrontCube(cube, cavityUnlit(0.3f, 0.3f, 0.3f));

    // the mask (stencil 16, no colour or depth), drawn first
    Primitive mask(&scene);
    mask.createWall(0.9f, 0.9f);
    mask.setPosition(0.0f, 0.5f, 1.25f);
    Material maskMaterial;
    maskMaterial.shader = "library:stencil_mask";
    maskMaterial.sortPriority = -1;
    mask.setMaterial(maskMaterial);

    // the reader: "visible inside the mask", flat, facing the camera, over the edge's middle
    Primitive reader(&scene);
    reader.createWall(0.5f, 0.5f);
    reader.setPosition(0.0f, 0.5f, 1.3f);
    Material readerMaterial = cavityUnlit(0.9f, 0.5f, 0.1f);
    readerMaterial.stencil.compare = MaterialStencilCompare::EQUAL;
    readerMaterial.stencil.ref = 16;
    readerMaterial.stencil.readMask = 0xF0;
    readerMaterial.stencil.writeMask = 0;
    readerMaterial.sortPriority = 1;
    reader.setMaterial(readerMaterial);

    const CavityFrame off = frameOff();
    const CavityFrame on = frameWith(cavityOn(CavityType::BOTH));
    expectDrawn("stencil");
    ASSERT_TRUE(scene.getComponent<MeshComponent>(reader.getEntity()).submeshes[0].stencilTested)
        << "the reader is not stencil tested";

    int left = 0, top = 0, right = 0, bottom = 0;
    ASSERT_TRUE(project(Vector3(-0.25f, 0.75f, 1.3f), left, top));
    ASSERT_TRUE(project(Vector3(0.25f, 0.25f, 1.3f), right, bottom));
    size_t orange = 0;
    double worst = 0.0;
    // inside it by more than the World bevel's 8-pixel cap, so its own silhouette does not count
    const int inset = 12;
    for (int y = top + inset; y <= bottom - inset; y++){
        for (int x = left + inset; x <= right - inset; x++){
            const uint8_t* p = off.at(x, y);
            orange += (p[0] > p[2] + 80) ? 1 : 0;
            worst = std::max(worst, std::abs(cavityDelta(on, off, x, y)));
        }
    }
    EXPECT_GT(orange, (size_t)((right - left - 2 * inset) * (bottom - top - 2 * inset) * 9 / 10)) << "the reader is not drawn inside the mask";
    EXPECT_LE(worst, 3.0) << "the stencil-tested quad shows the cavity of the edge behind it";

    // the edge above and below it still brightens
    int x = 0, y = 0, high = 0;
    ASSERT_TRUE(project(Vector3(0.0f, 0.04f, CUBE_EDGE_Z), x, y));
    ASSERT_TRUE(project(Vector3(0.0f, 0.96f, CUBE_EDGE_Z), x, high));
    double ridge = -255.0;
    for (int row = high; row <= y; row++){
        if (row >= top - inset && row <= bottom + inset)
            continue;
        ridge = std::max(ridge, cavityWindowMax(on, off, x, row, 2));
    }
    EXPECT_GE(ridge, CAVITY_VISIBLE) << "the edge outside the quad is not brighter";
    EXPECT_NO_ENGINE_ERRORS();
}

// AC8 (R2): a mesh whose depth program is a project's fork of depth.frag from before Cavity (no
// normals output) gets neutral or depth-rebuilt cavity, never garbage: its faces stay, nothing of
// it goes dark (a convex cube has no valley) or black, and the fork compiles and draws the pre-pass
TEST_F(CavityGpu, ForkedDepthShaderGetsNoGarbage){
    JASPER_REQUIRE_GPU();
    Primitive cube(&scene);
    makeFrontCube(cube, cavityUnlit(0.45f, 0.45f, 0.45f));
    cube.setCustomDepthShader("cavity/forked_depth");

    const CavityFrame off = frameOff();
    const CavityFrame on = frameWith(cavityOn(CavityType::BOTH));
    expectDrawn("forked depth");
    EXPECT_NE(scene.getComponent<MeshComponent>(cube.getEntity()).submeshes[0].customDepthShaderId, 0)
        << "the pre-pass does not draw the cube with its fork";
    const CubeReading reading = readFrontCube(on, off);
    EXPECT_LE(reading.faces, 3.0) << "the faces of the forked mesh changed";

    const double background = off.luma(0, 0);
    size_t pixels = 0, darkened = 0, black = 0;
    for (int y = 0; y < off.height; y++){
        for (int x = 0; x < off.width; x++){
            if (std::abs(off.luma(x, y) - background) < 10.0)
                continue;
            pixels++;
            darkened += cavityDelta(on, off, x, y) < -16.0 ? 1 : 0;
            black += on.luma(x, y) < 8.0 ? 1 : 0;
        }
    }
    ASSERT_GT(pixels, 1000u) << "the cube is not in the frame";
    EXPECT_LE((double)darkened / (double)pixels, 0.01) << darkened << " of " << pixels << " pixels of a convex mesh went dark";
    EXPECT_EQ(black, 0u) << "black pixels on the forked mesh";
    EXPECT_NO_ENGINE_ERRORS();
}

// R2, AC8: with SSR on Cavity reads the G-buffer's normals with its depth; its factor (the debug
// view, R8) is the one the pre-pass normals give with SSR off, to the encoding's precision
TEST_F(CavityGpu, SsrGBufferNormalsMatchThePrepassNormals){
    JASPER_REQUIRE_GPU();
    Primitive cube(&scene);
    makeFrontCube(cube, cavityUnlit(0.3f, 0.3f, 0.3f));
    PostProcessingSettings debug = cavityOn(CavityType::BOTH);
    debug.cavityDebug = true;

    const CavityFrame prepass = frameWith(debug);
    expectDrawn("SSR off");
    EXPECT_STREQ(status().normals, "prepass");

    scene.setSSREnabled(true);
    const CavityFrame gbuffer = frameWith(debug);
    expectDrawn("SSR on");
    EXPECT_STREQ(status().normals, "gbuffer");
    EXPECT_FALSE(status().addedPrepass) << "SSR's G-buffer is the depth, no pre-pass is needed";
    const CavityDifference difference = cavityDifferenceOf(gbuffer, prepass);
    EXPECT_LE(difference.maxDiff, 8) << "the two normal sources give another factor (mean " << difference.meanDiff << ")";
    EXPECT_LE(difference.meanDiff, 0.5);

    int x = 0, y = 0, fx = 0, fy = 0;
    ASSERT_TRUE(project(Vector3(0.0f, 0.5f, CUBE_EDGE_Z), x, y));
    ASSERT_TRUE(project(Vector3(0.35355f, 0.5f, 0.35355f), fx, fy));
    double edge = 0.0;
    for (int j = -4; j <= 4; j++)
        for (int i = -4; i <= 4; i++)
            edge = std::max(edge, gbuffer.luma(x + i, y + j));
    EXPECT_GE(edge - gbuffer.luma(fx, fy), CAVITY_VISIBLE) << "no ridge from the G-buffer's normals";
    EXPECT_NO_ENGINE_ERRORS();
}

// R2, AC8: with SSR on, a visible mesh whose library depth program displaces it (Spin and Bob:
// the engine refuses the G-buffer's depth then) sends Cavity to the pre-pass for depth and normals
// both; hidden, Cavity reads the G-buffer again. Its motion is held still, so the frame is the
// one SSR off draws
TEST_F(CavityGpu, DisplacingLibraryShaderMovesCavityToThePrepassNormals){
    JASPER_REQUIRE_GPU();
    Primitive cube(&scene);
    makeFrontCube(cube, cavityUnlit(0.3f, 0.3f, 0.3f));
    Primitive pickup(&scene);
    pickup.createBox(0.5f, 0.5f, 0.5f);
    pickup.setPosition(1.3f, 0.25f, 0.0f);
    Material spin;
    spin.shader = "library:spin_bob";
    ShaderUniforms::set(spin.shaderParams, "baseColor", Vector4(0.3f, 0.3f, 0.3f, 1.0f));
    ShaderUniforms::set(spin.shaderParams, "spinSpeed", Vector4(0.0f, 0.0f, 0.0f, 0.0f));
    ShaderUniforms::set(spin.shaderParams, "bobHeight", Vector4(0.0f, 0.0f, 0.0f, 0.0f));
    ShaderUniforms::set(spin.shaderParams, "phaseVariation", Vector4(0.0f, 0.0f, 0.0f, 0.0f));
    pickup.setMaterial(spin);
    PostProcessingSettings debug = cavityOn(CavityType::BOTH);
    debug.cavityDebug = true;

    const CavityFrame without = frameWith(debug);
    EXPECT_STREQ(status().normals, "prepass");

    scene.setSSREnabled(true);
    const CavityFrame refused = frameWith(debug);
    expectDrawn("refused G-buffer depth");
    EXPECT_STREQ(status().normals, "prepass") << "Cavity read the G-buffer's normals with the pre-pass's depth";
    const CavityDifference difference = cavityDifferenceOf(refused, without);
    EXPECT_LE(difference.maxDiff, 8) << "mean " << difference.meanDiff;
    EXPECT_LE(difference.meanDiff, 0.5);

    pickup.setVisible(false);
    frameWith(debug);
    expectDrawn("pickup hidden");
    EXPECT_STREQ(status().normals, "gbuffer");
    EXPECT_NO_ENGINE_ERRORS();
}

// R4, AC1: an orthographic camera gets the same ridges from both types and keeps the faces
TEST_F(CavityGpu, WorksWithAnOrthographicCamera){
    JASPER_REQUIRE_GPU();
    const float aspect = (float)GpuEnvironment::target().getWidth() / (float)GpuEnvironment::target().getHeight();
    camera.setOrtho(-1.2f * aspect, 1.2f * aspect, -1.2f, 1.2f, 0.1f, 50.0f);
    frontView();
    Primitive cube(&scene);
    makeFrontCube(cube, cavityUnlit(0.3f, 0.3f, 0.3f));
    const CavityFrame off = frameOff();
    for (CavityType type : {CavityType::SCREEN, CavityType::WORLD}){
        SCOPED_TRACE(type == CavityType::SCREEN ? "Screen" : "World");
        const CavityFrame on = frameWith(cavityOn(type));
        expectDrawn("orthographic");
        const CubeReading reading = readFrontCube(on, off);
        EXPECT_GE(reading.ridge, CAVITY_VISIBLE);
        EXPECT_LE(reading.faces, CAVITY_NEUTRAL);
    }
    EXPECT_NO_ENGINE_ERRORS();
}

// AC1 (spec section 3: the colour pass is the only multisampled one): MSAA 4x multiplies as one
// sample does: the cube's ridge, the step's crease and a tilted cube (sloped faces: depth varies
// across a pixel's samples) brighten and darken as much as without MSAA, and the faces stay
TEST_F(CavityGpu, WorksWithMsaa4x){
    JASPER_REQUIRE_GPU();
    Primitive cube(&scene);
    makeFrontCube(cube, cavityUnlit(0.3f, 0.3f, 0.3f));
    Mesh step(&scene);
    cavityFillPolygons(scene, step.getEntity(), cavityStep());
    step.setMaterial(cavityUnlit(0.3f, 0.3f, 0.3f));
    Primitive tilted(&scene);
    tilted.createBox(1.0f, 1.0f, 1.0f);
    tilted.setPosition(0.0f, 0.6f, 0.0f);
    tilted.setRotation(30.0f, 45.0f, 0.0f);
    tilted.setMaterial(cavityUnlit(0.3f, 0.3f, 0.3f));

    struct Reading {
        double ridge = 0.0, faces = 0.0, crease = 0.0;
        CavityEnergy cube, tilted;
    };
    auto measure = [&](int samples){
        Reading reading;
        PostProcessingSettings off;
        off.msaaSamples = samples;
        PostProcessingSettings on = cavityOn(CavityType::BOTH);
        on.msaaSamples = samples;
        cube.setVisible(true);
        step.setVisible(false);
        tilted.setVisible(false);
        CavityFrame without = frameWith(off);
        CavityFrame with = frameWith(on);
        expectDrawn("cube");
        const CubeReading cubeReading = readFrontCube(with, without);
        reading.ridge = cubeReading.ridge;
        reading.faces = cubeReading.faces;
        reading.cube = cavityEnergyOf(with, without);
        cube.setVisible(false);
        step.setVisible(true);
        without = frameWith(off);
        with = frameWith(on);
        expectDrawn("step");
        int x = 0, y = 0;
        EXPECT_TRUE(project(Vector3(0.0f, 0.0f, 0.0f), x, y));
        reading.crease = cavityWindowMin(with, without, x, y, 4);
        step.setVisible(false);
        tilted.setVisible(true);
        without = frameWith(off);
        with = frameWith(on);
        expectDrawn("tilted");
        reading.tilted = cavityEnergyOf(with, without);
        return reading;
    };
    const Reading one = measure(1);
    const Reading four = measure(4);
    std::printf("[measured] ridge %.1f / %.1f, crease %.1f / %.1f, cube light %.0f / %.0f dark %.0f / %.0f, "
                "tilted light %.0f / %.0f dark %.0f / %.0f (1 sample / MSAA 4x)\n",
                one.ridge, four.ridge, one.crease, four.crease, one.cube.light, four.cube.light, one.cube.dark, four.cube.dark,
                one.tilted.light, four.tilted.light, one.tilted.dark, four.tilted.dark);
    EXPECT_GE(one.ridge, CAVITY_VISIBLE);
    EXPECT_LE(four.faces, CAVITY_NEUTRAL);
    // a level of 255 or a tenth, whichever is more: what a resolve's rounding and the
    // silhouettes' coverage may move
    auto similar = [](double a, double b){ return std::abs(a - b) <= std::max(3.0, 0.1 * std::abs(b)); };
    EXPECT_TRUE(similar(four.ridge, one.ridge)) << "the ridge with MSAA 4x: " << four.ridge << ", without: " << one.ridge;
    EXPECT_TRUE(similar(four.crease, one.crease)) << "the crease with MSAA 4x: " << four.crease << ", without: " << one.crease;
    // the whole frame's brightening and darkening (levels times pixels)
    auto similarEnergy = [](double a, double b){ return std::abs(a - b) <= 0.12 * std::abs(b) + 50.0; };
    EXPECT_TRUE(similarEnergy(four.cube.light, one.cube.light)) << "cube brightening " << four.cube.light << " vs " << one.cube.light;
    EXPECT_TRUE(similarEnergy(four.tilted.light, one.tilted.light)) << "tilted cube brightening " << four.tilted.light << " vs " << one.tilted.light;
    EXPECT_TRUE(similarEnergy(four.tilted.dark, one.tilted.dark)) << "tilted cube darkening " << four.tilted.dark << " vs " << one.tilted.dark;
    EXPECT_NO_ENGINE_ERRORS();
}

// R8: the debug view shows the factor alone as grey, 0.5 (128) neutral: a red cube's face centre
// is neutral grey, its edge lighter; the step's crease darker
TEST_F(CavityGpu, DebugViewShowsTheFactorAsGrey){
    JASPER_REQUIRE_GPU();
    Primitive cube(&scene);
    makeFrontCube(cube, cavityUnlit(0.8f, 0.1f, 0.1f));
    PostProcessingSettings debug = cavityOn(CavityType::BOTH);
    debug.cavityDebug = true;
    const CavityFrame frame = frameWith(debug);
    expectDrawn("debug");

    int x = 0, y = 0;
    ASSERT_TRUE(project(Vector3(0.35355f, 0.5f, 0.35355f), x, y));
    const uint8_t* face = frame.at(x, y);
    EXPECT_LE(std::abs((int)face[0] - (int)face[1]), 3) << "the face shows its colour, not the factor";
    EXPECT_LE(std::abs((int)face[1] - (int)face[2]), 3);
    EXPECT_NEAR(frame.luma(x, y), 128.0, 4.0) << "a flat face's factor is not neutral grey";
    ASSERT_TRUE(project(Vector3(0.0f, 0.5f, CUBE_EDGE_Z), x, y));
    double edge = 0.0;
    for (int j = -4; j <= 4; j++)
        for (int i = -4; i <= 4; i++)
            edge = std::max(edge, frame.luma(x + i, y + j));
    EXPECT_GE(edge, 128.0 + CAVITY_VISIBLE) << "the edge's factor is not above neutral";

    cube.setVisible(false);
    Mesh step(&scene);
    cavityFillPolygons(scene, step.getEntity(), cavityStep());
    step.setMaterial(cavityUnlit(0.8f, 0.1f, 0.1f));
    const CavityFrame crease = frameWith(debug);
    ASSERT_TRUE(project(Vector3(0.0f, 0.0f, 0.0f), x, y));
    double darkest = 255.0;
    for (int j = -4; j <= 4; j++)
        for (int i = -4; i <= 4; i++)
            darkest = std::min(darkest, crease.luma(x + i, y + j));
    EXPECT_LE(darkest, 128.0 - CAVITY_VISIBLE) << "the crease's factor is not below neutral";
    EXPECT_NO_ENGINE_ERRORS();
}

// Agent UX (get_post_processing_status): the status says what the last frame drew, where the
// normals came from and whether Cavity alone asked for the sampled depth pre-pass
TEST_F(CavityGpu, StatusReportsWhatWasDrawn){
    JASPER_REQUIRE_GPU();
    Primitive cube(&scene);
    makeFrontCube(cube, cavityUnlit(0.3f, 0.3f, 0.3f));

    frameOff();
    CavityStatus drawn = status();
    EXPECT_FALSE(drawn.active);
    EXPECT_EQ(drawn.draws, 0u);
    EXPECT_EQ(drawn.worldSamples, 0);
    EXPECT_STREQ(drawn.normals, "none");
    EXPECT_FALSE(drawn.addedPrepass);

    frameWith(cavityOn(CavityType::SCREEN));
    drawn = status();
    EXPECT_TRUE(drawn.active);
    EXPECT_EQ(drawn.draws, 1u);
    EXPECT_EQ(drawn.type, CavityType::SCREEN);
    EXPECT_EQ(drawn.worldSamples, 0);
    EXPECT_STREQ(drawn.normals, "prepass");
    EXPECT_TRUE(drawn.addedPrepass) << "nothing else asked for the pre-pass";

    PostProcessingSettings world = cavityOn(CavityType::WORLD);
    world.cavityWorldSamples = 16;
    frameWith(world);
    drawn = status();
    EXPECT_EQ(drawn.type, CavityType::WORLD);
    EXPECT_EQ(drawn.worldSamples, 16);

    PostProcessingSettings both = cavityOn(CavityType::BOTH);
    both.cavityWorldSamples = 4;
    frameWith(both);
    drawn = status();
    EXPECT_EQ(drawn.type, CavityType::BOTH);
    EXPECT_EQ(drawn.worldSamples, 4);

    // SSAO's pre-pass is there anyway: Cavity adds its normals, not the pass
    scene.setSSAOEnabled(true);
    frameWith(both);
    drawn = status();
    EXPECT_STREQ(drawn.normals, "prepass");
    EXPECT_FALSE(drawn.addedPrepass) << "SSAO already asked for the pre-pass";
    scene.setSSAOEnabled(false);

    // SSR's G-buffer: no pre-pass at all
    scene.setSSREnabled(true);
    frameWith(both);
    drawn = status();
    EXPECT_STREQ(drawn.normals, "gbuffer");
    EXPECT_FALSE(drawn.addedPrepass);
    EXPECT_EQ(prepassColors(), 0) << "a depth pre-pass while Cavity reads SSR's G-buffer";
    EXPECT_NO_ENGINE_ERRORS();
}

// AC4: off costs nothing. Fields set but Cavity disabled draw the frame of default settings (its
// passes and their attachments, draws, variants, allocations, pixels); on, it adds the pre-pass
// with a normals attachment and its draw; off again, the frame is the default one once more
TEST_F(CavityGpu, DisabledCostsNothing){
    JASPER_REQUIRE_GPU();
    showcaseView();
    CavityShowcase showcase(scene);

    frameOff();
    const CavityFrameCost baseline = recordCost();
    std::printf("[S100] the frame with default settings:\n%s", cavityDescribe(baseline).c_str());
    ASSERT_FALSE(baseline.passes.empty()) << "no pass was recorded for the frame";
    ASSERT_GT(baseline.draws, 0u);

    PostProcessingSettings disabled;
    disabled.cavityEnabled = false;
    disabled.cavityType = CavityType::WORLD;
    disabled.cavityWorldSamples = 16;
    disabled.cavityWorldRadius = 2.0f;
    disabled.cavityMaxPixelRadius = 0.0f;
    disabled.cavityScreenWidth = 4.0f;
    disabled.cavityDebug = true;
    frameWith(disabled);
    const CavityFrameCost set = recordCost();
    EXPECT_EQ(set.passes, baseline.passes) << cavityDescribe(set);
    EXPECT_EQ(set.draws, baseline.draws);
    EXPECT_EQ(set.shaders, baseline.shaders) << cavityDescribe(set);
    EXPECT_EQ(set.image, baseline.image) << "other pixels with Cavity's fields set but disabled";
    if (testsupport::countsAllocations()){
        EXPECT_LE(set.allocations, baseline.allocations);
    }
    EXPECT_FALSE(status().active);
    EXPECT_EQ(status().draws, 0u);

    frameWith(cavityOn(CavityType::BOTH));
    const CavityFrameCost on = recordCost();
    expectDrawn("on");
    EXPECT_TRUE(status().addedPrepass);
    EXPECT_EQ(prepassColors(), 2) << "the pre-pass has no normals attachment\n" << cavityDescribe(on);
    EXPECT_GT(on.draws, baseline.draws);
    EXPECT_NE(on.image, baseline.image);

    frameOff();
    const CavityFrameCost again = recordCost();
    EXPECT_EQ(again.passes, baseline.passes) << cavityDescribe(again);
    EXPECT_EQ(again.draws, baseline.draws);
    EXPECT_EQ(again.image, baseline.image) << "Cavity left something behind when turned off";
    EXPECT_FALSE(status().active);
    EXPECT_EQ(status().draws, 0u);
    EXPECT_FALSE(status().addedPrepass);
    EXPECT_STREQ(status().normals, "none");
    EXPECT_NO_ENGINE_ERRORS();
}

// AC4, R2: with SSAO asking for the pre-pass, Cavity off leaves it as it was (one colour
// attachment, the depth); on, the same pass gains the normals attachment
TEST_F(CavityGpu, PrepassGainsTheNormalsAttachmentOnlyWithCavity){
    JASPER_REQUIRE_GPU();
    Primitive cube(&scene);
    makeFrontCube(cube, cavityUnlit(0.3f, 0.3f, 0.3f));
    scene.setSSAOEnabled(true);
    frameOff();
    EXPECT_EQ(prepassColors(), 1);
    frameWith(cavityOn(CavityType::SCREEN));
    expectDrawn("SSAO");
    EXPECT_EQ(prepassColors(), 2);
    frameOff();
    EXPECT_EQ(prepassColors(), 1) << "the normals attachment stayed after Cavity was turned off";
    EXPECT_NO_ENGINE_ERRORS();
}

// #1197: a scene camera rendering to a texture shares its view with the display's UI-only pass
// (the default camera, drawn after it here). That pass must neither free the depth/normal target
// the camera's pass drew nor overwrite its status: one target while the size stays, freed when
// Cavity goes off, the size changes or the camera is disabled. Off, nothing is ever made. A camera
// drawing to the display is the control.
TEST_F(CavityGpu, TextureSceneCameraKeepsItsTargetBesideTheDisplaysUiPass){
    JASPER_REQUIRE_GPU();
    Primitive cube(&scene);
    makeFrontCube(cube, cavityUnlit(0.3f, 0.3f, 0.3f));

    renderWith(cavityOn(CavityType::BOTH));
    expectDrawn("display camera");
    expectSteadyTarget("display camera");
    renderWith(PostProcessingSettings());
    EXPECT_EQ(targetsAlive(), 0u) << "display camera: the target stayed after Cavity was turned off";

    camera.setRenderToTexture(true);
    camera.setFramebufferSize(320, 180);
    renderWith(PostProcessingSettings());
    const Entity display = scene.getDisplayCamera();
    ASSERT_NE(display, camera.getEntity());
    ASSERT_EQ(scene.getFrameCamera(), camera.getEntity());
    ASSERT_LT(cameraOrder(camera.getEntity()), cameraOrder(display)) << "the UI-only pass must draw after the texture's";
    const uint32_t beforeTexture = targetsCreated();
    const CavityTargetRun off = runCavityTargets(30);
    EXPECT_EQ(off.created, 0u) << "Cavity off made a target";
    EXPECT_EQ(off.mostAlive, 0u);
    EXPECT_EQ(off.inactiveFrames, 30);

    renderWith(cavityOn(CavityType::BOTH));
    expectDrawn("texture camera");
    expectSteadyTarget("texture camera, UI-only pass after it");
    EXPECT_EQ(targetsCreated() - beforeTexture, 1u) << "the texture camera made its target more than once";

    // Cavity off frees it, on again makes one
    renderWith(PostProcessingSettings());
    EXPECT_EQ(targetsAlive(), 0u) << "the target stayed after Cavity was turned off";
    EXPECT_FALSE(status().active);
    renderWith(cavityOn(CavityType::BOTH));
    expectSteadyTarget("Cavity on again");

    // a new size: one target of it, the old one freed while unused
    const uint32_t beforeResize = targetsCreated();
    camera.setFramebufferSize(256, 144);
    GpuEnvironment::drawFrames(3);
    EXPECT_TRUE(GpuEnvironment::runFrames([this](){ return targetsAlive() == 1u; }, 400))
        << "the target of the old size was never freed (" << targetsAlive() << " alive)";
    EXPECT_EQ(targetsCreated() - beforeResize, 1u);
    expectSteadyTarget("resized");

    // a disabled camera draws nothing: its target goes, the status says so
    camera.setEnabled(false);
    GpuEnvironment::drawFrames(2);
    EXPECT_EQ(targetsAlive(), 0u) << "the disabled camera's target stayed";
    EXPECT_FALSE(status().active);
    const CavityTargetRun disabled = runCavityTargets(10);
    EXPECT_EQ(disabled.created, 0u);
    EXPECT_EQ(disabled.mostAlive, 0u);
    camera.setEnabled(true);
    renderWith(cavityOn(CavityType::BOTH));
    expectSteadyTarget("enabled again");
    EXPECT_NO_ENGINE_ERRORS();
}

// #1197: the display's UI-only pass drawn BEFORE the texture camera's (the default camera made
// first, the scene switched to a texture camera made after it): the same single target. And the
// scene's camera being the default camera itself (no second pass) is the control.
TEST_F(CavityGpu, TextureSceneCameraKeepsItsTargetInEitherCameraOrder){
    JASPER_REQUIRE_GPU();
    Primitive cube(&scene);
    makeFrontCube(cube, cavityUnlit(0.3f, 0.3f, 0.3f));
    camera.setRenderToTexture(true);
    camera.setFramebufferSize(320, 180);
    const Entity display = scene.getDisplayCamera();
    ASSERT_NE(display, camera.getEntity());

    Camera monitor(&scene);
    monitor.setType(CameraType::CAMERA_PERSPECTIVE);
    monitor.setPosition(0.0f, 1.4f, 3.4f);
    monitor.setTarget(0.0f, 0.5f, 0.0f);
    monitor.setFarClip(100.0f);
    monitor.setRenderToTexture(true);
    monitor.setFramebufferSize(320, 180);
    // (switchCamera keeps the default camera; the fixture's camera stays out of the frame)
    scene.switchCamera(monitor.getEntity());
    camera.setEnabled(false);
    ASSERT_EQ(scene.getDisplayCamera(), display);
    ASSERT_EQ(scene.getFrameCamera(), monitor.getEntity());
    ASSERT_LT(cameraOrder(display), cameraOrder(monitor.getEntity())) << "the UI-only pass must draw before the texture's";
    renderWith(cavityOn(CavityType::BOTH));
    expectDrawn("UI-only pass before");
    expectSteadyTarget("texture camera, UI-only pass before it");

    // the default camera itself rendering to the texture: frame and display camera are one
    Camera own(&scene, display);
    own.setType(CameraType::CAMERA_PERSPECTIVE);
    own.setPerspective(50.0f, 16.0f / 9.0f, 0.1f, 100.0f);
    own.setDepthTest(true);
    own.setTransparentSort(true);
    own.setPosition(0.0f, 1.4f, 3.4f);
    own.setTarget(0.0f, 0.5f, 0.0f);
    own.setRenderToTexture(true);
    own.setFramebufferSize(320, 180);
    scene.switchCamera(display);
    monitor.setEnabled(false);
    ASSERT_EQ(scene.getFrameCamera(), display);
    ASSERT_EQ(scene.getDisplayCamera(), display);
    renderWith(cavityOn(CavityType::BOTH));
    expectDrawn("one camera");
    expectSteadyTarget("the default camera rendering to the texture");
    EXPECT_NO_ENGINE_ERRORS();
}

// #1197: the texture camera's scene as a layer between an empty base scene and a UI layer that
// shows its texture, the UI layer above or below it: one target either way. A removed layer keeps
// its target for RenderSystem::UNDRAWN_RELEASE_FRAMES drawn frames (added back within them, it
// makes nothing again), then gives it back; its camera's texture, still shown by the UI layer,
// keeps the last frame, and the layer added back draws the same picture with one new target.
TEST_F(CavityGpu, TextureSceneLayerKeepsItsTargetUnderOrOverTheUiLayer){
    JASPER_REQUIRE_GPU();
    Primitive cube(&scene);
    makeFrontCube(cube, cavityUnlit(0.3f, 0.3f, 0.3f));
    camera.setRenderToTexture(true);
    camera.setFramebufferSize(320, 180);
    Scene base;
    Scene overlay;
    Image picture(&overlay);
    picture.setTexture(camera.getFramebuffer());
    picture.setSize(320, 180);
    struct LayersRestore {
        Scene* base;
        Scene* overlay;
        ~LayersRestore(){
            Engine::removeScene(overlay);
            Engine::removeScene(base);
        }
    } restore{&base, &overlay};
    scene.setPostProcessing(cavityOn(CavityType::BOTH));

    for (bool overlayFirst : {false, true}){
        Engine::removeScene(&overlay);
        Engine::removeScene(&scene);
        Engine::setScene(&base);
        if (overlayFirst){
            Engine::addSceneLayer(&overlay);
            Engine::addSceneLayer(&scene);
        }else{
            Engine::addSceneLayer(&scene);
            Engine::addSceneLayer(&overlay);
        }
        const char* what = overlayFirst ? "texture layer over the UI layer" : "texture layer under the UI layer";
        ASSERT_TRUE(render()) << what;
        expectDrawn(what);
        expectSteadyTarget(what);
    }

    const uint32_t made = targetsCreated();
    const uint32_t keep = RenderSystem::UNDRAWN_RELEASE_FRAMES;
    // removed and added back within the threshold: nothing made again
    Engine::removeScene(&scene);
    GpuEnvironment::drawFrames((int)keep - 1);
    EXPECT_EQ(targetsAlive(), 1u) << "a layer removed for less than the threshold lost its target";
    EXPECT_EQ(renderSystem().getSceneInputDetails().undrawnReleases, 0u);
    Engine::addSceneLayer(&scene);
    ASSERT_TRUE(render());
    EXPECT_EQ(targetsCreated(), made) << "the layer added back within the threshold made a new target";
    expectSteadyTarget("layer added back within the threshold");

    // removed for longer: the target goes at the threshold, not before; the texture stays
    ASSERT_NE(camera.getFramebuffer(), nullptr);
    const CavityFrame shown = cavityReadTarget(*camera.getFramebuffer());
    ASSERT_TRUE(shown.valid());
    const uint32_t viewTargets = renderSystem().getSceneInputDetails().viewTargets;
    Engine::removeScene(&scene);
    GpuEnvironment::drawFrames((int)keep - 1);
    EXPECT_EQ(targetsAlive(), 1u) << "the target went before the threshold";
    EXPECT_EQ(renderSystem().getSceneInputDetails().viewTargets, viewTargets);
    GpuEnvironment::drawFrames(1);
    EXPECT_EQ(targetsAlive(), 0u) << "a layer removed for the threshold kept its target";
    EXPECT_EQ(renderSystem().getSceneInputDetails().undrawnReleases, 1u);
    EXPECT_EQ(renderSystem().getSceneInputDetails().viewTargets, 0u);
    ASSERT_TRUE(camera.getFramebuffer()->isCreated()) << "the camera's texture, still shown, was released";
    EXPECT_EQ(cavityDifferenceOf(shown, cavityReadTarget(*camera.getFramebuffer())).maxDiff, 0)
        << "the shown texture lost its last frame";
    GpuEnvironment::drawFrames(20);
    EXPECT_EQ(targetsCreated(), made) << "a removed layer made targets";

    // added back: one target made again, the same picture
    Engine::addSceneLayer(&scene);
    ASSERT_TRUE(render());
    EXPECT_EQ(targetsCreated(), made + 1u);
    expectSteadyTarget("layer added back after the threshold");
    EXPECT_EQ(cavityDifferenceOf(shown, cavityReadTarget(*camera.getFramebuffer())).maxDiff, 0)
        << "the layer added back draws another picture";
    EXPECT_NO_ENGINE_ERRORS();
}

// A scene that draws every frame (the main scene, Cavity on its display camera) is never aged:
// over more than the threshold its target stays and nothing is made again. A scene executed once
// every frame (a one-shot leaves the draw list after each frame) is never aged between its draws
// either. A removed layer whose Scene is deleted before the threshold leaves the engine's list:
// later frames do not touch it.
TEST_F(CavityGpu, DrawnAndOneShotScenesKeepTheirTargetsAndADeletedLayerIsForgotten){
    JASPER_REQUIRE_GPU();
    Primitive cube(&scene);
    makeFrontCube(cube, cavityUnlit(0.3f, 0.3f, 0.3f));
    frameWith(cavityOn(CavityType::BOTH));
    expectDrawn("main scene");

    Scene once;
    Camera onceCamera(&once);
    onceCamera.setType(CameraType::CAMERA_PERSPECTIVE);
    onceCamera.setPosition(0.0f, 1.4f, 3.4f);
    onceCamera.setTarget(0.0f, 0.5f, 0.0f);
    onceCamera.setRenderToTexture(true);
    onceCamera.setFramebufferSize(160, 90);
    onceCamera.activate();
    Primitive onceCube(&once);
    makeFrontCube(onceCube, cavityUnlit(0.3f, 0.3f, 0.3f));
    once.setPostProcessing(cavityOn(CavityType::BOTH));
    struct OnceRestore {
        Scene* scene;
        ~OnceRestore(){ Engine::removeScene(scene); }
    } onceRestore{&once};
    RenderSystem& onceRender = *once.getSystem<RenderSystem>();
    // until it has drawn Cavity once (its programs may still build)
    bool drawn = false;
    for (int i = 0; i < 600 && !drawn; i++){
        Engine::executeSceneOnce(&once);
        GpuEnvironment::drawFrames(1);
        drawn = onceRender.getSceneInputDetails().targetsCreated > 0u;
    }
    ASSERT_TRUE(drawn) << "the one-shot scene never drew Cavity";

    const uint32_t mainMade = targetsCreated();
    const int frames = (int)RenderSystem::UNDRAWN_RELEASE_FRAMES + 60;
    int mainLost = 0;
    for (int i = 0; i < frames; i++){
        Engine::executeSceneOnce(&once);
        GpuEnvironment::drawFrames(1);
        mainLost += targetsAlive() == 1u ? 0 : 1;
    }
    EXPECT_EQ(mainLost, 0) << "the drawing main scene lost its target";
    EXPECT_EQ(targetsCreated(), mainMade) << "the drawing main scene made targets again";
    EXPECT_EQ(renderSystem().getSceneInputDetails().undrawnReleases, 0u) << "the drawing main scene was aged";
    EXPECT_EQ(onceRender.getSceneInputDetails().undrawnReleases, 0u) << "the scene executed every frame was aged between its draws";
    EXPECT_TRUE(status().active);

    // left alone, the one-shot is aged once: its targets go after the threshold
    GpuEnvironment::drawFrames((int)RenderSystem::UNDRAWN_RELEASE_FRAMES + 2);
    EXPECT_EQ(onceRender.getSceneInputDetails().undrawnReleases, 1u);
    EXPECT_EQ(onceRender.getSceneInputDetails().targets, 0u);

    // a layer removed, then deleted before the threshold
    {
        auto doomed = std::make_unique<Scene>();
        {
            Camera doomedCamera(doomed.get());
            doomedCamera.setRenderToTexture(true);
            doomedCamera.setFramebufferSize(64, 64);
            doomedCamera.activate();
            Engine::addSceneLayer(doomed.get());
            GpuEnvironment::drawFrames(3);
            Engine::removeScene(doomed.get());
            GpuEnvironment::drawFrames(5);
        }
        doomed.reset();
    }
    GpuEnvironment::drawFrames((int)RenderSystem::UNDRAWN_RELEASE_FRAMES + 5);
    EXPECT_EQ(targetsAlive(), 1u);

    // a main scene taken out by setScene(nullptr), deleted, then another main scene set: the
    // engine's stale main scene pointer is not parked (the frames after would tick freed memory)
    {
        auto gone = std::make_unique<Scene>();
        Engine::setScene(gone.get());
        GpuEnvironment::drawFrames(2);
        Engine::setScene(nullptr);
        gone.reset();
    }
    Engine::setScene(&scene);
    GpuEnvironment::drawFrames((int)RenderSystem::UNDRAWN_RELEASE_FRAMES + 5);
    EXPECT_EQ(targetsAlive(), 1u);
    EXPECT_NO_ENGINE_ERRORS();
}

// A removed layer with shadows, SSAO and SSR: past the threshold its view targets and shadow
// atlases go with its scene inputs; added back, it makes them again and draws the same picture
TEST_F(CavityGpu, RemovedLayerGivesBackItsEffectTargetsAndShadowAtlases){
    JASPER_REQUIRE_GPU();
    showcaseView();
    CavityShowcase showcase(scene);
    showcase.sun.setShadows(true);
    camera.setRenderToTexture(true);
    camera.setFramebufferSize(320, 180);
    scene.setSSAOEnabled(true);
    scene.setSSREnabled(true);
    scene.setSSRMaxSteps(8);
    Scene base;
    struct BaseRestore {
        Scene* base;
        ~BaseRestore(){ Engine::removeScene(base); }
    } restore{&base};
    scene.setPostProcessing(cavityOn(CavityType::BOTH));
    Engine::setScene(&base);
    Engine::addSceneLayer(&scene);
    ASSERT_TRUE(render());
    GpuEnvironment::drawFrames(4);
    ASSERT_NE(camera.getFramebuffer(), nullptr);
    const CavityFrame before = cavityReadTarget(*camera.getFramebuffer());
    ASSERT_TRUE(before.valid());
    const RenderSystem::SceneInputDetails drawing = renderSystem().getSceneInputDetails();
    ASSERT_TRUE(drawing.shadowAtlases) << "the sun drew no shadow atlas";
    ASSERT_GT(drawing.viewTargets, 0u) << "SSAO and SSR made no target";

    Engine::removeScene(&scene);
    GpuEnvironment::drawFrames((int)RenderSystem::UNDRAWN_RELEASE_FRAMES - 1);
    EXPECT_TRUE(renderSystem().getSceneInputDetails().shadowAtlases) << "released before the threshold";
    EXPECT_EQ(renderSystem().getSceneInputDetails().viewTargets, drawing.viewTargets);
    GpuEnvironment::drawFrames(1);
    const RenderSystem::SceneInputDetails released = renderSystem().getSceneInputDetails();
    EXPECT_FALSE(released.shadowAtlases) << "the removed layer kept its shadow atlases";
    EXPECT_EQ(released.viewTargets, 0u) << "the removed layer kept effect targets";
    EXPECT_EQ(released.targets, 0u);
    EXPECT_TRUE(camera.getFramebuffer()->isCreated());

    Engine::addSceneLayer(&scene);
    ASSERT_TRUE(render());
    GpuEnvironment::drawFrames(4);
    EXPECT_TRUE(renderSystem().getSceneInputDetails().shadowAtlases);
    EXPECT_GT(renderSystem().getSceneInputDetails().viewTargets, 0u);
    expectDrawn("added back");
    const CavityDifference difference = cavityDifferenceOf(before, cavityReadTarget(*camera.getFramebuffer()));
    std::printf("[layers] the layer added back against before: max %d, mean %.4f\n", difference.maxDiff, difference.meanDiff);
    EXPECT_LE(difference.maxDiff, 2) << "the layer added back draws another picture";
    EXPECT_NO_ENGINE_ERRORS();
}

// #1197: SSR on a texture camera beside the display's UI-only pass: its G-buffer (which Cavity
// reads) is the same image every frame, and its stats report the pass in each frame
TEST_F(CavityGpu, TextureSceneCameraKeepsItsSsrTargetsBesideTheDisplaysUiPass){
    JASPER_REQUIRE_GPU();
    Primitive cube(&scene);
    makeFrontCube(cube, cavityUnlit(0.3f, 0.3f, 0.3f));
    camera.setRenderToTexture(true);
    camera.setFramebufferSize(320, 180);
    scene.setSSREnabled(true);
    scene.setSSRMaxSteps(8);
    scene.setSSRIntensity(0.0f);
    renderWith(cavityOn(CavityType::BOTH));
    ASSERT_NE(scene.getDisplayCamera(), camera.getEntity());
    ASSERT_LT(cameraOrder(camera.getEntity()), cameraOrder(scene.getDisplayCamera()));
    expectDrawn("SSR");
    EXPECT_STREQ(status().normals, "gbuffer");

    SystemRender::getPassList(SystemRender::FRAME_STATS_FRAME, false);
    GpuEnvironment::drawFrames(2);
    std::set<uint32_t> gbufferImages;
    int invalidStats = 0;
    for (int i = 0; i < 30; i++){
        GpuEnvironment::drawFrames(1);
        if (!renderSystem().getSSRStats().valid)
            invalidStats++;
        const PassList list = SystemRender::getPassList(SystemRender::FRAME_STATS_FRAME, false);
        for (const PassRecord& pass : list.passes){
            if (std::string(pass.label) == "gbuffer")
                gbufferImages.insert(pass.colors[0].image);
        }
    }
    EXPECT_EQ(invalidStats, 0) << "the UI-only pass reset the texture camera's SSR stats";
    EXPECT_EQ(gbufferImages.size(), 1u) << "the G-buffer was made again while the size stays";
    EXPECT_EQ(status().draws, 1u);
    EXPECT_NO_ENGINE_ERRORS();
}

// R1, AC1: a scene rendered below the output's size (Render Scale 0.85) or at a fixed resolution,
// with or without SSAO's pre-pass, gets Cavity along the cube's whole edge (every row brightened:
// no band or dropout) and the faces stay. With SSAO's pre-pass the frame's Cavity is the one
// without it pixel for pixel (a pre-pass of another size than the colour pass leaves pixels out),
// on the front cube and on a tilted one (sloped faces)
TEST_F(CavityGpu, ScaledAndFixedResolutionsApplyAlongTheWholeEdge){
    JASPER_REQUIRE_GPU();
    Primitive cube(&scene);
    makeFrontCube(cube, cavityUnlit(0.3f, 0.3f, 0.3f));
    Primitive tilted(&scene);
    tilted.createBox(1.0f, 1.0f, 1.0f);
    tilted.setPosition(0.0f, 0.6f, 0.0f);
    tilted.setRotation(30.0f, 45.0f, 0.0f);
    tilted.setMaterial(cavityUnlit(0.3f, 0.3f, 0.3f));
    tilted.setVisible(false);
    const struct { const char* name; float scale; bool ssao; bool fixed; } cases[] = {
        {"Render Scale 0.85", 0.85f, false, false},
        {"Render Scale 0.85, SSAO", 0.85f, true, false},
        {"fixed 480 x 270", 1.0f, false, true},
        {"fixed 480 x 270, SSAO", 1.0f, true, true},
    };
    // on - off of each case, per pixel, for the front cube and the tilted one
    std::vector<double> deltas[2][4];
    for (int shape = 0; shape < 2; shape++){
        cube.setVisible(shape == 0);
        tilted.setVisible(shape == 1);
        for (int k = 0; k < 4; k++){
            const auto& c = cases[k];
            SCOPED_TRACE(std::string(c.name) + (shape == 0 ? ", front cube" : ", tilted cube"));
            scene.setSSAOEnabled(c.ssao);
            scene.setFixedResolutionEnabled(c.fixed);
            if (c.fixed)
                scene.setFixedResolutionSize(480, 270);
            PostProcessingSettings off;
            off.renderScale = c.scale;
            PostProcessingSettings on = cavityOn(CavityType::BOTH);
            on.renderScale = c.scale;
            const CavityFrame without = frameWith(off);
            const CavityFrame with = frameWith(on);
            expectDrawn(c.name);
            for (int y = 0; y < with.height; y++)
                for (int x = 0; x < with.width; x++)
                    deltas[shape][k].push_back(cavityDelta(with, without, x, y));
            if (shape != 0)
                continue;
            int x = 0, top = 0, bottom = 0, unused = 0;
            ASSERT_TRUE(project(Vector3(0.0f, 0.9f, CUBE_EDGE_Z), x, top));
            ASSERT_TRUE(project(Vector3(0.0f, 0.1f, CUBE_EDGE_Z), unused, bottom));
            int dropouts = 0, rows = 0;
            double weakest = 255.0;
            for (int y = top; y <= bottom; y++){
                const double ridge = cavityWindowMax(with, without, x, y, 3);
                weakest = std::min(weakest, ridge);
                dropouts += ridge < CAVITY_VISIBLE ? 1 : 0;
                rows++;
            }
            const CubeReading reading = readFrontCube(with, without);
            std::printf("[measured] %s: %d of %d edge rows without cavity, weakest %.1f, faces %.1f\n",
                        c.name, dropouts, rows, weakest, reading.faces);
            EXPECT_EQ(dropouts, 0) << "rows of the edge Cavity left out";
            EXPECT_LE(reading.faces, CAVITY_NEUTRAL);
        }
    }
    // SSAO's pre-pass gives the Cavity the scene's own pre-pass gives, pixel for pixel
    for (int shape = 0; shape < 2; shape++){
        for (int k : {1, 3}){
            SCOPED_TRACE(std::string(cases[k].name) + (shape == 0 ? ", front cube" : ", tilted cube"));
            const std::vector<double>& with = deltas[shape][k];
            const std::vector<double>& without = deltas[shape][k - 1];
            ASSERT_EQ(with.size(), without.size());
            size_t moved = 0, touched = 0;
            double worst = 0.0;
            for (size_t i = 0; i < with.size(); i++){
                const double d = std::abs(with[i] - without[i]);
                worst = std::max(worst, d);
                moved += d > 4.0 ? 1 : 0;
                touched += std::abs(without[i]) > 4.0 ? 1 : 0;
            }
            std::printf("[measured] %s (%s) against without SSAO: %zu of the %zu pixels Cavity moves differ by more than 4, worst %.1f\n",
                        cases[k].name, shape == 0 ? "front cube" : "tilted cube", moved, touched, worst);
            ASSERT_GT(touched, 100u) << "Cavity moved almost nothing without SSAO";
            EXPECT_LE((double)moved, 0.02 * (double)touched) << "SSAO's pre-pass gives another Cavity";
        }
    }
    EXPECT_NO_ENGINE_ERRORS();
}

// R2: with SSR on, opaque library shaders whose depth program draws what the built-in one does
// (Unlit, Toon, Fake Lit: no displacement, no clip) keep Cavity on the G-buffer's normals, with no
// pre-pass of its own, and show it
TEST_F(CavityGpu, SsrKeepsTheGBufferForLibraryShadersThatDoNotDisplace){
    JASPER_REQUIRE_GPU();
    Light sun(&scene);
    sun.setType(LightType::DIRECTIONAL);
    sun.setDirection(-0.3f, -1.0f, -0.5f);
    sun.setShadows(false);
    scene.setSSREnabled(true);
    camera.setPosition(0.0f, 1.8f, 4.0f);
    camera.setTarget(0.0f, 0.5f, 0.0f);
    const char* shaders[] = {"library:unlit", "library:toon", "library:fake_lit"};
    std::vector<std::unique_ptr<Primitive>> cubes;
    for (const char* shader : shaders){
        auto cube = std::make_unique<Primitive>(&scene);
        cube->createBox(1.0f, 1.0f, 1.0f);
        cube->setPosition(0.0f, 0.5f, 0.0f);
        cube->setMaterial(cavityLibrary(shader, 0.3f));
        cube->setVisible(false);
        cubes.push_back(std::move(cube));
    }
    for (size_t k = 0; k < cubes.size(); k++){
        SCOPED_TRACE(shaders[k]);
        for (size_t j = 0; j < cubes.size(); j++)
            cubes[j]->setVisible(j == k);
        const CavityFrame off = frameOff();
        const CavityFrame on = frameWith(cavityOn(CavityType::BOTH));
        expectDrawn(shaders[k]);
        const CavityStatus drawn = status();
        std::printf("[measured] %s with SSR: normals %s, added pre-pass %d\n", shaders[k], drawn.normals, drawn.addedPrepass ? 1 : 0);
        EXPECT_STREQ(drawn.normals, "gbuffer") << shaders[k] << " sent Cavity off SSR's G-buffer";
        EXPECT_FALSE(drawn.addedPrepass);
        int x = 0, y = 0;
        ASSERT_TRUE(project(Vector3(0.0f, 1.0f, 0.5f), x, y));
        EXPECT_GE(cavityWindowMax(on, off, x, y, 4), CAVITY_VISIBLE) << shaders[k] << " shows no cavity on its edge";
    }
    EXPECT_NO_ENGINE_ERRORS();
}

// R2: a project's depth fork whose file starts with a comment (GLSL allows one before #version)
// is still the program of every depth pass with Cavity on: it cuts its cube out of them all, so
// the cube casts no shadow and gets no cavity (the pre-pass sees the floor behind it), and it
// compiles without an error. Its twin with the built-in depth program, in the same frame, is the
// control: its shadow is there. (The fork is set before the first frame: a depth program swapped
// on a still scene keeps the cached shadow of the old one wherever the reload completes within one
// update, as on Vulkan, an engine bug older than Cavity)
TEST_F(CavityGpu, ForkWithACommentBeforeVersionKeepsItsDepthProgram){
    JASPER_REQUIRE_GPU();
    Primitive ground(&scene);
    ground.createPlane(8.0f, 8.0f);
    ground.setMaterial(CavityShowcase::litMaterial(0.6f, 0.6f, 0.6f));
    Primitive forked(&scene), builtin(&scene);
    const float forkedX = -0.7f, builtinX = 0.7f;
    for (Primitive* cube : {&forked, &builtin}){
        cube->createBox(0.6f, 0.6f, 0.6f);
        cube->setRotation(0.0f, 45.0f, 0.0f);
        cube->setMaterial(cavityUnlit(0.3f, 0.3f, 0.3f));
    }
    forked.setPosition(forkedX, 1.0f, 0.0f);
    builtin.setPosition(builtinX, 1.0f, 0.0f);
    forked.setCustomDepthShader("cavity/forked_depth.vert|cavity/commented_depth.frag");
    Light sun(&scene);
    sun.setType(LightType::DIRECTIONAL);
    sun.setDirection(0.3f, -1.0f, 0.6f);
    sun.setIntensity(1.5f);
    sun.setShadows(true);
    // each cube's shadow (its centre along the light) and a lit floor point clear of both
    const Vector3 forkedShadow(forkedX + 0.3f, 0.0f, 0.6f);
    const Vector3 builtinShadow(builtinX + 0.3f, 0.0f, 0.6f);
    const Vector3 lit(0.3f, 0.0f, 1.4f);
    int fx = 0, fy = 0, bx = 0, by = 0, lx = 0, ly = 0;

    const CavityFrame off = frameOff();
    ASSERT_TRUE(project(forkedShadow, fx, fy));
    ASSERT_TRUE(project(builtinShadow, bx, by));
    ASSERT_TRUE(project(lit, lx, ly));
    ASSERT_GT(off.luma(lx, ly) - off.luma(bx, by), 10.0) << "no shadow of the built-in cube to compare with";
    EXPECT_LT(off.luma(lx, ly) - off.luma(fx, fy), 4.0) << "the fork does not cut the cube out of the shadow pass";

    const CavityFrame on = frameWith(cavityOn(CavityType::BOTH));
    expectDrawn("commented fork");
    EXPECT_NE(scene.getComponent<MeshComponent>(forked.getEntity()).submeshes[0].customDepthShaderId, 0)
        << "Cavity's depth variant fell back to the built-in program";
    std::printf("[measured] shadow points: built-in cube %.1f / %.1f, forked cube %.1f / %.1f (Cavity off / on; lit floor %.1f)\n",
                off.luma(bx, by), on.luma(bx, by), off.luma(fx, fy), on.luma(fx, fy), on.luma(lx, ly));
    EXPECT_GT(on.luma(lx, ly) - on.luma(bx, by), 10.0) << "the built-in cube's shadow went with Cavity on";
    EXPECT_LT(on.luma(lx, ly) - on.luma(fx, fy), 4.0) << "with Cavity the cube casts the shadow its fork cuts out";
    int x = 0, y = 0;
    ASSERT_TRUE(project(Vector3(forkedX, 1.0f, 0.3f * std::sqrt(2.0f)), x, y));
    const double edge = std::max(cavityWindowMax(on, off, x, y, 4), -cavityWindowMin(on, off, x, y, 4));
    EXPECT_LE(edge, CAVITY_NEUTRAL) << "the cube its depth fork cuts out of the pre-pass gets cavity";
    // (the built-in twin does get it: Cavity drew where a pre-pass has the cube)
    ASSERT_TRUE(project(Vector3(builtinX, 1.0f, 0.3f * std::sqrt(2.0f)), x, y));
    EXPECT_GE(cavityWindowMax(on, off, x, y, 4), CAVITY_VISIBLE) << "the built-in cube's edge shows no cavity";
    EXPECT_NO_ENGINE_ERRORS();
}

// R2, R4: World mode on features about a pixel wide whose depth program writes no normal (the
// pre-Cavity fork: the normal is rebuilt from depth, with only the background around them):
// bounded, never black or darkened past a quarter
TEST_F(CavityGpu, WorldModeOnPixelWideFeaturesWithoutNormalsStaysBounded){
    JASPER_REQUIRE_GPU();
    Primitive pole(&scene), wire(&scene);
    pole.createBox(0.012f, 1.6f, 0.012f);
    pole.setPosition(-0.6f, 0.8f, 0.6f);
    wire.createBox(1.4f, 0.012f, 0.012f);
    wire.setPosition(0.3f, 1.2f, 0.6f);
    for (Primitive* thin : {&pole, &wire}){
        thin->setMaterial(cavityUnlit(0.5f, 0.5f, 0.5f));
        thin->setCustomDepthShader("cavity/forked_depth");
    }
    const CavityFrame off = frameOff();
    const CavityFrame on = frameWith(cavityOn(CavityType::WORLD));
    expectDrawn("thin features");
    const double background = off.luma(0, 0);
    size_t pixels = 0, darkened = 0, black = 0;
    double lowest = 10.0;
    for (int y = 0; y < off.height; y++){
        for (int x = 0; x < off.width; x++){
            if (off.luma(x, y) - background < 10.0)
                continue;
            pixels++;
            const double ratio = on.luma(x, y) / std::max(1.0, off.luma(x, y));
            lowest = std::min(lowest, ratio);
            darkened += ratio < 0.75 ? 1 : 0;
            black += on.luma(x, y) < 8.0 ? 1 : 0;
        }
    }
    std::printf("[measured] thin features: %zu pixels, %zu darkened past a quarter, %zu black, lowest ratio %.2f\n",
                pixels, darkened, black, lowest);
    ASSERT_GT(pixels, 200u) << "the pole and the wire are not in the frame";
    EXPECT_EQ(darkened, 0u) << "a feature without normals went dark";
    EXPECT_EQ(black, 0u);
    EXPECT_NO_ENGINE_ERRORS();
}

// R2 (the shadows never change): turning Cavity on leaves the shadow passes as they were: as many
// draws, triangles and pipelines, and the same shadow on the floor (its pixels, where Cavity is
// neutral: flat floor away from the cube). The cube moves a hair each frame, so the passes redraw.
// (Which program a shadow draw ran is not readable here: depth programs carry no label)
TEST_F(CavityGpu, ShadowPassesDrawTheSameWithCavity){
    JASPER_REQUIRE_GPU();
    Primitive ground(&scene);
    ground.createPlane(8.0f, 8.0f);
    ground.setMaterial(CavityShowcase::litMaterial(0.6f, 0.6f, 0.6f));
    Primitive cube(&scene);
    cube.createBox(0.6f, 0.6f, 0.6f);
    cube.setPosition(0.0f, 1.0f, 0.0f);
    cube.setMaterial(CavityShowcase::litMaterial(0.5f, 0.4f, 0.3f));
    Light sun(&scene);
    sun.setType(LightType::DIRECTIONAL);
    sun.setDirection(0.3f, -1.0f, 0.6f);
    sun.setIntensity(1.5f);
    sun.setShadows(true);

    auto shadowPasses = [&](){
        std::vector<std::string> record;
        cube.setPosition(0.001f, 1.0f, 0.0f);
        GpuEnvironment::drawFrames(1);
        cube.setPosition(0.0f, 1.0f, 0.0f);
        GpuEnvironment::drawFrames(1);
        const PassList list = SystemRender::getPassList(SystemRender::FRAME_STATS_FRAME, false);
        for (const PassRecord& pass : list.passes){
            const std::string label = pass.label;
            if (label.find("shadow") == std::string::npos || label == "shadow atlas view")
                continue;
            record.push_back(label + ": " + std::to_string(pass.draws) + " draws, " + std::to_string(pass.triangles) +
                             " triangles, " + std::to_string(pass.pipelines) + " pipelines, " + std::to_string(pass.bindings) + " bindings");
        }
        return record;
    };
    // the shadow's middle (the cube's centre along the light) and a band across it
    const Vector3 shadow(0.3f, 0.0f, 0.6f);
    const CavityFrame offFrame = frameOff();
    const std::vector<std::string> off = shadowPasses();
    const CavityFrame onFrame = frameWith(cavityOn(CavityType::BOTH));
    expectDrawn("shadows");
    const std::vector<std::string> on = shadowPasses();
    for (const std::string& line : off)
        std::printf("[measured] Cavity off: %s\n", line.c_str());
    for (const std::string& line : on)
        std::printf("[measured] Cavity on: %s\n", line.c_str());
    ASSERT_FALSE(off.empty()) << "no shadow pass drew";
    EXPECT_EQ(on, off) << "Cavity changed the shadow passes";
    int sx = 0, sy = 0;
    ASSERT_TRUE(project(shadow, sx, sy));
    double worst = 0.0;
    for (int j = -6; j <= 6; j++)
        for (int i = -6; i <= 6; i++)
            worst = std::max(worst, std::abs(cavityDelta(onFrame, offFrame, sx + i, sy + j)));
    std::printf("[measured] shadow pixels: off %.1f, on %.1f, worst change %.1f\n", offFrame.luma(sx, sy), onFrame.luma(sx, sy), worst);
    EXPECT_LE(worst, CAVITY_NEUTRAL) << "the cube's shadow changed with Cavity";
    EXPECT_NO_ENGINE_ERRORS();
}

// AC1: goldens of the faceted rock, the smooth sphere and the bevelled cube, lit, on a floor;
// each fails with the effect off
TEST_F(CavityGpu, MatchesTheScreenGolden){
    JASPER_REQUIRE_GPU();
    showcaseView();
    CavityShowcase showcase(scene);
    expectShowcaseGolden(cavityOn(CavityType::SCREEN), "cavity_screen");
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CavityGpu, MatchesTheWorldGolden){
    JASPER_REQUIRE_GPU();
    showcaseView();
    CavityShowcase showcase(scene);
    expectShowcaseGolden(cavityOn(CavityType::WORLD), "cavity_world");
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CavityGpu, MatchesTheBothGolden){
    JASPER_REQUIRE_GPU();
    showcaseView();
    CavityShowcase showcase(scene);
    expectShowcaseGolden(cavityOn(CavityType::BOTH), "cavity_both");
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CavityGpu, MatchesTheOrthographicGolden){
    JASPER_REQUIRE_GPU();
    const float aspect = (float)GpuEnvironment::target().getWidth() / (float)GpuEnvironment::target().getHeight();
    camera.setOrtho(-1.8f * aspect, 1.8f * aspect, -1.8f, 1.8f, 0.1f, 50.0f);
    showcaseView();
    CavityShowcase showcase(scene);
    expectShowcaseGolden(cavityOn(CavityType::BOTH), "cavity_both_ortho");
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CavityGpu, MatchesTheMsaa4Golden){
    JASPER_REQUIRE_GPU();
    showcaseView();
    CavityShowcase showcase(scene);
    PostProcessingSettings settings = cavityOn(CavityType::BOTH);
    settings.msaaSamples = 4;
    expectShowcaseGolden(settings, "cavity_both_msaa4");
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CavityGpu, MatchesTheSsrNormalsGolden){
    JASPER_REQUIRE_GPU();
    showcaseView();
    CavityShowcase showcase(scene);
    scene.setSSREnabled(true);
    expectShowcaseGolden(cavityOn(CavityType::BOTH), "cavity_both_ssr");
    EXPECT_STREQ(status().normals, "gbuffer");
    EXPECT_NO_ENGINE_ERRORS();
}

// AC8 (R2): a terrain, whose normal its own programs compute, gets neutral or plausible cavity,
// never garbage: gentle hills far from the camera barely change, and nothing goes black
class CavityTerrainGpu : public TerrainGpuFixture {};

TEST_F(CavityTerrainGpu, TerrainGetsNoGarbage){
    JASPER_REQUIRE_GPU();
    makeTerrain(12.0f, [](float x, float z){
        return 0.3f + 0.15f * std::sin(x * 0.08f) * std::cos(z * 0.07f);
    });
    scene.setPostProcessing(PostProcessingSettings());
    ASSERT_TRUE(render());
    std::vector<uint8_t> off;
    ASSERT_TRUE(readFrame(off));
    PostProcessingSettings settings;
    settings.cavityEnabled = true;
    scene.setPostProcessing(settings);
    ASSERT_TRUE(render());
    const CavityStatus drawn = scene.getSystem<RenderSystem>()->getCavityStatus();
    EXPECT_TRUE(drawn.active) << "Cavity was not drawn";
    EXPECT_EQ(drawn.draws, 1u);
    std::vector<uint8_t> on;
    ASSERT_TRUE(readFrame(on));
    ASSERT_EQ(on.size(), off.size());

    size_t pixels = 0, moved = 0, black = 0;
    double sum = 0.0;
    for (size_t i = 0; i + 3 < off.size(); i += 4){
        // the green terrain, not the blue background
        if (off[i + 1] <= off[i + 2] + 5)
            continue;
        pixels++;
        const double d = ((double)on[i] + on[i + 1] + on[i + 2] - off[i] - off[i + 1] - off[i + 2]) / 3.0;
        sum += std::abs(d);
        moved += std::abs(d) > 24.0 ? 1 : 0;
        black += (on[i] + on[i + 1] + on[i + 2]) < 24 ? 1 : 0;
    }
    ASSERT_GT(pixels, off.size() / 4 / 10) << "the terrain is not in the frame";
    EXPECT_LE(sum / (double)pixels, 3.0) << "the terrain's pixels moved a lot on average";
    EXPECT_LE((double)moved / (double)pixels, 0.005) << moved << " of " << pixels << " terrain pixels moved by more than 24";
    EXPECT_EQ(black, 0u) << "black pixels on the terrain";
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, PerspectiveVisibility){
    JASPER_REQUIRE_GPU();
    setView(384, 216);
    showcaseView();
    CavityShowcase showcase(scene);
    scene.setSSAOMethod(SSAOMethod::CORTAO);
    scene.setSSAOEnabled(true);
    scene.setSSAORadius(0.5f);
    scene.setSSAOIntensity(1.0f);
    scene.setSSAODebug(true);
    ASSERT_TRUE(ready()) << ao().reason;
    EXPECT_GOLDEN("cortao_visibility");
    const CavityFrame steady = cavityReadTarget();
    ASSERT_TRUE(steady.valid());
    GpuEnvironment::drawFrames(1);
    EXPECT_EQ(cavityDifferenceOf(steady, cavityReadTarget()).maxDiff, 0) << "static AO flickered";
    int x = 0, y = 0;
    ASSERT_TRUE(project(Vector3(0.0f, 0.0f, 0.0f), x, y));
    double contact = 255.0;
    for (int j = 0; j < 12; ++j)
        contact = std::min(contact, steady.luma(x, y + j));
    EXPECT_LT(contact, 215.0) << "no sphere contact";
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, PassPreviewFollowsTheOffCentreCreaseInTheGameView){
    JASPER_REQUIRE_GPU();
    Mesh step(&scene);
    stepView(step);
    step.setPosition(0.0f, 0.0f, 0.4f);
    ASSERT_TRUE(ready());
    int x = 0, y = 0;
    ASSERT_TRUE(project(Vector3(0.0f, 0.0f, 0.4f), x, y));
    for (SSAOMethod method : {SSAOMethod::CORTAO, SSAOMethod::CLASSIC}){
        scene.setSSAOMethod(method);
        const char* name = method == SSAOMethod::CORTAO ? "cortao" : "classic";
        SCOPED_TRACE(name);
        ASSERT_TRUE(GpuEnvironment::runFrames([&](){
            const SSAOFrameStats stats = ao();
            return stats.active && stats.receivers && std::string_view(stats.effective) == name;
        }));
        PassPreviewRequest request;
        request.viewTag = VIEW;
        request.label = ao().finalPass;
        request.mode = PassPreviewRequest::VISIBILITY;
        // The first request builds the preview pipeline asynchronously on Vulkan.
        // Read a fresh capture once that pipeline is idle.
        for (int i = 0; i < 2; ++i){
            const uint64_t before = SystemRender::getPassPreview().serial;
            SystemRender::requestPassPreview(request);
            const bool completed = GpuEnvironment::runFrames([&](){
                return SystemRender::getPassPreview().matches(request, before);
            });
            SystemRender::cancelPassPreview(request);
            ASSERT_TRUE(completed);
        }
        const PassPreviewResult result = SystemRender::getPassPreview();
        ASSERT_TRUE(result.ready) << result.reason;
        const CavityFrame game = cavityReadTarget();
        ASSERT_TRUE(game.valid());
        ASSERT_EQ(result.width, game.width);
        ASSERT_EQ(result.height, game.height);
        CavityFrame preview{result.width, result.height, {}};
        TextureRender* texture = SystemRender::getPassPreviewTexture();
        ASSERT_NE(texture, nullptr);
        ASSERT_TRUE(readTexture(*texture, preview.width, preview.height, preview.rgba));
        for (size_t i = 0; i < preview.rgba.size(); i += 4){
            ASSERT_EQ(preview.rgba[i], preview.rgba[i + 1]) << i / 4;
            ASSERT_EQ(preview.rgba[i], preview.rgba[i + 2]) << i / 4;
        }
        // Compare only Lit pixels around the crease. The opposite row is open.
        int aligned = 0, inverted = 0;
        for (int j = y - 10; j <= y + 10; ++j){
            for (int i = x - 20; i <= x + 20; ++i){
                const int visibility = game.at(i, j)[0];
                aligned += std::abs(visibility - preview.at(i, j)[0]);
                inverted += std::abs(visibility - preview.at(i, game.height - 1 - j)[0]);
            }
        }
        EXPECT_LE(aligned, 21 * 41) << "preview differs from Lit debug visibility";
        EXPECT_LT(aligned, inverted) << "the preview must distinguish the crease from its mirror";
    }
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, SixteenRayVisibilityTracksTheAnalyticCornerDuringAPan){
    JASPER_REQUIRE_GPU();
    Mesh step(&scene);
    stepView(step);
    ASSERT_TRUE(ready()) << ao().reason;
    const PassList list = SystemRender::getPassList(VIEW, false);
    const PassRecord raw = pass(list, "ssao cortao");
    auto readScalar = [](const PassRecord& record, std::vector<uint8_t>& values){
        ASSERT_STREQ(record.colors[0].format, "R8");
        TextureRender source;
        ASSERT_TRUE(source.backend.createImageAliasView(record.colors[0].image, 0, "CORTAO scalar"));
        const bool read = readTexturePixels(source, record.width, record.height, 1, values);
        source.destroyTexture();
        ASSERT_TRUE(read);
    };
    std::vector<uint8_t> bytes, horizontal;
    ASSERT_NO_FATAL_FAILURE(readScalar(raw, bytes));
    ASSERT_NO_FATAL_FAILURE(readScalar(pass(list, "ssao cortao horizontal"), horizontal));
    ASSERT_EQ(bytes.size(), 320u * 180u);
    ASSERT_EQ(horizontal.size(), bytes.size());
    int fractional = 0, offGrid = 0;
    for (uint8_t b : bytes){
        const int rays = (16 * b + 127) / 255;
        offGrid += std::abs(16 * b - 255 * rays) > 8;
        fractional += rays > 0 && rays < 16;
    }
    EXPECT_EQ(offGrid, 0) << "raw visibility must count the unblocked bits of one 16-ray mask";
    EXPECT_GT(fractional, 100);
    EXPECT_EQ(bytes.front(), 255) << "the sky must be open";

    // At the centre of this step every horizontal tap lies on the same plane. Compare the
    // first filter pass with the centred four-pixel box, including both half-weight ends.
    int worst = 0;
    for (int j = 75; j <= 105; ++j){
        for (int i = 140; i <= 180; ++i){
            const int p = 320 * j + i;
            const int sum = bytes[p - 2] + 2 * (bytes[p - 1] + bytes[p] + bytes[p + 1]) + bytes[p + 2];
            worst = std::max(worst, std::abs((sum + 4) / 8 - horizontal[p]));
        }
    }
    EXPECT_LE(worst, 1);

    const CavityFrame still = cavityReadTarget();
    ASSERT_TRUE(still.valid());
    // Fraction of a cosine-weighted hemisphere which misses the wall within radius R.
    double squared = 0.0;
    for (int i = 1; i <= 10; ++i){
        const double t = i / 10.0;
        const double truth = 1.0 - (std::acos(t) - t * std::sqrt(1.0 - t * t)) / std::acos(-1.0);
        int x = 0, y = 0;
        ASSERT_TRUE(project(Vector3(0.0f, 0.0f, (float)t * scene.getSSAORadius()), x, y));
        const double value = row(still, x, y) / 255.0;
        squared += (value - truth) * (value - truth);
        if (i == 1){
            EXPECT_LT(value, 0.85);
        }
    }
    const double rmse = std::sqrt(squared / 10.0);
    std::printf("[measured] CORTAO right-angle floor visibility RMSE %.4f\n", rmse);
    EXPECT_LT(rmse, 0.17);
    int x = 0, y = 0;
    ASSERT_TRUE(project(Vector3(0.0f, 0.0f, 0.5f), x, y));
    EXPECT_GE(row(still, x, y), 254.0) << "AO beyond the radius";

    // Moving the view by a pixel should move the orthographic pattern with the step.
    camera.setPosition(0.01f, 2.4f, 2.4f);
    camera.setTarget(0.01f, 0.0f, 0.0f);
    GpuEnvironment::drawFrames(1);
    const CavityFrame moved = cavityReadTarget();
    ASSERT_TRUE(moved.valid());
    double delta = 0.0;
    for (int j = -16; j < 16; ++j){
        for (int i = -30; i < 30; ++i)
            delta += std::abs(moved.luma(159 + i, 90 + j) - still.luma(160 + i, 90 + j));
    }
    EXPECT_LT(delta / (32 * 60), 1.0) << "the pattern swam over the crease during a one-pixel pan";
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, GBufferReconstructsMissingNormalsLikeThePrepass){
    JASPER_REQUIRE_GPU();
    orthoView(320, 180);
    Mesh step(&scene);
    cavityFillPolygons(scene, step.getEntity(), cavityStep(), false);
    Material receiver = CavityShowcase::litMaterial(0.7f, 0.7f, 0.7f);
    receiver.metallicFactor = 1.0f; // G-buffer normal attachment alpha is metallic, not validity.
    step.setMaterial(receiver);
    scene.setSSAOBentNormals(true);
    scene.setSSRIntensity(0.0f);
    for (bool ssr : {false, true}){
        SCOPED_TRACE(ssr ? "G-buffer" : "prepass");
        scene.setSSREnabled(ssr);
        ASSERT_TRUE(ready());
        ASSERT_STREQ(ao().normalSource, ssr ? "gbuffer" : "prepass");
        ASSERT_FALSE(step.getComponent<MeshComponent>().submeshes[0].hasNormal);
        const CavityFrame packed = rgbaOf(pass(SystemRender::getPassList(VIEW, false), "ssao cortao resolve"));
        ASSERT_TRUE(packed.valid());
        // On the open floor the bent direction is its normal, world +Y. The
        // G-buffer's +Z placeholder would turn the floor into an occluder.
        const uint8_t* floor = packed.at(160, Engine::isOpenGL() ? packed.height - 1 - 130 : 130);
        EXPECT_GE(floor[0], 254);
        EXPECT_GE(floor[2], 254);
        EXPECT_NEAR(floor[3], 127.5, 3.0);
        const CavityFrame debug = cavityReadTarget();
        ASSERT_TRUE(debug.valid());
        EXPECT_LT(row(debug, 160, 92), 220.0) << "the wall should still shade the crease";
    }
    EXPECT_NO_ENGINE_ERRORS();
}

// One thin foliage card with a gap wider than two radii. Read the floor two pixels in
// front of it so no pixel of the card itself can be mistaken for contact darkening.
TEST_F(CortaoGpu, CutoutLeavesOccludeTheFloorButTheirGapsAndBlendedCardsDoNot){
    JASPER_REQUIRE_GPU();
    orthoView(320, 180);
    scene.setSSRMaxSteps(8);
    scene.setSSRIntensity(0.0f);
    Primitive floor(&scene), card(&scene);
    floor.createPlane(4.0f, 4.0f);
    floor.setMaterial(CavityShowcase::litMaterial(0.7f, 0.7f, 0.7f));
    card.createWall(2.4f, 0.5f);
    card.setPosition(0.0f, 0.25f, 0.0f);
    Material opaque = cavityUnlit(0.0f, 1.0f, 0.0f);
    opaque.alphaMode = MaterialAlphaMode::ALPHA_OPAQUE;
    Material masked = opaque;
    masked.alphaMode = MaterialAlphaMode::MASK;
    masked.alphaCutoff = 0.5f;
    static std::vector<uint8_t> leaves(8 * 8 * 4, 255);
    for (int i = 0; i < 64; ++i)
        leaves[i * 4 + 3] = i % 8 >= 2 && i % 8 < 6 ? 0 : 255;
    masked.baseColorTexture = Texture("cortao-foliage", TextureData(8, 8, (unsigned int)leaves.size(), ColorFormat::RGBA, 4, leaves.data()));
    Material blended = opaque;
    blended.alphaMode = MaterialAlphaMode::BLEND;
    blended.baseColorFactor.w = 0.5f;
    for (bool ssr : {false, true}){
        SCOPED_TRACE(ssr ? "G-buffer" : "prepass");
        scene.setSSREnabled(ssr);
        card.setTransparent(false);
        card.setMaterial(opaque);
        ASSERT_TRUE(ready());
        const CavityFrame solid = cavityReadTarget();
        ASSERT_TRUE(solid.valid());
        EXPECT_LT(row(solid, 160, 92), 220.0);
        card.setMaterial(masked);
        ASSERT_TRUE(ready());
        EXPECT_STREQ(ao().normalSource, ssr ? "gbuffer" : "prepass");
        const CavityFrame cut = cavityReadTarget();
        ASSERT_TRUE(cut.valid());
        EXPECT_GE(row(cut, 160, 92), 254.0);
        for (int x : {70, 250}){
            EXPECT_LT(row(cut, x, 92), 220.0);
        }
        card.setMaterial(blended);
        card.setTransparent(true);
        ASSERT_TRUE(ready());
        const CavityFrame glass = cavityReadTarget();
        ASSERT_TRUE(glass.valid());
        const uint8_t* leaf = glass.at(70, 72);
        EXPECT_GT(leaf[1], leaf[0] + 30) << "the blended card must still be visible";
        for (int x : {70, 160, 250}){
            EXPECT_GE(row(glass, x, 92), 254.0);
        }
    }
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, TransparentLitUsesNeutralCortaoOverOpaqueContacts){
    JASPER_REQUIRE_GPU();
    Mesh step(&scene);
    stepView(step);
    scene.setSSAOBentNormals(true);
    scene.setSSRIntensity(0.0f);
    ASSERT_TRUE(ready());
    const CavityFrame contact = cavityReadTarget();
    ASSERT_TRUE(contact.valid());
    ASSERT_LT(row(contact, 160, 92), 220.0);
    ASSERT_EQ(ao().receivers, 1u);

    // The blended pane covers the crease. Its opaque sibling is off to the right,
    // initially drawn with the pane and then split into the opaque queue.
    Mesh panes(&scene);
    std::vector<CavityPolygon> quads;
    for (float x : {0.0f, 1.0f}){
        quads.push_back({{Vector3(x - 0.3f, 0.3f, 0.6f), Vector3(x + 0.3f, 0.3f, 0.6f),
                          Vector3(x + 0.3f, 0.9f, 0.6f), Vector3(x - 0.3f, 0.9f, 0.6f)}, Vector3(0.0f, 0.0f, 1.0f)});
    }
    cavityFillPolygons(scene, panes.getEntity(), quads);
    MeshComponent& mesh = panes.getComponent<MeshComponent>();
    mesh.indices.setRenderAttributes(false);
    mesh.numSubmeshes = 2;
    for (unsigned int i = 0; i < 2; ++i){
        Attribute indices = *mesh.indices.getAttribute(AttributeType::INDEX);
        indices.setBufferName("indices");
        indices.setCount(6);
        indices.setOffset(i * 6 * sizeof(uint16_t));
        mesh.submeshes[i].attributes[AttributeType::INDEX] = indices;
    }
    Material opaque = CavityShowcase::litMaterial(0.6f, 0.6f, 0.6f);
    Material blended = opaque;
    blended.alphaMode = MaterialAlphaMode::BLEND;
    blended.baseColorFactor.w = 0.5f;
    blended.extraPass.edit().shader = ShaderReference::BUILTIN_LIT;
    panes.setMaterial(0, blended);
    panes.setMaterial(1, opaque);
    auto expectNeutral = [&](){
        ASSERT_TRUE(ready());
        ASSERT_TRUE(ao().bentNormals);
        const CavityFrame debug = cavityReadTarget();
        ASSERT_TRUE(debug.valid());
        EXPECT_GE(row(debug, 160, 92), 254.0) << "the pane sampled the hidden crease";
    };
    for (bool ssr : {false, true}){
        scene.setSSREnabled(ssr);
        expectNeutral();
        EXPECT_STREQ(ao().normalSource, ssr ? "gbuffer" : "prepass");
        EXPECT_FALSE(mesh.splitQueues);
        EXPECT_EQ(ao().receivers, 1u);
    }
    opaque.sortPriority = 1;
    panes.setMaterial(1, opaque);
    expectNeutral();
    EXPECT_TRUE(mesh.splitQueues);
    EXPECT_EQ(ao().receivers, 2u);

    // Classic retains its legacy receivers, including both draws of the blended pane.
    scene.setSSAOMethod(SSAOMethod::CLASSIC);
    ASSERT_TRUE(render());
    EXPECT_STREQ(ao().effective, "classic");
    EXPECT_EQ(ao().receivers, 4u);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, SharesNormalsAndKeepsMeshProgramsAcrossQualityChanges){
    JASPER_REQUIRE_GPU();
    Mesh step(&scene);
    stepView(step);
    ASSERT_TRUE(ready());
    const SSAOFrameStats medium = ao();
    EXPECT_TRUE(medium.valid);
    EXPECT_TRUE(medium.enabled);
    EXPECT_GT(medium.receivers, 0u);
    EXPECT_EQ(medium.samples, 12u);
    EXPECT_EQ(medium.draws, 3u);
    EXPECT_STREQ(medium.rawPass, "ssao cortao");
    EXPECT_STREQ(medium.finalPass, "ssao cortao resolve");
    EXPECT_STREQ(medium.normalSource, "prepass");
    EXPECT_FALSE(medium.cavityValleys);
    EXPECT_FALSE(status().active);
    const CavityFrameCost baseline = recordCost();
    EXPECT_EQ(std::count(baseline.passes.begin(), baseline.passes.end(), "depth pre-pass (2 colour)"), 1);
    for (SSAOQuality quality : {SSAOQuality::LOW, SSAOQuality::HIGH}){
        scene.setSSAOQuality(quality);
        ASSERT_TRUE(ready());
        EXPECT_EQ(ao().samples, quality == SSAOQuality::LOW ? 8u : 16u);
        const CavityFrameCost changed = recordCost();
        EXPECT_EQ(changed.shaders, baseline.shaders);
        EXPECT_EQ(changed.passes, baseline.passes);
        EXPECT_NE(changed.image, baseline.image) << "quality left the same visibility";
    }

    frameWith(cavityOn(CavityType::BOTH));
    const CavityFrameCost shared = recordCost();
    expectDrawn("CORTAO");
    EXPECT_TRUE(ao().cavityValleys);
    EXPECT_EQ(std::count(shared.passes.begin(), shared.passes.end(), "depth pre-pass (2 colour)"), 1);
    EXPECT_EQ(shared.draws, baseline.draws + 1);
    auto ridges = cavityOn(CavityType::SCREEN);
    ridges.cavityScreenValley = 0.0f;
    frameWith(ridges);
    EXPECT_TRUE(status().active);
    EXPECT_FALSE(ao().cavityValleys) << "the unused World valley does not darken Screen Cavity";
    ridges.cavityScreenValley = 1.0f;
    ridges.cavityDebug = true;
    frameWith(ridges);
    EXPECT_FALSE(ao().cavityValleys) << "the Cavity mask replaces the color";
    frameWith(cavityOn(CavityType::BOTH));
    scene.setSSAOMethod(SSAOMethod::CLASSIC);
    ASSERT_TRUE(render());
    EXPECT_TRUE(ao().cavityValleys);
    EXPECT_EQ(prepassColors(), 2) << "Cavity still needs Cvn";
    frameOff();
    EXPECT_FALSE(ao().cavityValleys);
    EXPECT_EQ(prepassColors(), 1);
    EXPECT_STREQ(ao().effective, "classic");
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, DisabledBypassedAndTierSuppressedViewsKeepTheAuthoredSettings){
    JASPER_REQUIRE_GPU();
    Mesh step(&scene);
    stepView(step, 192, 108);
    scene.setSSAODebug(false);
    scene.setGlobalIllumination(0.6f);
    scene.setSSAOEnabled(false);
    scene.setSSAOMethod(SSAOMethod::CLASSIC);
    ASSERT_TRUE(render());
    const CavityFrameCost baseline = recordCost();
    ASSERT_FALSE(baseline.passes.empty());
    auto expectReleased = [](){
        for (const gpumem::Allocation& allocation : gpumem::report(true, false).allocations){
            EXPECT_NE(allocation.owner, "CORTAO") << allocation.label;
        }
    };
    auto expectOff = [&](){
        ASSERT_TRUE(render());
        const CavityFrameCost off = recordCost();
        EXPECT_EQ(off.passes, baseline.passes) << cavityDescribe(off);
        EXPECT_EQ(off.draws, baseline.draws);
        EXPECT_EQ(off.shaders, baseline.shaders);
        EXPECT_EQ(off.image, baseline.image);
        EXPECT_LE(off.allocations, baseline.allocations);
        EXPECT_FALSE(ao().active);
        EXPECT_EQ(ao().draws, 0u);
        expectReleased();
    };
    scene.setSSAOMethod(SSAOMethod::CORTAO);
    scene.setSSAOQuality(SSAOQuality::HIGH);
    scene.setSSAOTemporal(true);
    scene.setSSAOBentNormals(true);
    scene.setSSAODepthPyramid(true);
    scene.setSSAOHalfResolution(true);
    expectOff();

    scene.setSSAOEnabled(true);
    ASSERT_TRUE(ready());
    EXPECT_NE(recordCost().image, baseline.image);
    renderSystem().setViewSSAOBypass(VIEW, true);
    ASSERT_TRUE(render());
    const CavityFrameCost bypass = recordCost();
    EXPECT_TRUE(ao().bypassed);
    EXPECT_FALSE(ao().active);
    EXPECT_STREQ(ao().reason, "bypassed");
    EXPECT_STREQ(ao().effective, "off");
    EXPECT_EQ(ao().draws, 0u);
    EXPECT_EQ(bypass.image, baseline.image);
    EXPECT_TRUE(scene.isSSAOEnabled());
    scene.setSSAODebug(true);
    ASSERT_TRUE(render());
    EXPECT_EQ(recordCost().image, baseline.image) << "comparison displayed the neutral binding as a white mask";
    EXPECT_TRUE(scene.isSSAODebug());
    scene.setSSAODebug(false);
    renderSystem().setViewSSAOBypass(VIEW, false);
    ASSERT_TRUE(ready());
    EXPECT_FALSE(ao().bypassed);

    // Low still casts shadows. Its depth program replaces the one writing normals, so
    // check the pool as well as the framebuffers after the step lets go of that key.
    sun.setNumCascades(1);
    sun.setShadowMapSize(128);
    sun.setShadows(true);
    ASSERT_TRUE(ready());
    auto stepSurface = [&]() -> const Submesh& {
        return scene.getComponent<MeshComponent>(step.getEntity()).submeshes[0];
    };
    const uint64_t normals = stepSurface().depthShaderProperties;
    const uint16_t shaderId = stepSurface().customDepthShaderId;
    ASSERT_NE(normals & ShaderPool::getDepthNormalsProperty(), 0u);
    ASSERT_TRUE(ShaderPool::isShaderReady(ShaderType::DEPTH, normals, shaderId));
    QualityResolver::pushState();
    QualityResolver::setSettings(DeviceSettings());
    QualityResolver::setTier(DeviceTier::Low);
    EXPECT_TRUE(render());
    EXPECT_FALSE(ao().active);
    EXPECT_STREQ(ao().reason, "tier_disabled");
    EXPECT_EQ(ao().draws, 0u);
    expectReleased();
    QualityResolver::popState();
    ASSERT_TRUE(stepSurface().depthShader);
    EXPECT_TRUE(stepSurface().depthShader->isCreated());
    EXPECT_EQ(stepSurface().depthShaderProperties & ShaderPool::getDepthNormalsProperty(), 0u);
    EXPECT_FALSE(ShaderPool::isShaderReady(ShaderType::DEPTH, normals, shaderId));

    ASSERT_TRUE(ready());
    EXPECT_EQ(ao().samples, 16u);
    EXPECT_TRUE(scene.isSSAOEnabled());
    EXPECT_EQ(scene.getSSAOQuality(), SSAOQuality::HIGH);
    EXPECT_EQ(scene.getSSAOMethod(), SSAOMethod::CORTAO);
    // A second owner must keep the same program alive across the same replacement.
    auto otherOwner = stepSurface().depthShader;
    ASSERT_TRUE(otherOwner);
    ASSERT_EQ(stepSurface().depthShaderProperties, normals);
    ASSERT_EQ(stepSurface().customDepthShaderId, shaderId);
    scene.setSSAOEnabled(false);
    ASSERT_TRUE(render());
    EXPECT_TRUE(ShaderPool::isShaderReady(ShaderType::DEPTH, normals, shaderId));
    EXPECT_TRUE(otherOwner->isCreated());
    otherOwner.reset();
    ShaderPool::remove(ShaderType::DEPTH, normals, shaderId);
    EXPECT_FALSE(ShaderPool::isShaderReady(ShaderType::DEPTH, normals, shaderId));
    sun.setShadows(false);
    expectOff();
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, AnIncompatibleGBufferSwitchesBothNormalReadersToOnePrepass){
    JASPER_REQUIRE_GPU();
    Mesh step(&scene);
    stepView(step);
    scene.setSSREnabled(true);
    scene.setSSRMaxSteps(8);
    scene.setSSRIntensity(0.0f);
    scene.setPostProcessing(cavityOn(CavityType::BOTH));
    Primitive pickup(&scene);
    pickup.createBox(0.25f, 0.25f, 0.25f);
    pickup.setPosition(1.0f, 0.25f, 0.0f);
    Material spin;
    spin.shader = "library:spin_bob";
    ShaderUniforms::set(spin.shaderParams, "spinSpeed", Vector4(0.0f, 0.0f, 0.0f, 0.0f));
    ShaderUniforms::set(spin.shaderParams, "bobHeight", Vector4(0.0f, 0.0f, 0.0f, 0.0f));
    pickup.setMaterial(spin);
    ASSERT_TRUE(ready());
    EXPECT_STREQ(ao().normalSource, "prepass");
    EXPECT_STREQ(status().normals, "prepass");
    const CavityFrameCost shared = recordCost();
    EXPECT_EQ(std::count(shared.passes.begin(), shared.passes.end(), "depth pre-pass (2 colour)"), 1);
    const CavityFrame prepass = cavityReadTarget();
    ASSERT_TRUE(prepass.valid());
    pickup.setVisible(false);
    ASSERT_TRUE(ready());
    EXPECT_STREQ(ao().normalSource, "gbuffer");
    EXPECT_STREQ(status().normals, "gbuffer");
    EXPECT_EQ(prepassColors(), 0);
    const CavityFrame gbuffer = cavityReadTarget();
    ASSERT_TRUE(gbuffer.valid());
    for (int y = 75; y <= 105; ++y){
        EXPECT_NEAR(row(prepass, 160, y), row(gbuffer, 160, y), 4.0) << "row " << y;
    }
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, HalfResolutionFindsTheCreaseAtOddScaledAndFixedSizes){
    JASPER_REQUIRE_GPU();
    Mesh step(&scene);
    stepView(step, 321, 181);
    camera.setOrtho(-1.3f, 1.9f, -1.2f, 0.6f, 0.1f, 50.0f);
    step.setPosition(0.55f, 0.0f, 0.1f);
    scene.setSSAOHalfResolution(true);
    const struct { float scale; int w; int h; bool fixed; } cases[] = {
        {0.5f, 161, 91, false}, {0.85f, 273, 154, false}, {1.0f, 257, 145, true},
    };
    for (const auto& c : cases){
        SCOPED_TRACE(c.scale);
        scene.setFixedResolutionEnabled(c.fixed);
        if (c.fixed)
            scene.setFixedResolutionSize(c.w, c.h);
        PostProcessingSettings post;
        post.renderScale = c.scale;
        post.msaaSamples = 4;
        scene.setPostProcessing(post);
        ASSERT_TRUE(ready());
        const SSAOFrameStats stats = ao();
        EXPECT_TRUE(stats.halfResolution);
        EXPECT_EQ(stats.width, (unsigned int)(c.w + 1) / 2);
        EXPECT_EQ(stats.height, (unsigned int)(c.h + 1) / 2);
        EXPECT_EQ(stats.outputWidth, (unsigned int)c.w);
        EXPECT_EQ(stats.outputHeight, (unsigned int)c.h);
        const PassList list = SystemRender::getPassList(VIEW, false);
        auto check = [&](const char* label, int w, int h, const char* format){
            const PassRecord record = pass(list, label);
            SCOPED_TRACE(label);
            EXPECT_TRUE(record.executed);
            EXPECT_EQ(record.draws, 1u);
            EXPECT_EQ(record.width, w);
            EXPECT_EQ(record.height, h);
            EXPECT_EQ(record.samples, 1);
            EXPECT_FALSE(record.depth.used);
            EXPECT_STREQ(record.colors[0].format, format);
        };
        check("ssao cortao", (c.w + 1) / 2, (c.h + 1) / 2, "R8");
        check("ssao cortao horizontal", c.w, (c.h + 1) / 2, "R8");
        check("ssao cortao resolve", c.w, c.h, "RGBA8");

        const CavityFrame frame = cavityReadTarget();
        ASSERT_TRUE(frame.valid());
        int x = 0, y = 0;
        ASSERT_TRUE(project(Vector3(0.55f, 0.0f, 0.1f), x, y));
        double crease = 255.0;
        for (int j = -3; j <= 3; ++j)
            crease = std::min(crease, row(frame, x, y + j));
        EXPECT_LT(crease, 220.0) << "no contact at " << x << ", " << y;
        ASSERT_TRUE(project(Vector3(0.55f, 0.0f, 0.7f), x, y));
        EXPECT_GE(row(frame, x, y), 252.0);
    }
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, LetterboxingAndCameraTexturesUseTheirOwnCoordinates){
    JASPER_REQUIRE_GPU();
    Mesh step(&scene);
    stepView(step);
    ASSERT_TRUE(ready());
    const CavityFrame full = cavityReadTarget();
    ASSERT_TRUE(full.valid());
    GpuEnvironment::setView(320, 270, 320, 180, Scaling::LETTERBOX);
    ASSERT_TRUE(ready());
    const CavityFrame letterbox = cavityReadTarget();
    ASSERT_EQ(letterbox.height, 270);
    ASSERT_TRUE(letterbox.valid());
    for (int j = 70; j < 140; ++j){
        EXPECT_NEAR(row(full, 160, j), row(letterbox, 160, j + 45), 1.0) << "row " << j;
    }

    Camera monitor(&scene);
    monitor.setOrtho(-1.6f, 1.6f, -0.9f, 0.9f, 0.1f, 50.0f);
    monitor.setPosition(0.0f, 2.4f, 2.4f);
    monitor.setTarget(0.0f, 0.0f, 0.0f);
    monitor.setRenderToTexture(true);
    monitor.setFramebufferSize(224, 126);
    scene.setGlobalIllumination(0.6f);
    scene.setSSAODebug(false);
    scene.setSSAOEnabled(false);
    ASSERT_TRUE(render());
    ASSERT_NE(monitor.getFramebuffer(), nullptr);
    const CavityFrame off = cavityReadTarget(*monitor.getFramebuffer());
    ASSERT_TRUE(off.valid());
    scene.setSSAOEnabled(true);
    ASSERT_TRUE(ready());
    EXPECT_EQ(ao().camera, camera.getEntity());
    EXPECT_LE(cavityDifferenceOf(off, cavityReadTarget(*monitor.getFramebuffer())).maxDiff, 1)
        << "the secondary camera inherited the primary view's AO";

    scene.setSSAOTemporal(true);
    monitor.activate();
    scene.setSSAODebug(true);
    ASSERT_TRUE(ready());
    GpuEnvironment::drawFrames(2);
    EXPECT_TRUE(ao().historyValid) << "the display pass reset the texture camera's history";
    EXPECT_EQ(ao().camera, monitor.getEntity());
    EXPECT_EQ(ao().outputWidth, 224u);
    EXPECT_EQ(ao().outputHeight, 126u);
    const CavityFrame texture = cavityReadTarget(*monitor.getFramebuffer());
    ASSERT_TRUE(texture.valid());
    EXPECT_LT(row(texture, 112, 64), 220.0);
    EXPECT_GE(row(texture, 112, 92), 252.0);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, GBufferStencilReadersUseTheMatchingPrepass){
    JASPER_REQUIRE_GPU();
    orthoView(320, 180);
    scene.setSSREnabled(true);
    scene.setSSRMaxSteps(8);
    scene.setSSRIntensity(0.0f);
    Primitive floor(&scene), card(&scene);
    floor.createPlane(4.0f, 4.0f);
    floor.setMaterial(CavityShowcase::litMaterial(0.7f, 0.7f, 0.7f));
    card.createWall(2.4f, 0.5f);
    card.setPosition(0.0f, 0.25f, 0.0f);
    const Material solid = cavityUnlit(0.0f, 1.0f, 0.0f);
    Material masked = solid;
    // No writer marks these pixels. Only the stencil-less G-buffer sees the card.
    masked.stencil.compare = MaterialStencilCompare::EQUAL;
    masked.stencil.ref = 16;
    masked.stencil.readMask = 0xF0;
    masked.stencil.writeMask = 0;
    card.setMaterial(masked);
    ASSERT_TRUE(ready());
    ASSERT_TRUE(scene.getComponent<MeshComponent>(card.getEntity()).submeshes[0].stencilTested);
    EXPECT_STREQ(ao().normalSource, "prepass");
    EXPECT_EQ(prepassColors(), 2);
    const CavityFrame hidden = cavityReadTarget();
    ASSERT_TRUE(hidden.valid());
    EXPECT_GE(row(hidden, 160, 92), 254.0) << "a stencil-hidden card darkened the floor";

    card.setMaterial(solid);
    ASSERT_TRUE(ready());
    EXPECT_STREQ(ao().normalSource, "gbuffer");
    EXPECT_EQ(prepassColors(), 0);
    const CavityFrame visible = cavityReadTarget();
    ASSERT_TRUE(visible.valid());
    EXPECT_LT(row(visible, 160, 92), 220.0);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, GBufferExcludesMeshesShowingTheCamerasOwnTexture){
    JASPER_REQUIRE_GPU();
    orthoView(320, 180);
    camera.setRenderToTexture(true);
    camera.setFramebufferSize(320, 180);
    scene.setSSREnabled(true);
    scene.setSSRMaxSteps(8);
    scene.setSSRIntensity(0.0f);
    Primitive floor(&scene), screen(&scene);
    floor.createPlane(4.0f, 4.0f);
    floor.setMaterial(CavityShowcase::litMaterial(0.7f, 0.7f, 0.7f));
    screen.createWall(2.4f, 0.5f);
    screen.setPosition(0.0f, 0.25f, 0.0f);
    Material panel = cavityUnlit(0.0f, 1.0f, 0.0f);
    panel.alphaMode = MaterialAlphaMode::ALPHA_OPAQUE;
    screen.setMaterial(panel);
    ASSERT_TRUE(ready());
    ASSERT_STREQ(ao().normalSource, "gbuffer");
    Framebuffer* target = camera.getFramebuffer();
    ASSERT_NE(target, nullptr);
    const CavityFrame solid = cavityReadTarget(*target);
    ASSERT_TRUE(solid.valid());
    // Two pixels in front of the screen, the floor receives its contact shadow.
    ASSERT_LT(row(solid, 160, 92), 220.0);

    panel.baseColorTexture.setFramebuffer(target);
    screen.setMaterial(panel);
    ASSERT_TRUE(ready());
    ASSERT_STREQ(ao().normalSource, "gbuffer");
    const CavityFrame own = cavityReadTarget(*target);
    ASSERT_TRUE(own.valid());
    EXPECT_GE(row(own, 160, 92), 254.0) << "the excluded screen still occludes the floor";
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, GBufferBillboardsFaceTheMainCameraAfterATextureCameraMoves){
    JASPER_REQUIRE_GPU();
    orthoView(320, 180);
    scene.setSSREnabled(true);
    scene.setSSRMaxSteps(8);
    scene.setSSRIntensity(0.0f);
    Primitive floor(&scene), card(&scene);
    floor.createPlane(4.0f, 4.0f);
    floor.setMaterial(CavityShowcase::litMaterial(0.7f, 0.7f, 0.7f));
    card.createWall(2.4f, 0.5f);
    card.setPosition(0.0f, 0.25f, 0.0f);
    card.setBillboard(true, false, true);
    card.setMaterial(cavityUnlit(0.0f, 1.0f, 0.0f));
    Camera other(&scene);
    other.setOrtho(-1.6f, 1.6f, -0.9f, 0.9f, 0.1f, 50.0f);
    other.setPosition(0.0f, 2.4f, 2.4f);
    other.setTarget(0.0f, 0.0f, 0.0f);
    other.setRenderToTexture(true);
    other.setFramebufferSize(80, 45);
    ASSERT_TRUE(ready());
    ASSERT_STREQ(ao().normalSource, "gbuffer");
    const CavityFrame normals = rgbaOf(pass(SystemRender::getPassList(VIEW, false), "gbuffer"), 1);
    ASSERT_TRUE(normals.valid());
    const CavityFrame front = cavityReadTarget();
    ASSERT_TRUE(front.valid());
    ASSERT_LT(row(front, 100, 92), 220.0);

    // The earlier pass now turns the card edge-on to the main camera.
    other.setPosition(2.4f, 2.4f, 0.0f);
    ASSERT_TRUE(ready());
    ASSERT_STREQ(ao().normalSource, "gbuffer");
    const PassList list = SystemRender::getPassList(VIEW, false);
    const PassRecord gbuffer = pass(list, "gbuffer");
    ASSERT_LT(pass(list, "camera rtt").index, gbuffer.index);
    const CavityFrame after = cavityReadTarget();
    ASSERT_TRUE(after.valid());
    EXPECT_NEAR(row(after, 100, 92), row(front, 100, 92), 1.0);
    EXPECT_EQ(cavityDifferenceOf(normals, rgbaOf(gbuffer, 1)).maxDiff, 0);
    EXPECT_NO_ENGINE_ERRORS();
}

// The alpha byte is an offset in the original depth image, even at the third reduction. Make
// geometry reach the odd right and top edges so a floor-sized level cannot drop those texels.
TEST_F(CortaoGpu, PyramidPreservesTheClosestSurfaceAndItsNormalAddress){
    JASPER_REQUIRE_GPU();
    Mesh step(&scene);
    stepView(step, 321, 181);
    step.setPosition(1.1f, 0.3f, 0.0f);
    scene.setSSAODepthPyramid(true);
    ASSERT_TRUE(ready());
    EXPECT_TRUE(ao().depthPyramid);
    EXPECT_EQ(ao().draws, 6u);
    const PassList list = SystemRender::getPassList(VIEW, false);
    const CavityFrame full = rgbaOf(pass(list, "depth pre-pass"));
    ASSERT_TRUE(full.valid());
    ASSERT_EQ(full.width, 321);
    ASSERT_EQ(full.height, 181);
    const bool gl = Engine::isOpenGL();
    auto pixel = [gl](const CavityFrame& image, int x, int y){
        return image.at(x, gl ? y : image.height - 1 - y);
    };
    auto depth = [](const uint8_t* p){ return (p[0] * 255 + p[1]) * 255 + p[2]; };
    constexpr int sky = 255 * 255 * 255;
    for (int span : {2, 4, 8}){
        SCOPED_TRACE(span);
        const CavityFrame reduced = rgbaOf(pass(list, "ssao cortao depth " + std::to_string(span)));
        ASSERT_TRUE(reduced.valid());
        ASSERT_EQ(reduced.width, (full.width + span - 1) / span);
        ASSERT_EQ(reduced.height, (full.height + span - 1) / span);
        int empty = 0, visible = 0, wrong = 0;
        for (int y = 0; y < reduced.height; ++y){
            for (int x = 0; x < reduced.width; ++x){
                int nearest = sky;
                for (int j = span * y; j < std::min(full.height, span * (y + 1)); ++j){
                    for (int i = span * x; i < std::min(full.width, span * (x + 1)); ++i)
                        nearest = std::min(nearest, depth(pixel(full, i, j)));
                }
                const uint8_t* p = pixel(reduced, x, y);
                if (nearest == sky){
                    ++empty;
                    wrong += p[3] != 255 || depth(p) < sky;
                    continue;
                }
                ++visible;
                const int dx = p[3] % 8, dy = p[3] / 8;
                const int u = x * span + dx, v = y * span + dy;
                wrong += dx >= span || dy >= span || u >= full.width || v >= full.height ||
                         depth(pixel(full, u, v)) != depth(p) || std::abs(depth(p) - nearest) > 1;
            }
        }
        EXPECT_GT(visible, 0);
        EXPECT_GT(empty, 0);
        EXPECT_EQ(wrong, 0) << "wrong depth or source offset";
    }
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, TemporalFilteringKeepsAStillViewStill){
    JASPER_REQUIRE_GPU();
    Mesh step(&scene);
    stepView(step);
    scene.setSSAOTemporal(true);
    for (bool perspective : {false, true}){
        if (perspective)
            camera.setType(CameraType::CAMERA_PERSPECTIVE);
        ASSERT_TRUE(ready());
        ASSERT_TRUE(ao().historyValid);
        const CavityFrame still = cavityReadTarget();
        ASSERT_TRUE(still.valid());
        ASSERT_LT(row(still, 160, 92), 250.0);
        for (int i = 0; i < 3; ++i){
            GpuEnvironment::drawFrames(1);
            ASSERT_TRUE(ao().historyValid);
            const CavityFrame next = cavityReadTarget();
            ASSERT_TRUE(next.valid());
            EXPECT_EQ(cavityDifferenceOf(still, next).maxDiff, 0) << "perspective " << perspective;
        }
    }
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, TemporalDoesNotLagAMovingObjectOrALargeScreenJump){
    JASPER_REQUIRE_GPU();
    Mesh step(&scene);
    stepView(step);
    Primitive post(&scene);
    post.createBox(0.1f, 0.4f, 0.1f);
    post.setPosition(0.0f, 0.2f, 0.18f);
    post.setMaterial(CavityShowcase::litMaterial(0.5f, 0.5f, 0.5f));
    scene.setSSAOTemporal(true);
    ASSERT_TRUE(ready());
    ASSERT_TRUE(ao().historyValid);
    CavityFrame previous = rgbaOf(pass(SystemRender::getPassList(VIEW, false), "ssao cortao resolve"));
    ASSERT_TRUE(previous.valid());
    auto expectCurrent = [&](){
        GpuEnvironment::drawFrames(1);
        const PassList list = SystemRender::getPassList(VIEW, false);
        const CavityFrame spatial = rgbaOf(pass(list, "ssao cortao resolve"));
        const CavityFrame temporal = rgbaOf(pass(list, "ssao cortao temporal"));
        ASSERT_TRUE(spatial.valid());
        ASSERT_TRUE(temporal.valid());
        EXPECT_GT(cavityDifferenceOf(previous, spatial).maxDiff, 16);
        EXPECT_EQ(cavityDifferenceOf(spatial, temporal).maxDiff, 0);
        previous = spatial;
    };
    // The camera is still. The depth at the foot of the wall stays unchanged
    // while the post casts a different contact shadow on it.
    post.setPosition(0.25f, 0.2f, 0.18f);
    expectCurrent();
    // A cut of 51.5 pixels is short in world units for this lens.
    camera.setPosition(0.515f, 2.4f, 2.4f);
    camera.setTarget(0.515f, 0.0f, 0.0f);
    expectCurrent();
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, TemporalHistoryAccumulatesButDoesNotFollowTheOldCameraOrOccluder){
    JASPER_REQUIRE_GPU();
    Mesh step(&scene);
    stepView(step);
    Primitive floor(&scene);
    floor.createPlane(16.0f, 16.0f);
    floor.setPosition(0.0f, -1.0f, 0.0f);
    floor.setMaterial(CavityShowcase::litMaterial(0.5f, 0.5f, 0.5f));
    Camera second(&scene);
    second.setOrtho(-1.6f, 1.6f, -0.9f, 0.9f, 0.1f, 50.0f);
    second.setPosition(0.2f, 2.4f, 2.4f);
    second.setTarget(0.2f, 0.0f, 0.0f);
    scene.setSSAOTemporal(true);
    scene.setSSAOBentNormals(true);
    ASSERT_TRUE(ready());
    ASSERT_TRUE(ao().temporal);
    EXPECT_TRUE(ao().historyValid);
    EXPECT_EQ(ao().draws, 5u);
    // A subpixel pan gives the history and the current frame distinct samples.
    camera.setPosition(0.0f, 2.4f, 2.405f);
    camera.setTarget(0.0f, 0.0f, 0.005f);
    GpuEnvironment::drawFrames(1);
    ASSERT_TRUE(ao().historyValid);
    const PassList list = SystemRender::getPassList(VIEW, false);
    const CavityFrame history = rgbaOf(pass(list, "ssao cortao history"));
    ASSERT_TRUE(history.valid());
    EXPECT_EQ(history.rgba, rgbaOf(pass(list, "depth pre-pass")).rgba);
    const CavityFrame spatial = rgbaOf(pass(list, "ssao cortao resolve"));
    const CavityFrame temporal = rgbaOf(pass(list, "ssao cortao temporal"));
    ASSERT_TRUE(spatial.valid());
    ASSERT_TRUE(temporal.valid());
    ASSERT_EQ(spatial.rgba.size(), temporal.rgba.size());
    int blended = 0;
    for (size_t i = 0; i < spatial.rgba.size(); i += 4)
        blended += spatial.rgba[i] != temporal.rgba[i];
    EXPECT_GT(blended, 20) << "temporal pass copied spatial visibility every frame";

    second.activate();
    GpuEnvironment::drawFrames(1);
    EXPECT_EQ(ao().camera, second.getEntity());
    EXPECT_FALSE(ao().historyValid);
    const PassList first = SystemRender::getPassList(VIEW, false);
    const CavityFrame current = rgbaOf(pass(first, "ssao cortao resolve"));
    ASSERT_TRUE(current.valid());
    EXPECT_EQ(current.rgba, rgbaOf(pass(first, "ssao cortao temporal")).rgba);

    GpuEnvironment::drawFrames(2);
    ASSERT_TRUE(ao().historyValid);
    const CavityFrame before = cavityReadTarget();
    ASSERT_TRUE(before.valid());
    EXPECT_LT(row(before, 140, 92), 220.0);
    step.setVisible(false);
    GpuEnvironment::drawFrames(1);
    const CavityFrame revealed = cavityReadTarget();
    ASSERT_TRUE(revealed.valid());
    for (int j = 80; j < 100; ++j){
        EXPECT_GE(row(revealed, 140, j), 254.0) << "ghost contact at row " << j;
    }
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, BentNormalsSteerSkyIrradianceAndLeaveDirectLightAndEmissionAlone){
    JASPER_REQUIRE_GPU();
    Mesh step(&scene);
    stepView(step);
    scene.setSSAODebug(false);
    scene.setGlobalIllumination(0.0f);
    Material receiver = step.getMaterial();
    receiver.emissiveFactor = Vector3(0.12f, 0.0f, 0.0f);
    step.setMaterial(receiver);
    scene.setSSAOEnabled(false);
    ASSERT_TRUE(render());
    const CavityFrame direct = cavityReadTarget();
    scene.setSSAOEnabled(true);
    scene.setSSAOBentNormals(true);
    ASSERT_TRUE(ready());
    EXPECT_LE(cavityDifferenceOf(direct, cavityReadTarget()).maxDiff, 1);
    const CavityFrame packed = rgbaOf(pass(SystemRender::getPassList(VIEW, false), "ssao cortao resolve"));
    ASSERT_TRUE(packed.valid());
    ASSERT_TRUE(ao().bentNormals);
    // At the foot of the wall the unblocked hemisphere tilts toward +Z. The floor is +Y.
    double tilt = 0.0;
    for (int x = 140; x <= 180; ++x){
        const uint8_t* p = packed.at(x, Engine::isOpenGL() ? packed.height - 1 - 92 : 92);
        const Vector3 bent(p[1] / 127.5f - 1.0f, p[2] / 127.5f - 1.0f, p[3] / 127.5f - 1.0f);
        EXPECT_NEAR(bent.length(), 1.0f, 0.01f);
        EXPECT_GT(bent.y, 0.5f);
        tilt += bent.z;
    }
    EXPECT_GT(tilt / 41.0, 0.05);

    // A single bright +Z face makes diffuse irradiance depend on the sampled direction.
    static std::vector<uint8_t> dark(8 * 8 * 4, 0), bright(8 * 8 * 4, 255);
    const TextureData black(8, 8, (unsigned int)dark.size(), ColorFormat::RGBA, 4, dark.data());
    const TextureData white(8, 8, (unsigned int)bright.size(), ColorFormat::RGBA, 4, bright.data());
    Skybox sky(&scene);
    sky.setTextures("cortao-directional-sky", black, black, black, black, white, black);
    step.setReceiveIBL(true);
    sun.setIntensity(0.1f);
    scene.setSSAOBentNormals(false);
    ASSERT_TRUE(ready());
    const CavityFrame straight = cavityReadTarget();
    scene.setSSAOBentNormals(true);
    ASSERT_TRUE(ready());
    const CavityFrame steered = cavityReadTarget();
    ASSERT_TRUE(straight.valid());
    ASSERT_TRUE(steered.valid());
    EXPECT_GT(std::abs(row(steered, 160, 92) - row(straight, 160, 92)), 1.0);
    EXPECT_NEAR(row(steered, 160, 130), row(straight, 160, 130), 1.0);
    EXPECT_NO_ENGINE_ERRORS();
}

// Read the actual resource the estimator uses through the Frame Debugger's 3D sampler. A CPU
// round trip would miss changed upload pitch, byte order or slice order.
TEST_F(CortaoGpu, AllOccluderMasksSurviveNormalizedTextureSampling){
    JASPER_REQUIRE_GPU();
    Mesh step(&scene);
    stepView(step, 128, 72);
    ASSERT_TRUE(ready());
    uint32_t image = 0;
    for (const gpumem::Allocation& allocation : gpumem::report(true, false).allocations){
        if (allocation.owner != "CORTAO" || !allocation.image || allocation.slices != 16)
            continue;
        ASSERT_EQ(image, 0u) << "duplicate lookup volume";
        EXPECT_EQ(allocation.width, 24);
        EXPECT_EQ(allocation.height, 24);
        EXPECT_EQ(allocation.mips, 1);
        EXPECT_EQ(allocation.bytes, 24u * 24u * 16u * 4u);
        image = allocation.id;
    }
    ASSERT_NE(image, 0u);

    constexpr uint64_t volume = shaderPropertyBit(2); // PREVIEW_3D
    std::shared_ptr<ShaderRender> shader;
    ASSERT_TRUE(GpuEnvironment::runFrames([&](){
        shader = ShaderPool::get(ShaderType::PASS_PREVIEW, volume);
        return shader && shader->isCreated();
    }));
    const auto slot = shader->shaderData.getTextureIndexByName("u_previewSource");
    const int block = shader->shaderData.getUniformBlockIndexByName("u_fs_passPreview");
    ASSERT_GE(slot.first, 0);
    ASSERT_GE(block, 0);
    Framebuffer target;
    FramebufferDesc desc;
    desc.width = desc.height = 24;
    desc.depth = DepthStencilFormat::NONE;
    desc.label = "CORTAO LUT readback";
    ASSERT_TRUE(target.create(desc));
    TextureRender source;
    ASSERT_TRUE(source.backend.createImageAliasView(image, 0, "CORTAO LUT sample"));
    ObjectRender object;
    object.beginLoad(PrimitiveType::TRIANGLES);
    object.setShader(shader.get());
    object.setImmediatePipelines(true);
    const bool loaded = object.endLoadDynamic(PrimitiveType::TRIANGLES, IndexType::NONE);
    EXPECT_TRUE(loaded);
    PipelineState state;
    state.target.color = ColorFormat::RGBA;
    state.target.depth = DepthStencilFormat::NONE;
    state.depthCompare = CompareFunc::ALWAYS;
    state.blend = BlendMode::NONE;
    CameraRender draw;
    size_t checked = 0, wrong = 0;
    for (int z = 0; loaded && z < 16; ++z){
        float params[8] = {0.0f, (z + 0.5f) / 16.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
        draw.startRenderPass(&target.getRender());
        const bool drawing = object.beginDraw(state);
        if (drawing){
            object.addTexture(slot, ShaderStageType::FRAGMENT, &source);
            object.applyUniformBlock(block, sizeof(params), params);
            object.draw(0, 3, 1);
        }
        draw.endRenderPass();
        SystemRender::commit();
        std::vector<uint8_t> pixels;
        if (!drawing || !readTexture(target.getRender().getColorTexture(), 24, 24, pixels))
            break;
        for (size_t i = 0; i < pixels.size(); i += 4){
            const uint16_t mask = (uint16_t)(pixels[i] | (pixels[i + 1] << 8));
            wrong += mask != cortao::OCCLUDER_MASKS[checked++];
        }
    }
    object.destroy();
    source.destroyTexture();
    shader.reset();
    ShaderPool::remove(ShaderType::PASS_PREVIEW, volume);
    EXPECT_EQ(checked, cortao::OCCLUDER_MASKS.size());
    EXPECT_EQ(wrong, 0u);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, CustomPostReceivesScalarVisibilityEvenWhenLitUsesBentNormals){
    JASPER_REQUIRE_GPU();
    Mesh step(&scene);
    stepView(step);
    scene.setSSAOBentNormals(true);
    ASSERT_TRUE(ready());
    EXPECT_EQ(ao().draws, 3u) << "published an unrequested copy";
    const CavityFrame debug = cavityReadTarget();
    ASSERT_TRUE(debug.valid());
    const std::string path = "tests/cortao_visibility.frag";
    const ShaderKey key = ShaderPool::getShaderKey(ShaderType::POSTPROCESS, 0, ShaderPool::registerCustomShader(path));
    const auto readShader = [path](const std::string& file, std::string& content){
        if (file != path)
            return false;
        content = R"(#version 450
in vec2 v_texcoord;
out vec4 frag_color;
uniform texture2D u_ssaoTexture;
uniform sampler u_ssao_smp;
void main(){
    vec2 uv = v_texcoord;
    #ifdef IS_GLSL
        uv.y = 1.0 - uv.y;
    #endif
    frag_color = textureLod(sampler2D(u_ssaoTexture, u_ssao_smp), uv, 0.0);
}
)";
        return true;
    };
    const auto sources = ShaderVariantCompiler::resolveCustomShaderSources(path, readShader, ShaderType::POSTPROCESS);
    ASSERT_TRUE(sources.valid) << sources.error;
    ShaderData data;
    std::string error, log;
    ASSERT_TRUE(ShaderVariantCompiler::compile(key, ShaderPool::getShaderBackend(), &sources, data, &error, &log))
        << error << "\n" << log;
    ShaderPool::setShaderBuilder([&](ShaderKey request){
        if (request == key)
            return ShaderBuildResult(data, ResourceLoadState::Finished);
        return RuntimeShaderCompiler::request(request);
    });
    ShaderManifests::setForkReader(readShader);
    struct BuilderReset{
        ~BuilderReset(){
            ShaderPool::setShaderBuilder(nullptr);
            ShaderManifests::setForkReader(nullptr);
        }
    } reset;
    PostProcessPass post;
    post.shader = path;
    scene.setSSAODebug(false);
    scene.setPostProcessPasses({post});
    ASSERT_TRUE(ready());
    EXPECT_EQ(ao().draws, 4u);
    const PassList list = SystemRender::getPassList(VIEW, false);
    const CavityFrame published = rgbaOf(pass(list, "ssao cortao publish"));
    ASSERT_TRUE(published.valid());
    const CavityFrame custom = cavityReadTarget();
    ASSERT_TRUE(custom.valid());
    int wrong = 0;
    for (size_t i = 0; i < custom.rgba.size(); i += 4){
        const uint8_t* p = &custom.rgba[i];
        wrong += p[0] != p[1] || p[0] != p[2] || p[3] != 255;
    }
    EXPECT_EQ(wrong, 0) << "packed normals escaped into u_ssaoTexture";
    for (int j = 65; j < 140; ++j){
        EXPECT_NEAR(row(custom, 160, j), row(debug, 160, j), 1.0) << "row " << j;
    }
    EXPECT_LT(row(custom, 160, 92), 220.0);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, LateEnableWaitsForPreparedMeshesAndLeavesNoOrphanedTargets){
    JASPER_REQUIRE_GPU();
    Mesh step(&scene);
    stepView(step);
    scene.setSSAOEnabled(false);
    ASSERT_TRUE(render());
    const char* tag = "cortao-late-enable";
    Engine::onPostUpdate.add(tag, std::function<void()>([this](){ scene.setSSAOEnabled(true); }));
    GpuEnvironment::drawFrames(1);
    Engine::onPostUpdate.remove(tag);
    ASSERT_TRUE(scene.isSSAOEnabled());
    EXPECT_STREQ(ao().reason, "pending");
    EXPECT_EQ(ao().draws, 0u);
    EXPECT_FALSE(ao().active);
    auto expectNoTargets = [](){
        for (const gpumem::Allocation& allocation : gpumem::report(true, false).allocations){
            EXPECT_NE(allocation.owner, "SSAO") << allocation.label;
            EXPECT_NE(allocation.owner, "CORTAO") << allocation.label;
        }
    };
    expectNoTargets();
    scene.setSSAOEnabled(false);
    ASSERT_TRUE(render());
    expectNoTargets();
    scene.setSSAOEnabled(true);
    ASSERT_TRUE(ready());
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, OldRadiusIsPreservedUntilAScriptRepairsIt){
    JASPER_REQUIRE_GPU();
    Mesh step(&scene);
    stepView(step);
    scene.setSSAOMethod(SSAOMethod::CLASSIC);
    scene.setSSAORadius(-10.0f);
    scene.setSSAOMethod(SSAOMethod::CORTAO);
    ASSERT_TRUE(render());
    EXPECT_STREQ(ao().reason, "invalid_parameters");
    EXPECT_EQ(ao().draws, 0u);
    EXPECT_EQ(scene.getSSAORadius(), -10.0f);
    scene.setSSAORadius(0.3f);
    scene.setSSAOIntensity(0.0f);
    ASSERT_TRUE(render());
    EXPECT_STREQ(ao().reason, "invalid_parameters");
    EXPECT_FALSE(ao().active);
    scene.setSSAOIntensity(1.0f);
    ASSERT_TRUE(ready());
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, MissingVisibleDepthPipelineSuppressesClassicFallback){
    JASPER_REQUIRE_GPU();
    Mesh step(&scene);
    stepView(step, 160, 90);
    scene.setGlobalIllumination(0.6f);
    scene.setSSAOEnabled(false);
    ASSERT_TRUE(render());
    const MeshComponent& mesh = scene.getComponent<MeshComponent>(step.getEntity());
    ASSERT_FALSE(mesh.submeshes[0].depthShader);

    // Keep the loaded colour variant drawing while its first depth program builds.
    MeshShaderEnvironment environment;
    environment.cavityNormals = true;
    SubmeshShaderInputs inputs;
    inputs.normal = true;
    const ShaderKey held = ShaderPool::getShaderKey(ShaderType::DEPTH,
        RenderSystem::getSubmeshShaderVariant(environment, inputs).depthProperties);
    ShaderPool::remove(ShaderType::DEPTH, held.properties);
    {
        ShaderPool::setShaderBuilder([held](ShaderKey request){
            if (request == held)
                return ShaderBuildResult({}, ResourceLoadState::Loading);
            return RuntimeShaderCompiler::request(request);
        });
        struct Restore{
            bool batching = Engine::isDynamicBatching();
            ~Restore(){
                ShaderPool::setShaderBuilder(nullptr);
                Engine::setDynamicBatching(batching);
            }
        } restore;

        // An intentionally hidden caster leaves complete depth. This also warms
        // Classic so the visible case cannot pass just because it is still loading.
        step.setVisible(false);
        scene.setSSAOEnabled(true);
        ASSERT_TRUE(GpuEnvironment::runFrames([this](){ return ao().active; }));
        ASSERT_STREQ(ao().effective, "classic");
        ASSERT_EQ(ShaderPool::getShaderState(held), ResourceLoadState::Loading);

        step.setVisible(true);
        for (bool batching : {false, true}){
            SCOPED_TRACE(batching);
            Engine::setDynamicBatching(batching);
            GpuEnvironment::drawFrames(1);
            ASSERT_TRUE(mesh.loaded && mesh.needVariantReload);
            ASSERT_FALSE(mesh.submeshes[0].depthShader);
            EXPECT_FALSE(ao().active);
            EXPECT_EQ(ao().draws, 0u);
            EXPECT_STREQ(ao().reason, "pending");
            const CavityFrame frame = cavityReadTarget();
            ASSERT_TRUE(frame.valid());
            int x = 0, y = 0;
            ASSERT_TRUE(project(Vector3(0.0f, 0.0f, 0.65f), x, y));
            EXPECT_GT(frame.luma(x, y), frame.luma(0, y) + CAVITY_VISIBLE);
        }
    }
    ASSERT_TRUE(ready());
    EXPECT_EQ(ao().receivers, 1u);
    EXPECT_NO_ENGINE_ERRORS();
}

TEST_F(CortaoGpu, DroppedLitSubmissionsDoNotCountAsReceivers){
    JASPER_REQUIRE_GPU();
    orthoView(320, 180);
    scene.setSSAODebug(false);
    Primitive left(&scene), right(&scene);
    for (Primitive* ball : {&left, &right}){
        ball->createSphere(0.2f, 12, 8);
        ball->setMaterial(CavityShowcase::litMaterial(0.6f, 0.6f, 0.6f));
    }
    left.setPosition(-0.25f, 0.0f, 0.0f);
    right.setPosition(0.25f, 0.0f, 0.0f);
    const bool wasInstancing = Engine::isGpuInstancingEnabled();
    auto rejectLastDraw = [&](bool instancing){
        SCOPED_TRACE(instancing ? "instanced pair" : "immediate draw");
        Engine::setGpuInstancingEnabled(instancing);
        right.setVisible(instancing);
        ASSERT_TRUE(ready());
        const uint32_t receivers = instancing ? 2u : 1u;
        ASSERT_EQ(ao().receivers, receivers);
        if (instancing){
            ASSERT_GT(SystemRender::getDrawBatchStats().instancedDraws, 0u);
        }

        // The last uniform belongs to the only colour draw. Leave all the
        // prepass and AO draws intact, including on backends with no fixed limit.
        const uint64_t bytes = SystemRender::getUniformBytesLastFrame();
        ASSERT_GT(bytes, 0u);
        const uint64_t before = SystemRender::getUniformSkippedDraws();
        SokolSystem::overrideBudget(SokolSystem::UNIFORM_BUDGET, bytes - 1, true);
        GpuEnvironment::drawFrames(1);
        SokolSystem::restoreBudgets();
        ASSERT_EQ(SystemRender::getUniformSkippedDraws(), before + 1);
        ASSERT_TRUE(ao().active);
        EXPECT_EQ(ao().draws, 3u);
        EXPECT_EQ(ao().receivers, 0u);
        EXPECT_STREQ(ao().reason, "no_lit_receiver");

        GpuEnvironment::drawFrames(1);
        EXPECT_EQ(ao().receivers, receivers);
        EXPECT_STREQ(ao().reason, "");
    };
    rejectLastDraw(false);
    rejectLastDraw(true);
    Engine::setGpuInstancingEnabled(wasInstancing);
    const LogCapture captured = LogCapture::sinceTestStart();
    EXPECT_EQ(captured.errors().size(), 2u) << captured.describeErrors();
    EXPECT_EQ(captured.count(D_LOG_ERROR, "GPU uniform buffer full"), 2u);
}

TEST_F(CortaoGpu, DroppedDrawsCannotPublishVisibilityOrSeedHistory){
    JASPER_REQUIRE_GPU();
    Mesh step(&scene);
    stepView(step);
    scene.setSSAOTemporal(true);
    ASSERT_TRUE(ready());
    GpuEnvironment::drawFrames(1);
    ASSERT_TRUE(ao().historyValid);
    const uint64_t before = SystemRender::getUniformSkippedDraws();
    SokolSystem::overrideBudget(SokolSystem::UNIFORM_BUDGET, 0, true);
    GpuEnvironment::drawFrames(1);
    SokolSystem::restoreBudgets();
    ASSERT_GT(SystemRender::getUniformSkippedDraws(), before);
    EXPECT_FALSE(ao().active);
    EXPECT_EQ(ao().draws, 0u);
    EXPECT_STREQ(ao().finalPass, "");
    GpuEnvironment::drawFrames(1);
    EXPECT_TRUE(ao().active);
    EXPECT_FALSE(ao().historyValid);
    const LogCapture captured = LogCapture::sinceTestStart();
    EXPECT_EQ(captured.errors().size(), 1u) << captured.describeErrors();
    EXPECT_TRUE(captured.contains("GPU uniform buffer full"));
}

TEST_F(CortaoGpu, FailedDepthNormalsKeepTheLoadedMeshWhenSwitchingFromClassic){
    JASPER_REQUIRE_GPU();
    expectFailedDepthNormals(true);
}

TEST_F(CortaoGpu, FailedDepthNormalsKeepTheMeshOnFirstLoad){
    JASPER_REQUIRE_GPU();
    expectFailedDepthNormals(false);
}

TEST_F(CortaoGpu, FailedEstimatorFallsBackToReadyClassicWithoutEditingTheScene){
    JASPER_REQUIRE_GPU();
    Mesh step(&scene);
    stepView(step);
    scene.setSSAOMethod(SSAOMethod::CLASSIC);
    ASSERT_TRUE(render());
    ASSERT_TRUE(ao().active);
    const CavityFrame classic = cavityReadTarget();
    ASSERT_TRUE(classic.valid());
    scene.setSSAOMethod(SSAOMethod::CORTAO);
    scene.setSSAOQuality(SSAOQuality::HIGH);
    scene.setSSAOTemporal(true);
    scene.setSSAOBentNormals(true);
    scene.setSSAODepthPyramid(true);
    ASSERT_TRUE(ready());
    constexpr uint64_t properties = ssao::estimatorKey(1, false, false);
    ShaderPool::remove(ShaderType::SSAO, properties);
    const ShaderKey broken = ShaderPool::getShaderKey(ShaderType::SSAO, properties);
    std::atomic<int> attempts{0};
    ShaderPool::setShaderBuilder([&](ShaderKey request){
        if (request == broken){
            ++attempts;
            return ShaderBuildResult({}, ResourceLoadState::Failed);
        }
        return RuntimeShaderCompiler::request(request);
    });
    struct BuilderReset{
        ~BuilderReset(){
            ShaderPool::setShaderBuilder(nullptr);
            ShaderPool::remove(ShaderType::SSAO, properties);
        }
    } reset;
    scene.setSSAOQuality(SSAOQuality::MEDIUM);
    scene.setSSAOTemporal(false);
    scene.setSSAOBentNormals(false);
    scene.setSSAODepthPyramid(false);
    ASSERT_TRUE(render());
    EXPECT_EQ(attempts.load(), 1);
    EXPECT_TRUE(ao().active);
    EXPECT_STREQ(ao().requested, "cortao");
    EXPECT_STREQ(ao().effective, "classic");
    EXPECT_STREQ(ao().reason, "fallback");
    EXPECT_EQ(scene.getSSAOMethod(), SSAOMethod::CORTAO);
    EXPECT_EQ(cavityDifferenceOf(classic, cavityReadTarget()).maxDiff, 0);
    for (const gpumem::Allocation& allocation : gpumem::report(true, false).allocations){
        if (allocation.owner == "CORTAO" && allocation.image){
            EXPECT_EQ(allocation.slices, 16) << "fallback retained a view target: " << allocation.label;
        }
    }
    const LogCapture captured = LogCapture::sinceTestStart();
    EXPECT_EQ(captured.errors().size(), 1u) << captured.describeErrors();
    EXPECT_TRUE(captured.contains("Shader build failed: " + ShaderPool::getShaderStr(ShaderType::SSAO, properties)));
}

}  // namespace CavityGpuTest_cpp
