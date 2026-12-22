// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// What a texture is, from what references it (spec S14 R2, R3): the S04 dependency edges into
// it, read once when a texture first gets import settings (written then, never silently
// re-inferred), and at every cook for the CPU-readable slots. A normal slot (a material's or a
// glTF's normalTexture, a manifest `@texture ... normal`) gives normal; the image a sprite, tilemap
// or particle entity draws sprite; UI images and HTML UI images ui; occlusion slots single_channel; .hdr and
// .exr hdr; otherwise default. Metallic, roughness and height slots are linear data.

#pragma once

#include "asset/DepEdge.h"
#include "texture/TextureImportSettings.h"

#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace jasperengine {
    struct ShaderManifestTexture;
}

namespace jasperengine::editor {

    class Project;

    // SourceFile: the reference reads the source file itself (HTML UI images, terrain surface layers)
    // Lookup: a shader reads its texels exactly (a palette, a lookup table): lossless, no mips
    // CubeFace: a face of a six-file cube (Skybox, Reflection Probe): IBL reads its pixels on the CPU
    enum class TextureSlot : uint8_t { Color, Normal, Occlusion, LinearData, Sprite, UI, CpuReadable, Cube, SourceFile, Lookup, CubeFace };

    // one reference, classified
    struct TextureReferenceUse {
        TextureSlot slot = TextureSlot::Color;
        std::string where;      // "MeshComponent.submeshes[0].material.normalTexture of scenes/level.scene"
    };

    struct TextureInference {
        TextureImportType type = TextureImportType::Default;
        std::string reason;                 // inferredFrom
        bool linear = false;                // srgb: false (data, not colour)
        TextureShape shape = TextureShape::Tex2D;
        // a shader reads the texels exactly (@texture lookup): quality none, no mips, not streamable
        bool lookup = false;
        // R3: a reference reads the pixels on the CPU
        bool cpuReadable = false;
        std::string cpuReason;
        // a face of a six-file cube: its cook keeps the GPU format and carries the small RGBA8 copy
        // IBL reads (a one-file cube's cook has its own)
        bool cpuCopy = false;
        std::string cpuCopyReason;
        // a reference reads the source file itself (terrain layers, HTML UI images, a glTF's
        // external images): exports ship the source
        bool readsSource = false;
        // every reference does: nothing cooks it
        bool sourceOnly = false;
        std::vector<TextureReferenceUse> uses;
    };

    class TextureTypeInference {
    public:
        // In EdgeContext::componentsOf's set: the entity's terrain has Allow Runtime Edits (T1 R77),
        // so its blend maps are read on the CPU. Not a component name.
        static constexpr const char* TERRAIN_RUNTIME_EDITS_MARK = "#terrainRuntimeEdits";

        // What the references of `projectRelative` (and its file name) say
        // (main thread: the index's overlay of unsaved documents)
        static TextureInference infer(Project& project, const std::string& projectRelative);
        // the same in two steps: the edges into it, and into a title that bakes it (what shows the
        // title shows its bake; main thread), then their reading (any thread: it reads referrer
        // files and shader manifests)
        static std::vector<DepEdge> referenceEdges(Project& project, const std::string& projectRelative);
        static TextureInference fromEdges(const Project& project, const std::string& projectRelative, const std::vector<DepEdge>& edges);

        // The same from classified uses (the unit tests feed these)
        static TextureInference fromUses(const std::vector<TextureReferenceUse>& uses, const std::string& fileName);
        // what a cook of a texture without settings stores: the inferred type and its reason (R2),
        // sRGB off for data, the shape, and a lookup's lossless unmipmapped cook
        static TextureImportSettings inferredSettings(const TextureInference& inference);
        // Whether an inference is worth writing down (R2, Deviations 30): one with no reference
        // behind it stays in memory, so the texture's first use decides its type, and opening a
        // project leaves the metas of unused textures as they are
        static bool hasEvidence(const TextureInference& inference);
        // A stored block that is the inference of no reference and nothing else (what builds before
        // Deviations 30 wrote on open): the first use infers it again. Any key an edit adds, or an
        // explicit type (which drops inferredFrom), makes it the user's.
        static bool isProvisional(const TextureImportSettings& stored);
        // A stored block that is an inference and nothing else, whose reason names a reference the
        // current rule reads otherwise (another type, or sRGB): what an earlier rule wrote (#1127),
        // so its texture's uses infer it again. Decided on that reference alone.
        static bool isSuperseded(const TextureImportSettings& stored, const TextureInference& current, const std::string& fileName);

        // One edge, classified. `componentsOf` gives the component names of an entity of a
        // referrer file (its sprites); `shaderTextureKind` the slots of the manifest's `@texture`
        // of a uniform (manifestTextureSlots) for the shader the edge's material uses.
        struct EdgeContext {
            std::function<std::set<std::string>(const Guid& referrer, uint64_t entity)> componentsOf;
            std::function<std::vector<TextureSlot>(const DepEdge& edge, const std::string& uniform)> shaderTextureKind;
            std::function<std::vector<TextureSlot>(const DepEdge& edge)> modelSlots;   // glTF image uses
            std::function<std::string(const Guid& referrer)> referrerPath;          // project-relative
        };
        static std::vector<TextureSlot> classify(const DepEdge& edge, const EdgeContext& context);
        // what a shader manifest's `@texture` line says of the image bound to it: its kind (normal,
        // sprite strip, linear data, colour), and Cube and Lookup when the line says so
        static std::vector<TextureSlot> manifestTextureSlots(const ShaderManifestTexture& texture);

        // R2's warning: references that do not fit the stored type, one line per kind with the
        // first reference, the count of the others and the type that ends it ("a normal slot
        // binds this default texture: ... (and 22 more reference(s)); its type normal ends it, ...")
        static std::vector<std::string> conflicts(TextureImportType type, const TextureInference& references);
        // the type of a slot ("normal" for Normal ...), for messages
        static const char* slotName(TextureSlot slot);
    };

}
