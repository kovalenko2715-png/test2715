// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef CORTAO_RENDERER_H
#define CORTAO_RENDERER_H

#include "math/Matrix4.h"
#include "render/CameraRender.h"
#include "render/FramebufferRender.h"
#include "render/ObjectRender.h"
#include "render/SSAOFrameStats.h"
#include "render/ShaderRender.h"

#include <array>
#include <initializer_list>
#include <memory>

namespace jasperengine {

    struct CortaoInputs {
        const Matrix4& projection;
        const Matrix4& view;
        TextureRender* depth;
        TextureRender* normal;
        TextureRender* fine;
        bool gbuffer;
        bool orthographic;
        float radius;
        float intensity;
        int quality;
        bool halfResolution;
        bool depthPyramid;
        bool bentNormals;
        bool temporal;
        bool scalarPost;
        uint64_t draw;
    };

    // Attachments and reprojection state belong to the view.
    // The editor can draw two different cameras of the same scene in one frame.
    struct CortaoView {
        struct Target {
            FramebufferRender framebuffer;
            ColorFormat format = ColorFormat::RGBA;

            ~Target();
            void release();
            bool ensure(int width, int height, ColorFormat color, TextureFilter filter, const char* label);
            TextureRender* texture() { return &framebuffer.getColorTexture(); }
        };

        Target raw, horizontal, resolved, published;
        Target pyramid[3];
        Target history[2], historyDepth;
        int read = 0;
        bool valid = false;
        Entity camera = NULL_ENTITY;
        uint64_t frame = 0;
        uint64_t estimator = 0;
        bool gbuffer = false, halfResolution = false;
        float radius = 0, intensity = 0;
        Matrix4 projection, view;

        CortaoView() = default;
        CortaoView(const CortaoView&) = delete;
        CortaoView& operator=(const CortaoView&) = delete;
    };

    // Lazy, shared by a scene's views. All passes use the portable fullscreen path.
    class CortaoRenderer {
        struct Program {
            ShaderType type = ShaderType::SSAO_BLUR;
            uint64_t key = 0;
            std::shared_ptr<ShaderRender> shader;
            ObjectRender render;
            int block = -1;
            std::array<std::pair<int, int>, 7> slots{};
            bool loaded = false;

            ~Program();
            void release();
            bool load(ShaderType family, uint64_t properties, const char* uniform, std::initializer_list<const char*> names);
            bool run(CameraRender& pass, CortaoView::Target& target, const char* label, SSAOFrameStats& stats,
                     std::initializer_list<TextureRender*> inputs, void* data = nullptr, unsigned int size = 0);
        };

        Program estimator, filter, reduce, temporal, history, publish;
        TextureRender lut;
        CameraRender pass;

        bool prepare(const CortaoInputs& inputs, uint64_t key);
        bool prepareTargets(CortaoView& view, const CortaoInputs& inputs, int width, int height, int rawWidth, int rawHeight);

    public:
        CortaoRenderer() = default;
        ~CortaoRenderer();
        CortaoRenderer(const CortaoRenderer&) = delete;
        CortaoRenderer& operator=(const CortaoRenderer&) = delete;

        // A failed pass leaves both consumers neutral. Never publish a partial chain.
        TextureRender* draw(std::unique_ptr<CortaoView>& state, const CortaoInputs& inputs, SSAOFrameStats& stats, TextureRender*& scalar);
    };

}

#endif // CORTAO_RENDERER_H
