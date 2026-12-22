// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxBuiltinResources.h"

#include "Project.h"
#include "VfxLibrary.h"
#include "asset/AssetMeta.h"
#include "asset/AssetTypes.h"
#include "asset/Guid.h"
#include "pool/TextureDataPool.h"
#include "texture/Texture.h"
#include "texture/TextureData.h"
#include "texture/TextureImportSettings.h"
#include "util/AssetDatabase.h"
#include "util/FileUtils.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxPatterns.h"
#include "vfx/VfxRender.h"
#include "yaml-cpp/yaml.h"

#include <algorithm>
#include <map>
#include <memory>
#include <system_error>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    constexpr std::string_view VFX_BUILTIN_PATTERNS_DIR = "vfx/patterns/";

    bool vfxBuiltinIsPattern(std::string_view path) {
        return path.substr(0, VFX_BUILTIN_PATTERNS_DIR.size()) == VFX_BUILTIN_PATTERNS_DIR;
    }

    void vfxBuiltinAdd(std::vector<std::string>& out, const std::string& path) {
        if (!vfx::isBuiltinResourcePath(path)) return;
        if (std::find(out.begin(), out.end(), path) == out.end()) out.push_back(path);
    }

    // every string of a JSON value: an inline emitter names its textures in module members, its
    // overrides in the keyed form's (ParticleEffectCodec::applyMergePatch)
    void vfxBuiltinWalk(const vfx::Json& json, std::vector<std::string>& out) {
        if (json.is_string()) {
            vfxBuiltinAdd(out, json.get<std::string>());
        } else if (json.is_object() || json.is_array()) {
            for (const vfx::Json& item : json) vfxBuiltinWalk(item, out);
        }
    }

    // the embedded image of `path` decoded; false when the editor has none or it does not decode
    bool vfxBuiltinDecode(const std::string& path, TextureData& data) {
        std::string bytes;
        if (!vfxedit::vfxBuiltinResource(path, bytes) || bytes.empty()) return false;
        return data.loadTextureFromMemory(reinterpret_cast<unsigned char*>(bytes.data()), (unsigned int)bytes.size());
    }

}

std::vector<std::string> vfxedit::collectBuiltinResources(const vfx::VfxDocument& document) {
    std::vector<std::string> out;
    for (const auto& entry : document.layers) {
        const vfx::Layer& layer = entry.value;
        if (!layer.known()) continue;
        if (vfx::findField(layer.type, "pattern")) {
            if (const char* pattern = vfx::builtinPatternPath(vfx::tokenOf(layer, "pattern"))) vfxBuiltinAdd(out, pattern);
        }
        for (const vfx::FieldDesc& field : vfx::fieldsOf(layer.type)) {
            // a hidden field is not read (Pattern Texture without the Texture pattern)
            if (field.type == vfx::FieldType::Asset && vfx::isVisible(layer, field)) vfxBuiltinAdd(out, vfx::tokenOf(layer, field.key));
        }
        if (layer.type != vfx::LayerType::Particles) continue;
        vfxBuiltinWalk(layer.inlineEmitter, out);
        vfxBuiltinWalk(layer.overrides, out);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string vfxedit::builtinResourceMeta(std::string_view resourcePath) {
    AssetMeta meta;
    meta.guid = Guid::parse(AssetDatabase::generateGuid());
    TextureImportSettings settings;
    if (vfxBuiltinIsPattern(resourcePath)) {
        // R55: 256 x 256 R8, sampled as a threshold mask: kept uncompressed and linear
        settings.type = TextureImportType::SingleChannel;
        settings.srgb = false;
        settings.quality = TextureCookQuality::None;
        settings.maxSize = 256;
    } else {
        settings.alphaIsTransparency = true;
    }
    YAML::Node import(YAML::NodeType::Map);
    import["textureImporter"] = settings.serialize();
    YAML::Emitter out;
    out << YAML::Flow << import;
    meta.setSection("import", out.c_str());
    return meta.serialize();
}

void vfxedit::missingBuiltinWriteItems(const Project& project, const vfx::VfxDocument& document, std::vector<VfxFileWrite>& items) {
    const fs::path assets = project.getAssetsPath();
    const fs::path root = project.getProjectPath();
    for (const std::string& path : collectBuiltinResources(document)) {
        const fs::path target = (assets / FileUtils::pathFromUtf8(path)).lexically_normal();
        std::error_code ec;
        if (fs::exists(target, ec)) continue;
        const bool written = std::any_of(items.begin(), items.end(), [&](const VfxFileWrite& item) {
            const fs::path absolute = item.path.is_absolute() ? item.path : root / item.path;
            return absolute.lexically_normal() == target;
        });
        if (written) continue;
        std::string bytes;
        if (!vfxBuiltinResource(path, bytes)) continue;
        items.push_back({target, std::move(bytes)});
        items.push_back({AssetTypes::metaPathFor(target), builtinResourceMeta(path)});
    }
}

void vfxedit::primeBuiltinTextures(const vfx::VfxDocument& document) {
    // the textures made here: each keeps its pixels in TextureDataPool under its path (a Texture
    // made from data keeps them after its upload) and its pattern's PatternCache entry alive
    static std::map<std::string, std::shared_ptr<Texture>> primed;
    for (const std::string& path : collectBuiltinResources(document)) {
        auto it = primed.find(path);
        if (it == primed.end() || !TextureDataPool::hasTexturePixels(TextureDataPool::get(path), 1)) {
            TextureData data;
            if (!vfxBuiltinDecode(path, data)) continue;
            primed[path] = std::make_shared<Texture>(path, data);
            it = primed.find(path);
        }
        // PatternCache::clear() (a project switch) or a replaced entry: put back each time
        if (vfxBuiltinIsPattern(path)) vfx::PatternCache::put(path, *it->second);
    }
}
