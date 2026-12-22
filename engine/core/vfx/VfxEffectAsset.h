// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXEFFECTASSET_H
#define VFX_VFXEFFECTASSET_H

// Contract (docs/specs/VFX-visual-effects.md R1, R10, R14, R16, R20, R37, R38, R44, R50, R55, R105)
// - Purpose: the one implementation of VfxEffectAsset (VfxInstance.h) and the names the rest of
//   the feature shares with it: where a built-in pattern lives (builtinPatternPath), what makes a
//   bake current (bakeRecipeHash) and where a bake sits beside its effect (bakeIndexPath).
// - VfxEffectData is what every instance of one `.vfx` shares: the document and its compile, the
//   CPU side of the static geometry (Mesh and Occluder shapes, the card, each Ribbon's strip
//   indices), the ramp atlas (one per document, R50), the pattern textures (through
//   PatternCache), Media images, the Particles layers' compiled emitters, and the baked sheet.
//   GPU objects inside them are made by the first draw (R57). A Lettering layer's title and a
//   video Media layer's video play per instance (VfxTitleSource, VfxVideoSource: two instances
//   show two times), so the instance owns those.
// - Issues: compile()'s, plus what the asset found: a missing `.particles`, pattern, image,
//   title or video (`missing_asset`, an instance's through skipLayer), a layer whose module this
//   player lacks (`module_off`, R38, logged once).
// - Thread-safety: main thread.

#include "Export.h"
#include "vfx/VfxBaked.h"
#include "vfx/VfxInstance.h"
#include "vfx/VfxPatterns.h"
#include "vfx/VfxRamp.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine {
    class Texture;
    namespace particles {
        struct CompiledEffect;
        struct SubEmitterEntry;
    }
}

namespace jasperengine { namespace vfx {

    // the token of a built-in pattern kind ("clouds"); "" for None and Texture. Its image's path is
    // builtinPatternPath (vfx/VfxPatterns.h), the one place the path is spelled
    JASPERENGINE_API const char* builtinPatternName(PatternKind kind);

    // R44: the recipe a bake of `document` records (BakedSheet::recipe) and that makes a bake
    // current. The FNV-1a 64 of the canonical text (VfxCodec::write) of the document without its
    // `preview` and `library` members, which an export strips (R105) and which never change a
    // baked pixel, as 16 lower-case hex digits. Only the document: the bake's options (fps, view,
    // cell size, an Included Look) sit apart in the index's `options` and never make it stale. The
    // bake writer, VfxEffectData, stale_bake and the export all compare this.
    JASPERENGINE_API std::string bakeRecipeHash(const VfxDocument& document);
    // "Effects/blast.vfx" -> "Effects/blast.vfxbake.json" (R44's `<name>.vfxbake.json`)
    JASPERENGINE_API std::string bakeIndexPath(const std::string& vfxPath);

    // a Particles layer's sub-emitter entry compiled as the particle system compiles one (its
    // inherit and follow settings), for EmitterRuntime::bindSubEmitters; null when it does not read
    JASPERENGINE_API std::shared_ptr<const particles::CompiledEffect> compileSubEmitter(const particles::SubEmitterEntry& entry);

    enum class VfxLoadState : uint8_t { Pending, Ready, Missing };

    // a pattern texture a layer samples
    struct JASPERENGINE_API VfxPatternEntry {
        std::string path;
        std::shared_ptr<Texture> texture;
        VfxLoadState state = VfxLoadState::Pending;
    };

    // what the asset shares per compiled layer (index = CompiledEffect::layers index)
    struct JASPERENGINE_API VfxLayerShared {
        // the shader features it draws with (layerFeatures); Pattern and Distortion go once its
        // pattern turns out missing: it draws unpatterned
        uint32_t features = 0;
        int32_t pattern = -1;                           // VfxEffectData::patterns(), Ribbon and Mesh
        std::shared_ptr<SurfaceGeometry> geometry;      // Mesh, Occluder; Media and Lettering: the card
        std::vector<uint32_t> stripIndices;             // Ribbon: its strip's triangles
        std::shared_ptr<Texture> image;                 // Media: its image
        VfxLoadState imageState = VfxLoadState::Pending;
        // Media: its source is a video, which each instance plays (VfxVideoSource)
        bool video = false;
        // Particles: its emitter, the layer's overrides and Color Role applied (null when it
        // cannot be read), and the .particles version it came from (0: inline)
        std::shared_ptr<const particles::CompiledEffect> emitter;
        uint64_t emitterVersion = 0;
        // a layer this player cannot draw (its module is off, its asset is missing): nothing is prepared
        bool skipped = false;
    };

    class JASPERENGINE_API VfxEffectData final : public VfxEffectAsset {
    public:
        explicit VfxEffectData(const std::string& path);
        ~VfxEffectData() override;

        // ---- VfxEffectAsset
        const std::string& path() const override { return assetPath; }
        uint32_t revision() const override { return documentRevision; }
        const VfxDocument& document() const override { return doc; }
        const CompiledEffect& compiled() const override { return compiledEffect; }
        const std::vector<Issue>& issues() const override { return assetIssues; }
        bool hasCurrentBake() const override;
        void setDocument(const VfxDocument& document) override;

        // ---- what VfxInstance reads
        std::vector<VfxLayerShared>& layers() { return shared; }
        const std::vector<VfxLayerShared>& layers() const { return shared; }
        const std::vector<VfxPatternEntry>& patterns() const { return patternEntries; }
        // the atlas pixels every instance starts from (exposed gradients' defaults applied)
        const RampAtlas& rampPixels() const { return rampAtlas; }
        RampTexture& rampTexture() { return rampGpu; }
        // the card of Media, Lettering and the Baked quad: a unit quad facing +Z, uv (0, 0) top left
        const std::shared_ptr<SurfaceGeometry>& cardGeometry() const { return card; }
        // a gradient role as the asset draws it (its exposed gradient's default when it has
        // one); null for an index out of range
        const Gradient* roleGradient(int32_t roleIndex) const;
        // Before an instance's draws, once a frame: patterns and Media images resolved (a missing
        // one recorded and dropped). The first draw's work; nothing before (R57).
        void prepareDraw();
        // An instance found layer `layerIndex`'s title or video unusable: the layer is skipped for
        // every instance of this revision, `message` recorded as its `missing_asset` issue and
        // logged once
        void skipLayer(size_t layerIndex, const std::string& message);
        // A referenced .particles changed in the particle library (a hot reload): its layers'
        // emitters compile again (an instance rebinds when its layer's emitter changes)
        void refreshEmitters();
        // A Particles layer's emitter with its Color Role's gradient replaced by `role` (an
        // instance's exposed gradient), or as the asset has it with null
        std::shared_ptr<const particles::CompiledEffect> compileEmitter(size_t layerIndex, const Gradient* role) const;

        // the Baked data (R37): null without a current bake
        const BakedSheet* bakedSheet() const;
        Texture* bakedTexture();
        // A baked sheet and its image held in memory (a preview of a bake not written, a test);
        // current until the document changes
        void setBakedSheet(const BakedSheet& sheet, std::shared_ptr<Texture> image);

        // the GPU objects of the shared geometry and the ramp texture go (made again by a draw)
        void releaseGpu();

        // read the file again (VfxEffectAsset::reload): false when it does not read
        bool readFile(std::string* error);

    private:
        void apply(const VfxDocument& document, std::vector<Issue> readIssues);
        void rebuild();
        void loadBake();
        void addIssue(bool error, const char* code, const std::string& layer, const std::string& message);

        std::string assetPath;
        uint32_t documentRevision = 0;
        VfxDocument doc;
        CompiledEffect compiledEffect;
        std::vector<Issue> assetIssues;
        std::vector<VfxLayerShared> shared;
        std::vector<VfxPatternEntry> patternEntries;
        std::vector<Gradient> roles;
        RampAtlas rampAtlas;
        RampTexture rampGpu;
        std::shared_ptr<SurfaceGeometry> card;
        uint64_t particleGeneration = 0;
        uint64_t preparedFrame = UINT64_MAX;
        BakedSheet baked;
        bool bakeCurrent = false;
        std::shared_ptr<Texture> bakedImage;
    };

}}

#endif // VFX_VFXEFFECTASSET_H
