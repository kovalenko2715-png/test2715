// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include <cctype>
#include <cstring>
#include <vector>
#include <string>
#include <string_view>
#include <algorithm>
#include <filesystem>
#include <unordered_set>
#include "imgui.h"
#include "shader/ShaderVariantCompiler.h"

namespace jasperengine::editor{
    class Util{

    private:
        // fs::path::extension's rule on the text itself: a fs::path made of a name that is not
        // UTF-8 throws on Windows, where the text converts to UTF-16
        static std::string fileExtension(const std::string& path) {
#if defined(_WIN32)
            const size_t slash = path.find_last_of("/\\");
#else
            const size_t slash = path.find_last_of('/');
#endif
            const std::string_view name = std::string_view(path).substr(slash == std::string::npos ? 0 : slash + 1);
            const size_t dot = name.find_last_of('.');
            std::string ext;
            if (dot != std::string_view::npos && dot > 0 && name != "..") {
                ext = std::string(name.substr(dot));
            } else if (!path.empty() && path[0] == '.') {
                ext = path;
            }
            // ASCII only: a byte of a UTF-8 sequence stays as it is
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(c < 0x80 ? std::tolower(c) : c); });
            return ext;
        }

    public:

        inline static bool isImageFile(const std::string& path) {
            static const std::unordered_set<std::string> imageExtensions = {
                ".png", ".jpg", ".jpeg", ".bmp", ".tga", ".gif", ".hdr", ".exr", ".psd", ".psb", ".tif", ".tiff", ".pic", ".pnm", ".svg"
            };

            const std::string ext = fileExtension(path);
            return imageExtensions.find(ext) != imageExtensions.end();
        }

        // a bitmap font's settings or an AngelCode BMFont file (S51 R1)
        inline static bool isBitmapFontFile(const std::string& path) {
            const std::string ext = fileExtension(path);
            return ext == ".bitmapfont" || ext == ".fnt";
        }

        // TrueType/OpenType files (the Title Art font Inspector's names and licence, S82)
        inline static bool isVectorFontFile(const std::string& path) {
            const std::string ext = fileExtension(path);
            return ext == ".ttf" || ext == ".otf" || ext == ".ttc";
        }

        // vector fonts and the bitmap fonts of the same Font type (S51 D1)
        inline static bool isFontFile(const std::string& path) {
             static const std::unordered_set<std::string> fontExtensions = {
                ".ttf", ".otf", ".ttc", ".bitmapfont", ".fnt"
            };

            const std::string ext = fileExtension(path);
            return fontExtensions.find(ext) != fontExtensions.end();
        }

        inline static bool isSceneFile(const std::string& path) {
            return fileExtension(path) == ".scene";
        }

        inline static bool isMaterialFile(const std::string& path) {
            return fileExtension(path) == ".material";
        }

        inline static bool isShaderFile(const std::string& path) {
             static const std::unordered_set<std::string> shaderExtensions = {
                ".vert", ".frag", ".glsl"
            };

            const std::string ext = fileExtension(path);
            return shaderExtensions.find(ext) != shaderExtensions.end();
        }

        // A forked custom shader is stored in a component's customShader field as either:
        //   - a shared base path with no extension (vert = base+".vert", frag = base+".frag"), or
        //   - two explicit project-relative paths joined by '|' ("vert|frag") when the entry
        //     points live in differently-named files.
        // All stored paths are project-relative.
        static constexpr char customShaderSeparator = '|';

        struct CustomShaderPaths {
            std::string vert;  // project-relative, with extension (empty if customShader empty)
            std::string frag;
        };

        // Resolves a customShader value into its concrete .vert/.frag project-relative paths.
        // The engine resolves them the same way when it compiles a fork at runtime.
        inline static CustomShaderPaths resolveCustomShaderPaths(const std::string& customShader) {
            CustomShaderPaths paths;
            ShaderVariantCompiler::getCustomShaderPaths(customShader, paths.vert, paths.frag);
            return paths;
        }

        inline static bool isSeparateCustomShader(const std::string& customShader) {
            return customShader.find(customShaderSeparator) != std::string::npos;
        }

        // True for a relative path that cannot escape the directory it is resolved
        // against. Guards every project-relative path that reaches the filesystem.
        inline static bool isSafeRelativePath(const std::filesystem::path& path) {
            if (path.empty() || path.is_absolute())
                return false;

            std::filesystem::path normalized = path.lexically_normal();
            return !normalized.empty() && *normalized.begin() != "..";
        }

        // True when path is root itself or sits below it. Lexical: it runs per folder
        // per frame in the creation dialogs.
        inline static bool isInsidePath(const std::filesystem::path& path, const std::filesystem::path& root) {
            std::filesystem::path relative = path.lexically_normal().lexically_relative(root.lexically_normal());
            return !relative.empty() && *relative.begin() != "..";
        }

        // Builds a customShader value from two project-relative entry-point paths (with
        // extensions). Collapses to the shared-base shorthand when they are <base>.vert and
        // <base>.frag of the same base; otherwise stores the explicit "vert|frag" form.
        inline static std::string makeCustomShader(const std::string& vertPath, const std::string& fragPath) {
            if (vertPath.empty() || fragPath.empty())
                return "";

            std::filesystem::path vp(vertPath);
            std::filesystem::path fp(fragPath);
            std::string vBase = (vp.parent_path() / vp.stem()).generic_string();
            std::string fBase = (fp.parent_path() / fp.stem()).generic_string();
            if (vBase == fBase && vp.extension() == ".vert" && fp.extension() == ".frag")
                return vBase;

            return vertPath + customShaderSeparator + fragPath;
        }

        inline static bool isPrefabFile(const std::string& path) {
            return fileExtension(path) == ".prefab";
        }

        inline static bool isModelFile(const std::string& path) {
             static const std::unordered_set<std::string> modelExtensions = {
                ".gltf", ".glb", ".obj", ".fbx"
            };

            const std::string ext = fileExtension(path);
            return modelExtensions.find(ext) != modelExtensions.end();
        }

        inline static bool isAudioFile(const std::string& path) {
             static const std::unordered_set<std::string> audioExtensions = {
                ".wav", ".ogg", ".mp3", ".flac"
            };

            const std::string ext = fileExtension(path);
            return audioExtensions.find(ext) != audioExtensions.end();
        }

        // HTML UI documents (UIDocumentComponent::filename); .rml is RmlUi's own markup
        inline static bool isHtmlFile(const std::string& path) {
             static const std::unordered_set<std::string> htmlExtensions = {
                ".html", ".htm", ".rml"
            };

            const std::string ext = fileExtension(path);
            return htmlExtensions.find(ext) != htmlExtensions.end();
        }

        // HTML UI stylesheets; .rcss is RmlUi's own
        inline static bool isCssFile(const std::string& path) {
             static const std::unordered_set<std::string> cssExtensions = {
                ".css", ".rcss"
            };

            const std::string ext = fileExtension(path);
            return cssExtensions.find(ext) != cssExtensions.end();
        }

        // a light's IES Profile (S99): an IESNA LM-63 photometric file
        inline static bool isIesFile(const std::string& path) {
            return fileExtension(path) == ".ies";
        }

        // colour LUTs a scene's post-processing grades with besides image strips (.cube)
        inline static bool isColorLutFile(const std::string& path) {
            return fileExtension(path) == ".cube";
        }

        // particle effects (S20)
        inline static bool isParticleEffectFile(const std::string& path) {
            return fileExtension(path) == ".particles";
        }

        // Pose animations (PoseAnimatorComponent::animation)
        inline static bool isPoseAnimationFile(const std::string& path) {
            return fileExtension(path) == ".poseanim";
        }

        // Animation clips (AnimationPlayerComponent clips, the Animation window); a model
        // sub-clip reference ("hero.gltf#Walk") is not a file and is not one
        inline static bool isAnimationClipFile(const std::string& path) {
            return fileExtension(path) == ".anim";
        }

        // Sound Events (S37)
        inline static bool isSoundEventFile(const std::string& path) {
            return fileExtension(path) == ".soundevent";
        }

        // Data Assets (S95)
        inline static bool isDataAssetFile(const std::string& path) {
            return fileExtension(path) == ".dataasset";
        }

        // Fog Profiles (docs/specs/S101-vapor.md R1)
        inline static bool isFogProfileFile(const std::string& path) {
            return fileExtension(path) == ".fogprofile";
        }

        // Post-processing Profiles (docs/specs/scene-rendering-controls.md R2)
        inline static bool isPostProcessingProfileFile(const std::string& path) {
            return fileExtension(path) == ".postprofile";
        }

        // Visual Effects (docs/specs/VFX-visual-effects.md R105)
        inline static bool isVfxFile(const std::string& path) {
            return fileExtension(path) == ".vfx";
        }

        // The Animator's assets (S21): controllers, avatar masks, montages
        inline static bool isAnimatorControllerFile(const std::string& path) {
            return fileExtension(path) == ".controller";
        }
        inline static bool isAvatarMaskFile(const std::string& path) {
            return fileExtension(path) == ".mask";
        }
        inline static bool isMontageFile(const std::string& path) {
            return fileExtension(path) == ".montage";
        }
        inline static bool isAnimatorAssetFile(const std::string& path) {
            return isAnimatorControllerFile(path) || isAvatarMaskFile(path) || isMontageFile(path);
        }
        // Vertex Animation assets (VertexAnimatorComponent::animation); their generated mesh is
        // "<name>.vat.glb", a model file
        inline static bool isVertexAnimationFile(const std::string& path) {
            return fileExtension(path) == ".vat";
        }

        // Title Art documents (S80); their baked PNGs ("logo.titleart.png") are images
        inline static bool isTitleArtFile(const std::string& path) {
            return fileExtension(path) == ".titleart";
        }

        // a Mesh Renderer's geometry in a file of its own (S98 F1, model/MeshAsset.h)
        inline static bool isMeshAssetFile(const std::string& path) {
            return fileExtension(path) == ".mesh";
        }

        // a Procedural Material's node graph (S90): editor-only, its bakes are what ships
        inline static bool isProceduralMaterialFile(const std::string& path) {
            return fileExtension(path) == ".procmat";
        }
        // a component Preset (scene-check-presets-build-content R33): editor-only, no build ships it
        inline static bool isPresetFile(const std::string& path) {
            return fileExtension(path) == ".preset";
        }

        // a dialogue graph (dialogue-graphs.md R30): a graph file with its GUID in its JSON
        inline static bool isDialogueFile(const std::string& path) {
            return fileExtension(path) == ".dialogue";
        }

        // the GUID-tracked JSON assets of the animation system: clips, Vertex Animations, Avatar
        // Masks, Animator Controllers (their references follow by GUID: remapClipFilePath)
        inline static bool isGuidJsonAssetFile(const std::string& path) {
            return isAnimationClipFile(path) || isVertexAnimationFile(path) || isAvatarMaskFile(path) || isAnimatorControllerFile(path);
        }

        // (upstream's isAvatarMaskFile / isAnimatorControllerFile: S21's above, the same extensions)

        // Shake Presets (CameraShakerComponent::startPreset, CameraShake.shake("x.shake"))
        inline static bool isShakePresetFile(const std::string& path) {
            return fileExtension(path) == ".shake";
        }

        // Palettes (S43)
        inline static bool isPaletteFile(const std::string& path) {
            return fileExtension(path) == ".palette";
        }

        // Tilesets (S50), and the map files the Tile import reads (.tmj/.tmx Tiled, .ldtk LDtk)
        inline static bool isTilesetFile(const std::string& path) {
            return fileExtension(path) == ".tileset";
        }
        // Tile Rules (S106 R10)
        inline static bool isTileRulesFile(const std::string& path) {
            return fileExtension(path) == ".tilerules";
        }
        inline static bool isTilemapImportFile(const std::string& path) {
            const std::string extension = fileExtension(path);
            return extension == ".tmj" || extension == ".tmx" || extension == ".ldtk";
        }

        // Files referenced relative to the assets directory
        inline static bool isAssetFile(const std::string& path) {
            return isImageFile(path) || isModelFile(path) || isFontFile(path) || isAudioFile(path) ||
                   isHtmlFile(path) || isCssFile(path) || isColorLutFile(path) || isParticleEffectFile(path) || isPoseAnimationFile(path) ||
                   isAnimationClipFile(path) || isAnimatorAssetFile(path) ||
                   isShakePresetFile(path) || isPaletteFile(path) || isTitleArtFile(path) || isMeshAssetFile(path) ||
                   isIesFile(path) || isVfxFile(path);
        }

        inline static bool isScriptFile(const std::string& path) {
             static const std::unordered_set<std::string> scriptExtensions = {
                ".lua", ".cpp", ".cc", ".cxx", ".h", ".hh", ".hpp", ".hxx"
            };

            const std::string ext = fileExtension(path);
            return scriptExtensions.find(ext) != scriptExtensions.end();
        }

        inline static bool isLuaFile(const std::string& path) {
            return fileExtension(path) == ".lua";
        }

        inline static bool isHeaderFile(const std::string& path) {
             static const std::unordered_set<std::string> headerExtensions = {
                ".h", ".hh", ".hpp", ".hxx"
            };

            const std::string ext = fileExtension(path);
            return headerExtensions.find(ext) != headerExtensions.end();
        }

        inline static bool isSourceFile(const std::string& path) {
             static const std::unordered_set<std::string> sourceExtensions = {
                ".cpp", ".cc", ".cxx"
            };

            const std::string ext = fileExtension(path);
            return sourceExtensions.find(ext) != sourceExtensions.end();
        }

        // String-list drag payloads ("external_files", "resource_files") are
        // strings packed back-to-back, each terminated by '\0'. Encoder and
        // decoder live together so every producer/consumer shares one format.
        inline static std::vector<char> encodeStringsPayload(const std::vector<std::string>& strings){
            std::vector<char> payload;
            for (const std::string& value : strings) {
                payload.insert(payload.end(), value.begin(), value.end());
                payload.push_back('\0');
            }
            return payload;
        }

        inline static std::vector<std::string> getStringsFromPayload(const ImGuiPayload* payload){
            std::vector<std::string> receivedStrings;
            if (!payload || !payload->Data || payload->DataSize <= 0) {
                return receivedStrings;
            }

            const char* current = static_cast<const char*>(payload->Data);
            const char* end = current + payload->DataSize;
            while (current < end) {
                // Bounded scan: never run past DataSize even if the final
                // string is missing its terminator.
                const void* terminator = std::memchr(current, '\0', static_cast<size_t>(end - current));
                const char* valueEnd = terminator ? static_cast<const char*>(terminator) : end;
                if (valueEnd != current) {
                    receivedStrings.emplace_back(current, valueEnd);
                }
                current = valueEnd + 1;
            }

            return receivedStrings;
        }
    };
}
