// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ScriptPropertyAttributes.h"

#include "lua.hpp"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace jasperengine {

    namespace {

        const std::pair<const char*, ScriptPropertyGizmo> kGizmoNames[] = {
            {"radius", ScriptPropertyGizmo::Radius}, {"area", ScriptPropertyGizmo::Area},
            {"points", ScriptPropertyGizmo::Points}, {"path", ScriptPropertyGizmo::Path},
            {"loop", ScriptPropertyGizmo::Loop}, {"link", ScriptPropertyGizmo::Link},
            {"label", ScriptPropertyGizmo::Label}, {"tint", ScriptPropertyGizmo::Tint},
        };

        bool attributesFail(std::string& error, const std::string& message) {
            error = message;
            return false;
        }

        // a number as a person writes it: 4, 0.25, 1e+06
        std::string attributeNumberText(double value) {
            char text[32];
            std::snprintf(text, sizeof(text), "%g", value);
            return text;
        }

        std::string attributeLowered(std::string text) {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        }

        // the entry's `key` when it is a number (has), nil (not has); false for anything else
        bool attributeNumber(lua_State* L, int entry, const char* key, bool& has, double& value, std::string& error) {
            lua_getfield(L, entry, key);
            has = !lua_isnil(L, -1);
            const bool number = lua_type(L, -1) == LUA_TNUMBER;
            if (number) value = lua_tonumber(L, -1);
            lua_pop(L, 1);
            if (has && (!number || !std::isfinite(value))) return attributesFail(error, std::string("`") + key + "` must be a number");
            return true;
        }

        bool attributeString(lua_State* L, int entry, const char* key, std::string& value, std::string& error) {
            lua_getfield(L, entry, key);
            const int kind = lua_type(L, -1);
            if (kind == LUA_TSTRING) value = lua_tostring(L, -1);
            lua_pop(L, 1);
            if (kind != LUA_TNIL && kind != LUA_TSTRING) return attributesFail(error, std::string("`") + key + "` must be a string");
            return true;
        }

        bool attributeBool(lua_State* L, int entry, const char* key, bool& value, std::string& error) {
            lua_getfield(L, entry, key);
            const int kind = lua_type(L, -1);
            if (kind == LUA_TBOOLEAN) value = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);
            if (kind != LUA_TNIL && kind != LUA_TBOOLEAN) return attributesFail(error, std::string("`") + key + "` must be true or false");
            return true;
        }

        bool isNumberType(ScriptPropertyType type) {
            return type == ScriptPropertyType::Int || type == ScriptPropertyType::Float;
        }

        bool isReferenceType(ScriptPropertyType type) {
            return type == ScriptPropertyType::EntityReference || type == ScriptPropertyType::Prefab || type == ScriptPropertyType::Asset;
        }

        // which property types a gizmo draws (list: the property is a list of `value`)
        bool gizmoFits(ScriptPropertyGizmo gizmo, bool list, ScriptPropertyType value) {
            switch (gizmo) {
                case ScriptPropertyGizmo::None: return true;
                case ScriptPropertyGizmo::Radius: return !list && isNumberType(value);
                case ScriptPropertyGizmo::Area: return !list && value == ScriptPropertyType::Vector2;
                case ScriptPropertyGizmo::Points:
                case ScriptPropertyGizmo::Path:
                case ScriptPropertyGizmo::Loop: return list && (value == ScriptPropertyType::Vector2 || value == ScriptPropertyType::Vector3);
                case ScriptPropertyGizmo::Link: return value == ScriptPropertyType::EntityReference;
                case ScriptPropertyGizmo::Label:
                    return !list && (value == ScriptPropertyType::Bool || isNumberType(value) || value == ScriptPropertyType::String ||
                                     value == ScriptPropertyType::Enum);
                case ScriptPropertyGizmo::Tint: return !list && (value == ScriptPropertyType::Color3 || value == ScriptPropertyType::Color4);
            }
            return false;
        }

        const char* gizmoNeeds(ScriptPropertyGizmo gizmo) {
            switch (gizmo) {
                case ScriptPropertyGizmo::Radius: return "an int or float property";
                case ScriptPropertyGizmo::Area: return "a vec2 property";
                case ScriptPropertyGizmo::Points:
                case ScriptPropertyGizmo::Path:
                case ScriptPropertyGizmo::Loop: return "a list of vec2 or vec3";
                case ScriptPropertyGizmo::Link: return "a GameObject reference or a list of them";
                case ScriptPropertyGizmo::Label: return "a bool, int, float, string or enum property";
                case ScriptPropertyGizmo::Tint: return "a color3 or color4 property";
                case ScriptPropertyGizmo::None: break;
            }
            return "";
        }

        int hexDigit(char c) {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        }

        // "#RRGGBB" / "#RRGGBBAA" (the # optional) or {r, g, b[, a]} at index
        bool enumColor(lua_State* L, int index, Vector4& color) {
            if (lua_type(L, index) == LUA_TSTRING) {
                std::string text = lua_tostring(L, index);
                if (!text.empty() && text[0] == '#') text.erase(0, 1);
                if (text.size() != 6 && text.size() != 8) return false;
                float channels[4] = {1, 1, 1, 1};
                for (size_t i = 0; i < text.size(); i += 2) {
                    const int high = hexDigit(text[i]);
                    const int low = hexDigit(text[i + 1]);
                    if (high < 0 || low < 0) return false;
                    channels[i / 2] = static_cast<float>(high * 16 + low) / 255.0f;
                }
                color = Vector4(channels[0], channels[1], channels[2], channels[3]);
                return true;
            }
            if (!lua_istable(L, index)) return false;
            const lua_Integer count = static_cast<lua_Integer>(lua_rawlen(L, index));
            if (count < 3 || count > 4) return false;
            float channels[4] = {1, 1, 1, 1};
            for (lua_Integer i = 1; i <= count; i++) {
                lua_rawgeti(L, index, i);
                const bool number = lua_type(L, -1) == LUA_TNUMBER;
                if (number) channels[i - 1] = static_cast<float>(lua_tonumber(L, -1));
                lua_pop(L, 1);
                if (!number) return false;
            }
            color = Vector4(channels[0], channels[1], channels[2], channels[3]);
            return true;
        }

        std::string enumNamesText(const ScriptPropertyAttributes& attributes) {
            std::string text;
            for (const ScriptEnumOption& option : attributes.enumOptions) text += (text.empty() ? "" : ", ") + option.name;
            return text;
        }

        // the enum module's list, required in L; false with why
        bool loadEnumModule(lua_State* L, const std::string& moduleName, std::vector<ScriptEnumOption>& out, std::string& why) {
            const int top = lua_gettop(L);
            lua_getglobal(L, "require");
            if (!lua_isfunction(L, -1)) {
                lua_settop(L, top);
                why = "require is not available";
                return false;
            }
            lua_pushstring(L, moduleName.c_str());
            if (lua_pcall(L, 1, 1, 0) != LUA_OK) {
                why = lua_tostring(L, -1) ? lua_tostring(L, -1) : "it failed to load";
                lua_settop(L, top);
                return false;
            }
            const bool ok = readScriptEnumOptions(L, lua_gettop(L), out, why);
            if (!ok) why = "it returned no enum list: " + why;
            lua_settop(L, top);
            return ok;
        }

        bool elementUnset(const ScriptPropertyElement& element) {
            if (std::holds_alternative<std::monostate>(element)) return true;
            if (const EntityReference* ref = std::get_if<EntityReference>(&element)) return ref->entity == NULL_ENTITY;
            if (const PrefabAsset* prefab = std::get_if<PrefabAsset>(&element)) return prefab->isEmpty();
            if (const AssetRef* asset = std::get_if<AssetRef>(&element)) return !asset->isSet();
            return false;
        }

        const char* requiredWhat(ScriptPropertyType type) {
            switch (type) {
                case ScriptPropertyType::EntityReference: return "a GameObject";
                case ScriptPropertyType::Prefab: return "a prefab";
                default: return "an asset";
            }
        }

        std::string elementName(const std::string& name, int element) {
            return element < 0 ? name : name + "[" + std::to_string(element) + "]";
        }

        std::string rangeText(const ScriptPropertyAttributes& a) {
            if (a.hasMin && a.hasMax) return "between " + attributeNumberText(a.min) + " and " + attributeNumberText(a.max);
            if (a.hasMin) return "at least " + attributeNumberText(a.min);
            return "at most " + attributeNumberText(a.max);
        }

        // one value (a property's, or an element of its list) checked; an issue appended when it fails
        void checkElement(const std::string& name, int element, ScriptPropertyType type, const ScriptPropertyAttributes& a,
                          const ScriptPropertyElement& value, std::vector<ScriptPropertyIssue>& out) {
            const std::string shown = elementName(name, element);
            if (a.required && isReferenceType(type) && elementUnset(value)) {
                ScriptPropertyIssue issue;
                issue.kind = ScriptPropertyIssueKind::RequiredUnset;
                issue.property = name;
                issue.element = element;
                issue.message = shown + " is required and unset";
                issue.fix = std::string("assign ") + requiredWhat(type) + " to " + shown;
                out.push_back(std::move(issue));
                return;
            }
            if (type == ScriptPropertyType::Enum) {
                const std::string* text = std::get_if<std::string>(&value);
                const std::string stored = text ? *text : std::string();
                if (!a.enumError.empty()) {
                    ScriptPropertyIssue issue;
                    issue.kind = ScriptPropertyIssueKind::InvalidEnum;
                    issue.property = name;
                    issue.element = element;
                    issue.message = shown + " ('" + stored + "') has no list to check against: enum module '" + a.enumModule + "': " + a.enumError;
                    issue.fix = "make '" + a.enumModule + "' a Lua file in the Lua folder whose first line is " + SCRIPT_ENUM_ANNOTATION +
                                " and which returns its names";
                    out.push_back(std::move(issue));
                } else if (a.enumIndex(stored) < 0) {
                    ScriptPropertyIssue issue;
                    issue.kind = ScriptPropertyIssueKind::InvalidEnum;
                    issue.property = name;
                    issue.element = element;
                    issue.message = shown + " is '" + stored + "', not one of " + enumNamesText(a);
                    issue.fix = "set " + shown + " to one of: " + enumNamesText(a);
                    out.push_back(std::move(issue));
                }
                return;
            }
            if (!a.hasRange() || !isNumberType(type)) return;
            double number = 0.0;
            if (const int* i = std::get_if<int>(&value)) number = *i;
            else if (const float* f = std::get_if<float>(&value)) number = *f;
            else return;
            const bool outside = std::isnan(number) || (a.hasMin && number < a.min) || (a.hasMax && number > a.max);
            if (!outside) return;
            ScriptPropertyIssue issue;
            issue.kind = ScriptPropertyIssueKind::OutOfRange;
            issue.property = name;
            issue.element = element;
            issue.message = shown + " is " + attributeNumberText(number) + ", outside its range (" + rangeText(a) + ")";
            issue.fix = "set " + shown + " " + rangeText(a);
            out.push_back(std::move(issue));
        }

    }

    const char* scriptPropertyGizmoName(ScriptPropertyGizmo gizmo) {
        for (const auto& [name, value] : kGizmoNames) {
            if (value == gizmo) return name;
        }
        return "";
    }

    bool scriptPropertyGizmoFromName(const std::string& name, ScriptPropertyGizmo& gizmo) {
        const std::string lower = attributeLowered(name);
        for (const auto& [text, value] : kGizmoNames) {
            if (lower == text) {
                gizmo = value;
                return true;
            }
        }
        return false;
    }

    bool readScriptEnumOptions(lua_State* L, int index, std::vector<ScriptEnumOption>& out, std::string& error) {
        index = lua_absindex(L, index);
        if (!lua_istable(L, index)) return attributesFail(error, "an enum list is a table of names");
        std::vector<ScriptEnumOption> options;
        const lua_Integer count = static_cast<lua_Integer>(lua_rawlen(L, index));
        for (lua_Integer i = 1; i <= count; i++) {
            lua_rawgeti(L, index, i);
            const int item = lua_gettop(L);
            ScriptEnumOption option;
            bool ok = true;
            if (lua_type(L, item) == LUA_TSTRING) {
                option.name = lua_tostring(L, item);
            } else if (lua_istable(L, item)) {
                lua_getfield(L, item, "name");
                if (lua_isnil(L, -1)) {
                    lua_pop(L, 1);
                    lua_rawgeti(L, item, 1);
                }
                if (lua_type(L, -1) == LUA_TSTRING) option.name = lua_tostring(L, -1);
                lua_pop(L, 1);
                lua_getfield(L, item, "color");
                if (lua_isnil(L, -1)) {
                    lua_pop(L, 1);
                    lua_rawgeti(L, item, 2);
                }
                if (!lua_isnil(L, -1)) {
                    option.hasColor = enumColor(L, lua_gettop(L), option.color);
                    if (!option.hasColor) {
                        lua_pop(L, 2);
                        return attributesFail(error, "enum entry " + std::to_string(i) + ": color is \"#RRGGBB\", \"#RRGGBBAA\" or {r, g, b[, a]}");
                    }
                }
                lua_pop(L, 1);
            } else {
                ok = false;
            }
            lua_pop(L, 1);
            if (!ok || option.name.empty()) {
                return attributesFail(error, "enum entry " + std::to_string(i) + " is not a name (a string, or {name = \"Key\", color = \"#FFCC00\"})");
            }
            const bool taken = std::any_of(options.begin(), options.end(), [&](const ScriptEnumOption& o) { return o.name == option.name; });
            if (taken) return attributesFail(error, "enum name '" + option.name + "' is listed twice");
            options.push_back(std::move(option));
        }
        if (options.empty()) return attributesFail(error, "an enum needs at least one name");
        out = std::move(options);
        return true;
    }

    bool readScriptPropertyAttributes(lua_State* L, int entry, ScriptPropertyType type, ScriptPropertyType elementType,
                                      const ScriptEnumResolver& resolveEnum, ScriptPropertyAttributes& out, std::string& error) {
        entry = lua_absindex(L, entry);
        ScriptPropertyAttributes a;
        const bool list = type == ScriptPropertyType::List;
        const ScriptPropertyType value = list ? elementType : type;

        bool hasStep = false;
        if (!attributeNumber(L, entry, "min", a.hasMin, a.min, error) || !attributeNumber(L, entry, "max", a.hasMax, a.max, error) ||
            !attributeNumber(L, entry, "step", hasStep, a.step, error)) {
            return false;
        }
        if ((a.hasRange() || hasStep) && !isNumberType(value)) {
            return attributesFail(error, "`min`, `max` and `step` go with int and float properties (and lists of them)");
        }
        if (a.hasMin && a.hasMax && a.min > a.max) {
            return attributesFail(error, "`min` (" + attributeNumberText(a.min) + ") is above `max` (" + attributeNumberText(a.max) + ")");
        }
        if (hasStep && a.step <= 0.0) return attributesFail(error, "`step` must be above 0");

        if (!attributeString(L, entry, "tooltip", a.tooltip, error) || !attributeString(L, entry, "header", a.header, error) ||
            !attributeBool(L, entry, "multiline", a.multiline, error) || !attributeBool(L, entry, "required", a.required, error)) {
            return false;
        }
        if (a.multiline && value != ScriptPropertyType::String) return attributesFail(error, "`multiline` goes with string properties");
        if (a.required && !isReferenceType(value)) {
            return attributesFail(error, "`required` goes with GameObject references, prefabs and assets (and lists of them)");
        }

        std::string gizmo, unit;
        if (!attributeString(L, entry, "gizmo", gizmo, error) || !attributeString(L, entry, "unit", unit, error)) return false;
        if (!gizmo.empty()) {
            if (!scriptPropertyGizmoFromName(gizmo, a.gizmo)) {
                return attributesFail(error, "`gizmo` \"" + gizmo + "\" is none of radius, area, points, path, loop, link, label, tint");
            }
            if (!gizmoFits(a.gizmo, list, value)) {
                return attributesFail(error, "gizmo = \"" + std::string(scriptPropertyGizmoName(a.gizmo)) + "\" needs " + gizmoNeeds(a.gizmo));
            }
        }
        if (!unit.empty()) {
            const std::string lower = attributeLowered(unit);
            if (lower == "cells") a.unit = ScriptPropertyUnit::Cells;
            else if (lower == "world") a.unit = ScriptPropertyUnit::World;
            else return attributesFail(error, "`unit` is \"cells\" or \"world\"");
            if (a.gizmo != ScriptPropertyGizmo::Radius && a.gizmo != ScriptPropertyGizmo::Area) {
                return attributesFail(error, "`unit` goes with gizmo = \"radius\" or \"area\"");
            }
        }

        lua_getfield(L, entry, "options");
        const int options = lua_gettop(L);
        lua_getfield(L, entry, "enum");
        const int moduleIndex = lua_gettop(L);
        const bool hasOptions = !lua_isnil(L, options);
        const bool hasModule = !lua_isnil(L, moduleIndex);
        bool ok = true;
        if (value != ScriptPropertyType::Enum) {
            if (hasOptions || hasModule) ok = attributesFail(error, "`options` and `enum` go with type = \"enum\" (or a list of = \"enum\")");
        } else if (hasOptions == hasModule) {
            ok = attributesFail(error, hasOptions ? "an enum takes `options` or `enum`, not both"
                                                  : "an enum needs its names: options = {\"Key\", \"Coin\"}, or enum = \"<module>\" (a Lua file whose first line is ---@enum)");
        } else if (hasOptions) {
            ok = readScriptEnumOptions(L, options, a.enumOptions, error);
            if (!ok) error = "`options`: " + error;
        } else if (lua_type(L, moduleIndex) != LUA_TSTRING) {
            ok = attributesFail(error, "`enum` names a Lua module (a string)");
        } else {
            a.enumModule = lua_tostring(L, moduleIndex);
            std::string moduleName;
            if (!resolveEnum) {
                a.enumError = "no enum module can be looked up here";
            } else if (resolveEnum(a.enumModule, moduleName, a.enumError)) {
                a.enumError.clear();
                loadEnumModule(L, moduleName, a.enumOptions, a.enumError);
            } else if (a.enumError.empty()) {
                a.enumError = "not found";
            }
        }
        lua_settop(L, options - 1);
        if (!ok) return false;
        out = std::move(a);
        return true;
    }

    const char* scriptPropertyIssueKindName(ScriptPropertyIssueKind kind) {
        switch (kind) {
            case ScriptPropertyIssueKind::RequiredUnset: return "required_unset";
            case ScriptPropertyIssueKind::InvalidEnum: return "invalid_enum";
            case ScriptPropertyIssueKind::OutOfRange: return "out_of_range";
        }
        return "";
    }

    std::vector<ScriptPropertyIssue> scriptPropertyIssues(const std::string& name, ScriptPropertyType type, ScriptPropertyType elementType,
                                                          const ScriptPropertyAttributes& attributes, const ScriptPropertyValue& value) {
        std::vector<ScriptPropertyIssue> issues;
        if (type != ScriptPropertyType::List) {
            checkElement(name, -1, type, attributes, scriptPropertyElementOf(value), issues);
            return issues;
        }
        const ScriptPropertyList* list = std::get_if<ScriptPropertyList>(&value);
        if (attributes.required && isReferenceType(elementType) && (!list || list->items.empty())) {
            ScriptPropertyIssue issue;
            issue.kind = ScriptPropertyIssueKind::RequiredUnset;
            issue.property = name;
            issue.message = name + " is required and has no elements";
            issue.fix = std::string("add ") + requiredWhat(elementType) + " to " + name;
            issues.push_back(std::move(issue));
            return issues;
        }
        if (!list) return issues;
        for (size_t i = 0; i < list->items.size(); i++) {
            checkElement(name, static_cast<int>(i), elementType, attributes, list->items[i], issues);
        }
        return issues;
    }

    std::vector<ScriptPropertyIssue> scriptPropertyIssues(const ScriptProperty& property) {
        return scriptPropertyIssues(property.name, property.type, property.elementType, property.attributes, property.value);
    }

    ScriptPropertyElement scriptPropertyElementClamped(const ScriptPropertyAttributes& a, const ScriptPropertyElement& element) {
        if (!a.hasRange()) return element;
        if (const float* f = std::get_if<float>(&element)) {
            float v = *f;
            if (std::isnan(v)) v = static_cast<float>(a.hasMin ? a.min : a.max);
            if (a.hasMin && v < a.min) v = static_cast<float>(a.min);
            if (a.hasMax && v > a.max) v = static_cast<float>(a.max);
            return v;
        }
        if (const int* i = std::get_if<int>(&element)) {
            // the whole numbers inside the range (min 0.5 clamps to 1)
            double v = *i;
            if (a.hasMin && v < a.min) v = std::ceil(a.min);
            if (a.hasMax && v > a.max) v = std::floor(a.max);
            v = std::clamp(v, static_cast<double>(INT_MIN), static_cast<double>(INT_MAX));
            return static_cast<int>(v);
        }
        return element;
    }

    ScriptPropertyValue scriptPropertyClamped(const ScriptPropertyAttributes& a, const ScriptPropertyValue& value) {
        if (!a.hasRange()) return value;
        if (const ScriptPropertyList* list = std::get_if<ScriptPropertyList>(&value)) {
            ScriptPropertyList clamped = *list;
            for (ScriptPropertyElement& item : clamped.items) item = scriptPropertyElementClamped(a, item);
            return clamped;
        }
        return scriptPropertyValueOf(scriptPropertyElementClamped(a, scriptPropertyElementOf(value)));
    }

}
