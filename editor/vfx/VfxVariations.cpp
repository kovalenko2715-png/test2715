// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The multiplicative jitter (zero stays zero; colours, timing, paths and curves untouched), the new
// seeds from 1 to 98 and the particle amounts are ported from VFX.LAB js/editor.js
// shuffleVariation(), MIT, (c) 2026 Spellbound Labs (NOTICE.md, "Visual Effects"). Ours hashes
// (seed, layer, field) instead of drawing from one stream.

#include "VfxVariations.h"

#include "math/CurveJson.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxRandom.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <string_view>

namespace jasperengine::editor::vfxedit {

namespace {

    // the hash's index for a field's factor and for a new seed
    constexpr uint32_t VFX_VAR_FACTOR_INDEX = 0;
    constexpr uint32_t VFX_VAR_SEED_INDEX = 1;
    // a grid seed's channel
    constexpr uint32_t VFX_VAR_GRID_CHANNEL = 0x47524944u;

    bool vfxVarNamed(const std::vector<std::string>& names, const std::string& layerId, std::string_view key){
        for (const std::string& n : names){
            if (n == key || n == layerId)
                return true;
            if (n.size() == layerId.size() + 1 + key.size() && n.compare(0, layerId.size(), layerId) == 0 && n[layerId.size()] == '.' &&
                n.compare(layerId.size() + 1, std::string::npos, key) == 0)
                return true;
        }
        return false;
    }

    bool vfxVarWanted(const VfxVariationOptions& o, const std::string& layerId, std::string_view key){
        if (vfxVarNamed(o.locked, layerId, key))
            return false;
        return o.fields.empty() || vfxVarNamed(o.fields, layerId, key);
    }

    float vfxVarFactor(const VfxVariationOptions& o, uint32_t layerHash, uint32_t keyHash, float variation){
        const float u = vfx::hashFloat(o.seed, layerHash, VFX_VAR_FACTOR_INDEX, keyHash) * 2.0f - 1.0f;
        return 1.0f + u * variation * o.amount;
    }

    uint32_t vfxVarSeed(const VfxVariationOptions& o, uint32_t layerHash, uint32_t keyHash){
        return 1u + vfx::hashBits(o.seed, layerHash, VFX_VAR_SEED_INDEX, keyHash) % 98u;
    }

    vfx::Json vfxVarNumber(float value){
        return vfx::Json(curvejson::jsonFloat(value));
    }

    // a number, or the constant and constantMax of a {mode, ...} value, times factor; null when
    // the value is neither. `base` is the object an existing override already holds (merged into).
    vfx::Json vfxVarScale(const vfx::Json& value, const vfx::Json* overrideObject, float factor, float minValue, bool whole){
        const auto scaled = [&](float v){
            float s = std::max(minValue, v * factor);
            if (whole){
                const float r = std::round(s);
                s = v >= 1.0f ? std::max(1.0f, r) : r;
            }
            return vfxVarNumber(s);
        };
        // a zero stays zero: nothing to write
        if (value.is_number())
            return value.get<float>() != 0.0f ? scaled(value.get<float>()) : vfx::Json();
        if (!value.is_object())
            return vfx::Json();
        vfx::Json out = overrideObject && overrideObject->is_object() ? *overrideObject : vfx::Json::object();
        bool any = false;
        for (const char* member : {"constant", "constantMax"}){
            const auto it = value.find(member);
            if (it != value.end() && it->is_number() && it->get<float>() != 0.0f){
                out[member] = scaled(it->get<float>());
                any = true;
            }
        }
        return any ? out : vfx::Json();
    }

    // the module object of an inline emitter's "modules" array, null when absent
    const vfx::Json* vfxVarInlineModule(const vfx::Json& emitter, const char* module){
        const auto modules = emitter.find("modules");
        if (modules == emitter.end() || !modules->is_array())
            return nullptr;
        for (const vfx::Json& m : *modules){
            if (m.is_object()){
                const auto type = m.find("type");
                if (type != m.end() && type->is_string() && type->get<std::string>() == module)
                    return &m;
            }
        }
        return nullptr;
    }

    const vfx::Json* vfxVarMember(const vfx::Json* object, const char* key){
        if (!object || !object->is_object())
            return nullptr;
        const auto it = object->find(key);
        return it != object->end() ? &*it : nullptr;
    }

    void vfxVarParticles(vfx::Layer& layer, const VfxVariationOptions& o, uint32_t layerHash){
        if (!layer.inlineEmitter.is_object())
            return;
        vfx::Json patch = layer.overrides.is_object() ? layer.overrides : vfx::Json::object();
        const vfx::Json* patchModules = vfxVarMember(&patch, "modules");
        if (patchModules && !patchModules->is_object())
            return;     // not the keyed form: leave a patch this build cannot extend alone
        vfx::Json modules = patchModules ? *patchModules : vfx::Json::object();
        bool changed = false;
        for (const VfxParticleVariation& pv : vfxParticleVariations()){
            if (!vfxVarWanted(o, layer.id, pv.key))
                continue;
            const vfx::Json* overrideValue = vfxVarMember(vfxVarMember(&modules, pv.module), pv.key);
            const vfx::Json* inlineValue = vfxVarMember(vfxVarInlineModule(layer.inlineEmitter, pv.module), pv.key);
            const vfx::Json* base = overrideValue ? overrideValue : inlineValue;
            if (!base)
                continue;
            const float factor = vfxVarFactor(o, layerHash, vfx::layerIdHash(std::string(pv.module) + "." + pv.key), pv.variation);
            vfx::Json varied;
            if (std::string_view(pv.key) == "bursts"){
                if (!base->is_array())
                    continue;
                varied = vfx::Json::array();
                bool anyCount = false;
                for (const vfx::Json& burst : *base){
                    vfx::Json b = burst;
                    if (burst.is_object() && burst.contains("count")){
                        vfx::Json count = vfxVarScale(burst["count"], &burst["count"], factor, 0.0f, true);
                        if (!count.is_null()){
                            b["count"] = std::move(count);
                            anyCount = true;
                        }
                    }
                    varied.push_back(std::move(b));
                }
                if (!anyCount)
                    continue;
            }else{
                const float minValue = std::string_view(pv.key) == "startLifetime" ? 0.001f : 0.0f;
                varied = vfxVarScale(*base, overrideValue, factor, minValue, false);
            }
            if (varied.is_null())
                continue;
            if (!modules.contains(pv.module) || !modules[pv.module].is_object())
                modules[pv.module] = vfx::Json::object();
            modules[pv.module][pv.key] = std::move(varied);
            changed = true;
        }
        if (changed)
            patch["modules"] = std::move(modules);

        // an emitter with a fixed seed is re-seeded (0 leaves the seed to the instance)
        const vfx::Json* seed = vfxVarMember(&patch, "seed");
        if (!seed) seed = vfxVarMember(&layer.inlineEmitter, "seed");
        if (seed && seed->is_number() && seed->get<double>() != 0.0 && vfxVarWanted(o, layer.id, "seed")){
            patch["seed"] = vfxVarSeed(o, layerHash, vfx::layerIdHash("seed"));
            changed = true;
        }
        if (changed)
            layer.overrides = std::move(patch);
    }

}

const std::vector<VfxParticleVariation>& vfxParticleVariations(){
    static const std::vector<VfxParticleVariation> list = {
        {"main", "startSpeed", 0.2f},
        {"main", "startSize", 0.18f},
        {"main", "startLifetime", 0.12f},
        {"emission", "rateOverTime", 0.15f},
        {"emission", "bursts", 0.15f},
        {"shape", "radius", 0.2f},
    };
    return list;
}

vfx::VfxDocument randomize(const vfx::VfxDocument& doc, const VfxVariationOptions& options){
    vfx::VfxDocument out = doc;
    for (auto& entry : out.layers){
        vfx::Layer& layer = entry.value;
        if (!layer.known())
            continue;
        const uint32_t layerHash = vfx::layerIdHash(entry.id);
        for (const vfx::FieldDesc& field : vfx::fieldsOf(layer.type)){
            if (!vfx::isVisible(layer, field) || !vfxVarWanted(options, entry.id, field.key))
                continue;
            const uint32_t keyHash = vfx::layerIdHash(field.key);
            if (field.has(vfx::FieldFlag_Seed)){
                vfx::setValue(layer, field.key, vfx::numberValue((float)vfxVarSeed(options, layerHash, keyHash)));
                continue;
            }
            if (field.variation == 0.0f)
                continue;
            const vfx::Value* value = vfx::valueOf(layer, field.key);
            if (!value)
                continue;
            const float factor = vfxVarFactor(options, layerHash, keyHash, field.variation);
            vfx::Value varied;
            if (const float* f = std::get_if<float>(value)){
                varied = vfx::numberValue(*f * factor);
            }else if (const Vector2* v2 = std::get_if<Vector2>(value)){
                varied = vfx::vector2Value(*v2 * factor);
            }else if (const Vector3* v3 = std::get_if<Vector3>(value)){
                varied = vfx::vector3Value(*v3 * factor);
            }else{
                continue;
            }
            vfx::setValue(layer, field.key, varied);
        }
        if (layer.type == vfx::LayerType::Particles)
            vfxVarParticles(layer, options, layerHash);
    }
    return out;
}

vfx::VfxDocument randomize(const vfx::VfxDocument& doc, uint32_t seed, float amount, const std::vector<std::string>& locked){
    VfxVariationOptions options;
    options.seed = seed;
    options.amount = amount;
    options.locked = locked;
    return randomize(doc, options);
}

std::vector<uint32_t> variationGrid(const vfx::VfxDocument& doc, uint32_t baseSeed, size_t count){
    std::vector<uint32_t> seeds;
    const uint32_t docHash = vfx::layerIdHash(doc.guid);
    for (size_t i = 0; i < count; i++){
        uint32_t s = vfx::hashBits(baseSeed, docHash, (uint32_t)i, VFX_VAR_GRID_CHANNEL);
        while (s == 0 || std::find(seeds.begin(), seeds.end(), s) != seeds.end())
            s = vfx::hashMix32(s + 0x9e3779b9u);
        seeds.push_back(s);
    }
    return seeds;
}

}  // namespace jasperengine::editor::vfxedit
