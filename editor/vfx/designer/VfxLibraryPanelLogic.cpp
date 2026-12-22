// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VfxLibraryPanelLogic.h"

#include "vfx/VfxVariations.h"

#include "vfx/VfxCodec.h"
#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxLayerFields.h"

#include <algorithm>
#include <variant>

namespace jasperengine::editor::vfxedit {

namespace {

    constexpr size_t VFX_LIBP_MAX_SLUG = 64;

    // a role the effect has, named by a layer's token field
    std::string vfxLibpRoleOf(const vfx::VfxDocument& doc, const vfx::Layer& layer, std::string_view key) {
        if (!layer.known() || !vfx::findField(layer.type, key)) return std::string();
        const vfx::Value* value = vfx::valueOf(layer, key);
        const std::string* token = value ? std::get_if<std::string>(value) : nullptr;
        return token && doc.gradients.contains(*token) ? *token : std::string();
    }

    bool vfxLibpZero(const vfx::Value& value) {
        if (const float* number = std::get_if<float>(&value)) return *number == 0.0f;
        return false;
    }

    std::string vfxLibpTrim(const std::string& text) {
        size_t a = 0, b = text.size();
        while (a < b && (text[a] == ' ' || text[a] == '\t')) a++;
        while (b > a && (text[b - 1] == ' ' || text[b - 1] == '\t')) b--;
        return text.substr(a, b - a);
    }

}

// ---------------------------------------------------------------- hover preview

bool VfxHoverPreview::hover(const std::string& key, const vfx::VfxDocument& committed, const vfx::Json& ops, const VfxOpContext& context,
                            const ShowFn& show, const RestoreFn& restore, std::string& error) {
    const std::string text = vfx::VfxCodec::write(committed);
    if (key == hovered && text == baseText) return showing;
    hovered = key;
    baseText = text;
    // the copy: the committed document is only read
    vfx::VfxDocument copy = committed;
    VfxOpResult result;
    if (!applyOps(copy, ops, context, result)) {
        error = vfxOpErrorText(result.error);
        if (showing && restore) restore();
        showing = false;
        return false;
    }
    preview = std::move(copy);
    showing = true;
    if (show) show(preview);
    return true;
}

void VfxHoverPreview::end(const RestoreFn& restore) {
    if (showing && restore) restore();
    showing = false;
    hovered.clear();
    baseText.clear();
    preview = vfx::VfxDocument();
}

VfxApplyOutcome vfxApplyLibraryOps(const vfx::VfxDocument& committed, const vfx::Json& ops, const VfxOpContext& context, const std::string& stepName,
                                   const VfxCommitFn& commit, std::string& error, VfxOpResult* result) {
    vfx::VfxDocument next = committed;
    VfxOpResult local;
    VfxOpResult& r = result ? *result : local;
    r = VfxOpResult();
    if (!applyOps(next, ops, context, r)) {
        error = vfxOpErrorText(r.error) + " " + VFX_NOTHING_APPLIED;
        return VfxApplyOutcome::Refused;
    }
    if (!r.changed) return VfxApplyOutcome::Unchanged;
    if (!commit || !commit(next, stepName, error)) return VfxApplyOutcome::Refused;
    return VfxApplyOutcome::Committed;
}

// ---------------------------------------------------------------- kits

VfxKitSlots vfxKitSlotsFromSelection(const vfx::VfxDocument& doc, const std::vector<std::string>& selectedLayers, const std::string& activePath) {
    VfxKitSlots slots;
    const vfx::Layer* primary = nullptr;
    for (auto it = selectedLayers.rbegin(); it != selectedLayers.rend() && !primary; ++it) primary = doc.layers.find(*it);
    if (primary && primary->start.attached() && doc.markers.contains(primary->start.marker)) slots.marker = primary->start.marker;
    if (!activePath.empty() && doc.paths.contains(activePath)) slots.path = activePath;
    else if (primary && primary->hasPlacement && doc.paths.contains(primary->placement.path)) slots.path = primary->placement.path;
    if (primary) {
        slots.role = vfxLibpRoleOf(doc, *primary, "gradient");
        if (slots.role.empty()) slots.role = vfxLibpRoleOf(doc, *primary, "colorRole");
    }
    return slots;
}

vfx::Json vfxUseOp(const VfxLibraryEntry& entry, const VfxKitSlots& slots, double playhead) {
    vfx::Json op = VfxLibrary::useOp(entry);
    if (!slots.marker.empty()) op["at"] = slots.marker;
    else op["at"] = std::max(0.0, playhead);
    if (!slots.path.empty()) op["path"] = slots.path;
    if (!slots.role.empty()) op["role"] = slots.role;
    if (slots.scale != 1.0f) op["scale"] = slots.scale;
    return op;
}

// ---------------------------------------------------------------- variations

std::vector<VfxVariationGroup> vfxVariationFields(const vfx::VfxDocument& doc) {
    std::vector<VfxVariationGroup> groups;
    for (const vfx::Layer* layer : vfx::orderedLayers(doc)) {
        if (!layer->known()) continue;
        VfxVariationGroup group;
        group.layer = layer->id;
        group.name = layer->name.empty() ? layer->id : layer->name;
        for (const vfx::FieldDesc& field : vfx::fieldsOf(layer->type)) {
            if (field.variation == 0.0f && !field.has(vfx::FieldFlag_Seed)) continue;
            const vfx::Value* value = vfx::valueOf(*layer, field.key);
            if (!field.has(vfx::FieldFlag_Seed) && value && vfxLibpZero(*value)) continue;
            group.fields.push_back({layer->id + "." + field.key, field.label});
        }
        if (layer->type == vfx::LayerType::Particles && layer->inlineEmitter.is_object()) {
            for (const VfxParticleVariation& pv : vfxParticleVariations())
                group.fields.push_back({layer->id + "." + pv.key, std::string(pv.module) + " " + pv.key});
        }
        if (!group.fields.empty()) groups.push_back(std::move(group));
    }
    return groups;
}

vfx::Json vfxRandomizeOp(uint32_t seed, float amount, const std::vector<std::string>& locked) {
    vfx::Json op = vfx::Json::object();
    op["op"] = "randomize";
    op["seed"] = seed;
    op["amount"] = amount;
    if (!locked.empty()) op["locked"] = locked;
    return op;
}

// ---------------------------------------------------------------- save to library

std::string vfxLibrarySlug(const std::string& name) {
    std::string slug;
    for (const char ch : name) {
        const char c = (ch >= 'A' && ch <= 'Z') ? (char)(ch - 'A' + 'a') : ch;
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') slug += c;
        else if (!slug.empty() && slug.back() != '_') slug += '_';
        if (slug.size() >= VFX_LIBP_MAX_SLUG) break;
    }
    while (!slug.empty() && slug.back() == '_') slug.pop_back();
    return slug;
}

std::vector<std::string> vfxSplitTags(const std::string& text) {
    std::vector<std::string> tags;
    size_t from = 0;
    while (from <= text.size()) {
        const size_t comma = text.find(',', from);
        std::string tag = vfxLibpTrim(text.substr(from, comma == std::string::npos ? std::string::npos : comma - from));
        for (char& c : tag) {
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        }
        if (!tag.empty() && std::find(tags.begin(), tags.end(), tag) == tags.end()) tags.push_back(tag);
        if (comma == std::string::npos) break;
        from = comma + 1;
    }
    return tags;
}

VfxLibrarySaveRequest vfxSaveRequest(const VfxSaveForm& form, const std::vector<std::string>& selectedLayers) {
    VfxLibrarySaveRequest request;
    request.kind = form.kind;
    request.scope = form.scope;
    request.nameEn = vfxLibpTrim(form.name);
    request.nameJa = vfxLibpTrim(form.nameJa);
    request.slug = vfxLibpTrim(form.slug).empty() ? vfxLibrarySlug(request.nameEn) : vfxLibpTrim(form.slug);
    request.tags = vfxSplitTags(form.tags);
    request.overwrite = form.overwrite;
    if (form.kind != VfxLibraryKind::Starter) request.layers = selectedLayers;
    return request;
}

}
