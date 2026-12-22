// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/import/LevelImportScripts.h"

#include "json.hpp"

#include <cctype>
#include <cstdio>

namespace jasperengine::editor::tilemapimport {

    namespace {

        // Lua's double-quoted string, escapes only where Lua needs them
        std::string luaString(const std::string& text) {
            std::string out = "\"";
            for (const char c : text) {
                switch (c) {
                    case '\\': out += "\\\\"; break;
                    case '"': out += "\\\""; break;
                    case '\n': out += "\\n"; break;
                    case '\r': out += "\\r"; break;
                    case '\t': out += "\\t"; break;
                    default:
                        if (static_cast<unsigned char>(c) < 0x20) {
                            char escaped[8];
                            std::snprintf(escaped, sizeof(escaped), "\\%03d", static_cast<int>(static_cast<unsigned char>(c)));
                            out += escaped;
                        } else {
                            out.push_back(c);
                        }
                }
            }
            return out + "\"";
        }

        // the shortest text that reads back as the same double (nlohmann's), so a value written
        // and parsed again is equal
        std::string luaNumber(double value) {
            return nlohmann::json(value).dump();
        }

        // sRGB channels to four significant digits ("#ff8800" -> {1, 0.5333, 0, 1})
        std::string luaColor(const std::string& hex) {
            Vector4 c;
            if (!hexColor(hex, c)) return "{1, 1, 1, 1}";
            const auto channel = [](float v) {
                char text[16];
                std::snprintf(text, sizeof(text), "%.4g", static_cast<double>(v));
                return std::string(text);
            };
            return "{" + channel(c.x) + ", " + channel(c.y) + ", " + channel(c.z) + ", 1}";
        }

        bool isNumber(ImportFieldType type) {
            return type == ImportFieldType::Int || type == ImportFieldType::Float;
        }

        std::string defaultText(const ImportFieldDef& field) {
            const ImportFieldValue& v = field.defaultValue;
            switch (field.type) {
                case ImportFieldType::Int: return std::to_string(v.i);
                case ImportFieldType::Float: return luaNumber(v.f);
                case ImportFieldType::Bool: return v.b ? "true" : "false";
                case ImportFieldType::String:
                case ImportFieldType::Multilines:
                case ImportFieldType::FilePath:
                case ImportFieldType::Enum: return luaString(v.s);
                case ImportFieldType::Color: return luaColor(v.s);
                case ImportFieldType::Point:
                case ImportFieldType::EntityRef: break;
            }
            return {};
        }

        std::string propertyLine(const ImportFieldDef& field) {
            std::string line = "{name = " + luaString(field.name);
            if (field.isArray) line += std::string(", type = \"list\", of = \"") + fieldPropertyType(field.type) + "\"";
            else line += std::string(", type = \"") + fieldPropertyType(field.type) + "\"";
            if (field.type == ImportFieldType::Enum && !field.enumName.empty()) line += ", enum = " + luaString(luaIdentifier(field.enumName, "Enum"));
            // a list's defaults are LDtk's per element: the list starts empty
            if (!field.isArray && field.hasDefault && !field.defaultValue.null) {
                const std::string value = defaultText(field);
                if (!value.empty()) line += ", default = " + value;
            }
            if (isNumber(field.type)) {
                if (field.hasMin) line += ", min = " + (field.type == ImportFieldType::Int ? std::to_string(static_cast<long long>(field.min)) : luaNumber(field.min));
                if (field.hasMax) line += ", max = " + (field.type == ImportFieldType::Int ? std::to_string(static_cast<long long>(field.max)) : luaNumber(field.max));
            }
            if (field.type == ImportFieldType::Multilines && !field.isArray) line += ", multiline = true";
            if (field.type == ImportFieldType::EntityRef && !field.canBeNull) line += ", required = true";
            const std::string gizmo = fittingGizmo(field);
            if (!gizmo.empty()) {
                line += ", gizmo = " + luaString(gizmo);
                if (gizmo == "radius" && field.gizmoUnit == "cells") line += ", unit = \"cells\"";
            }
            if (!field.tooltip.empty()) line += ", tooltip = " + luaString(field.tooltip);
            return line + "}";
        }

    }

    std::string luaIdentifier(const std::string& text, const std::string& fallback) {
        std::string out;
        for (const char c : text) {
            const auto u = static_cast<unsigned char>(c);
            out.push_back(std::isalnum(u) || c == '_' ? c : '_');
        }
        if (out.empty() || out.find_first_not_of('_') == std::string::npos) return fallback;
        if (std::isdigit(static_cast<unsigned char>(out[0]))) out.insert(out.begin(), '_');
        return out;
    }

    bool reservedPropertyName(const std::string& name) {
        return name == "enabled" || name == "isActiveAndEnabled" || name == "gameObject";
    }

    const char* fieldPropertyType(ImportFieldType type) {
        switch (type) {
            case ImportFieldType::Int: return "int";
            case ImportFieldType::Float: return "float";
            case ImportFieldType::Bool: return "bool";
            case ImportFieldType::String:
            case ImportFieldType::Multilines:
            case ImportFieldType::FilePath: return "string";
            case ImportFieldType::Color: return "color4";
            case ImportFieldType::Enum: return "enum";
            case ImportFieldType::Point: return "vec2";
            case ImportFieldType::EntityRef: return "entity";
        }
        return "string";
    }

    std::string fittingGizmo(const ImportFieldDef& field) {
        const std::string& g = field.gizmo;
        if (g == "points" || g == "path" || g == "loop") return field.isArray && field.type == ImportFieldType::Point ? g : std::string();
        if (g == "radius") return !field.isArray && isNumber(field.type) ? g : std::string();
        if (g == "link") return field.type == ImportFieldType::EntityRef ? g : std::string();
        if (g == "tint") return !field.isArray && field.type == ImportFieldType::Color ? g : std::string();
        if (g == "label") {
            const bool scalar = field.type == ImportFieldType::Bool || isNumber(field.type) || field.type == ImportFieldType::String ||
                                field.type == ImportFieldType::Multilines || field.type == ImportFieldType::FilePath || field.type == ImportFieldType::Enum;
            return !field.isArray && scalar ? g : std::string();
        }
        return {};
    }

    std::string fieldsScriptText(const std::string& className, const std::vector<ImportFieldDef>& fields, const std::string& origin) {
        std::string text = "-- " + className + ": " + origin + ", generated by a map import. Yours to edit: an import never writes over it.\n";
        text += "local " + className + " = {\n    properties = {\n";
        for (const ImportFieldDef& field : fields) {
            if (!reservedPropertyName(field.name)) text += "        " + propertyLine(field) + ",\n";
        }
        text += "    },\n}\n\nreturn " + className + "\n";
        return text;
    }

    std::string enumModuleText(const ImportEnum& values) {
        std::string text = "---@enum\n";
        text += "-- " + luaIdentifier(values.name, "Enum") + ": an LDtk enum, generated by a map import (written again when its values change).\n";
        text += "return {\n";
        for (const ImportEnumValue& value : values.values) {
            text += "    {name = " + luaString(value.name);
            if (!value.color.empty()) text += ", color = " + luaString(value.color);
            text += "},\n";
        }
        return text + "}\n";
    }

    PrefabPlacement entityPlacement(const ImportEntityDef& entity, std::vector<std::string>* notes) {
        PrefabPlacement placement;
        Vector4 color;
        if (hexColor(entity.color, color)) placement.color = color;
        if (entity.maxCount > 0) {
            placement.maxPerLevel = entity.maxCount;
            placement.limit = entity.limitBehavior == "prevent" ? PlacementLimit::Prevent : PlacementLimit::MoveExisting;
            if (notes && !entity.limitScope.empty() && entity.limitScope != "level") {
                notes->push_back(entity.identifier + ": LDtk counts its limit of " + std::to_string(entity.maxCount) + " per " + entity.limitScope +
                                 "; the placement block counts it per Level");
            }
            if (notes && entity.limitBehavior == "discard_old") {
                notes->push_back(entity.identifier + ": LDtk discards the oldest past its limit; the placement block moves it (Move Existing)");
            }
        }
        for (const ImportFieldDef& field : entity.fields) {
            if (field.autoChain && field.type == ImportFieldType::EntityRef && !field.isArray) {
                placement.chain = field.name;
                break;
            }
        }
        return placement;
    }

    bool hexColor(const std::string& text, Vector4& out) {
        if (text.size() != 7 || text[0] != '#') return false;
        unsigned int rgb = 0;
        for (size_t i = 1; i < 7; i++) {
            const auto c = static_cast<unsigned char>(text[i]);
            if (!std::isxdigit(c)) return false;
            rgb = rgb * 16 + static_cast<unsigned int>(std::isdigit(c) ? c - '0' : std::tolower(c) - 'a' + 10);
        }
        out = Vector4(static_cast<float>((rgb >> 16) & 0xff) / 255.0f, static_cast<float>((rgb >> 8) & 0xff) / 255.0f,
                      static_cast<float>(rgb & 0xff) / 255.0f, 1.0f);
        return true;
    }

}
