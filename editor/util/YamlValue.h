// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef YAMLVALUE_H
#define YAMLVALUE_H

#include "yaml-cpp/yaml.h"

namespace jasperengine::editor {

    // A YAML::Node member with value semantics, for structs that are copied and assigned whole
    // (import settings, presets, documents). A YAML::Node copy shares its node, and assigning onto a
    // Node that has one writes the SHARED node (yaml-cpp's AssignNode: set_ref, memory merge): a copy
    // handed to a job and assigned there rewrote the original's keys and, from two threads, corrupted
    // the heap. Here a YamlValue copy owns a clone (tags and styles kept), every assignment to a
    // YamlValue rebinds it to a node of its own, and a Node direct-initialised or assigned from one
    // (`YAML::Node n(value)`, `node["k"] = value`) gets a clone (the convert below).
    // Still SHARED, as with any YAML::Node: a Node copy-initialised from a YamlValue (`YAML::Node n =
    // value;`), a by-value YAML::Node parameter or return, and a YAML::Node pushed into a container:
    // those take Node's own copy constructor, so a write through them reaches this value.
    class YamlValue : public YAML::Node {
    public:
        // a node of its own with what `node` holds; no walk for an absent or null one, nor for the
        // fresh empty map a parser starts the unknown keys with (an editor window copies its settings
        // each frame)
        static YAML::Node owned(const YAML::Node& node) {
            if (!node.IsDefined() || (node.IsNull() && node.Tag().empty())) return YAML::Node();
            if (node.IsMap() && node.size() == 0 && node.Tag().empty() && node.Style() == YAML::EmitterStyle::Default)
                return YAML::Node(YAML::NodeType::Map);
            return YAML::Clone(node);
        }

        YamlValue() = default;
        YamlValue(const YAML::Node& node): YAML::Node(owned(node)) {}
        YamlValue(const YamlValue& other): YAML::Node(owned(other)) {}
        // (the moved-from value lets go of the node, so nothing it does later reaches this one)
        YamlValue(YamlValue&& other) noexcept: YAML::Node(static_cast<const YAML::Node&>(other)) { other.reset(); }
        ~YamlValue() = default;

        YamlValue& operator=(const YAML::Node& node) {
            reset(owned(node));
            return *this;
        }
        YamlValue& operator=(const YamlValue& other) {
            if (this != &other) reset(owned(other));
            return *this;
        }
        YamlValue& operator=(YamlValue&& other) noexcept {
            if (this != &other) {
                reset(other);
                other.reset();
            }
            return *this;
        }
    };

}

// yaml-cpp's templated Node constructor and assignment take a YamlValue as a T to convert (before
// the base-class overloads): it converts to a clone, so a node built from one shares nothing with it
namespace YAML {
    template <>
    struct convert<jasperengine::editor::YamlValue> {
        static Node encode(const jasperengine::editor::YamlValue& value) { return jasperengine::editor::YamlValue::owned(value); }
        static bool decode(const Node& node, jasperengine::editor::YamlValue& value) {
            value = node;
            return true;
        }
    };
}

#endif // YAMLVALUE_H
