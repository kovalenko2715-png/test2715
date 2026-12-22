// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "NativePluginMerge.h"

#include "Stream.h"
#include "players/PlayerRuntimes.h"
#include "util/FileUtils.h"
#include "util/NativeExportAndroid.h"
#include "util/NativePlugins.h"
#include "util/Sha256.h"

#include "tinyxml2.h"
#include "yaml-cpp/yaml.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <optional>
#include <set>
#include <sstream>

using namespace jasperengine::editor;

namespace {

    namespace fs = std::filesystem;
    namespace NPM = NativePluginMerge;

    std::string mergeLower(std::string text) {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    }

    std::string mergeTrim(const std::string& text) {
        const size_t start = text.find_first_not_of(" \t\r\n");
        if (start == std::string::npos) return std::string();
        return text.substr(start, text.find_last_not_of(" \t\r\n") - start + 1);
    }

    bool mergeHasText(const std::string& text) {
        return text.find_first_not_of(" \t\r\n") != std::string::npos;
    }

    bool isValueName(const std::string& name) {
        if (name.empty() || !(std::isalpha((unsigned char)name[0]) || name[0] == '_')) return false;
        return std::all_of(name.begin(), name.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; });
    }

    void mergeAddUnique(std::vector<std::string>& list, const std::string& value) {
        if (std::find(list.begin(), list.end(), value) == list.end()) list.push_back(value);
    }

    // ---------------------------------------------------------------- plugin.yaml

    struct ManifestReader {
        std::string file;
        std::vector<std::string>& warnings;
        std::string error;

        std::string where(const YAML::Node& node) const {
            return file + ":" + std::to_string(node.Mark().line + 1);
        }

        bool fail(const YAML::Node& node, const std::string& what) {
            if (error.empty()) error = where(node) + ": " + what;
            return false;
        }

        // warns about the keys of `node` not in `known`; false when `node` is not a map
        bool keys(const YAML::Node& node, const std::string& section, const std::set<std::string>& known) {
            if (!node.IsMap()) return fail(node, (section.empty() ? std::string("the file") : section) + " must be a map");
            for (const auto& entry : node) {
                const std::string key = entry.first.as<std::string>();
                if (!known.count(key)) {
                    warnings.push_back(where(entry.first) + ": unknown key " + (section.empty() ? key : section + "." + key) +
                                       " is ignored (written for a newer editor?)");
                }
            }
            return true;
        }

        bool text(const YAML::Node& node, const std::string& key, std::string& out) {
            if (!node) return true;
            if (node.IsNull()) return true;
            if (!node.IsScalar()) return fail(node, key + " must be text");
            out = node.as<std::string>();
            return true;
        }

        bool flag(const YAML::Node& node, const std::string& key, bool& out) {
            if (!node || node.IsNull()) return true;
            const std::string value = node.IsScalar() ? mergeLower(node.as<std::string>()) : std::string();
            if (value == "true" || value == "yes") out = true;
            else if (value == "false" || value == "no") out = false;
            else return fail(node, key + " must be true or false");
            return true;
        }

        bool list(const YAML::Node& node, const std::string& key, std::vector<std::string>& out) {
            out.clear();
            if (!node || node.IsNull()) return true;
            if (!node.IsSequence()) return fail(node, key + " must be a list of text");
            for (const YAML::Node& item : node) {
                if (!item.IsScalar()) return fail(item, key + " must be a list of text");
                const std::string value = mergeTrim(item.as<std::string>());
                if (!value.empty()) out.push_back(value);
            }
            return true;
        }

        bool plist(const YAML::Node& node, const std::string& key, std::map<std::string, NativePlistValue>& out) {
            out.clear();
            if (!node || node.IsNull()) return true;
            if (!node.IsMap()) return fail(node, key + " must be a map of Info.plist keys");
            for (const auto& entry : node) {
                NativePlistValue value;
                if (!entry.first.IsScalar() || !Stream::decodeNativePlistValue(entry.second, value)) {
                    return fail(entry.second, key + "." + entry.first.as<std::string>() +
                                                  " must be text, true/false, a number or a list of text");
                }
                out[entry.first.as<std::string>()] = value;
            }
            return true;
        }
    };

    bool readAndroid(ManifestReader& r, const YAML::Node& node, AndroidProjectSettings& android) {
        if (!node || node.IsNull()) return true;
        if (!r.keys(node, "android", {"gradle_dependencies", "gradle_repositories", "gradle_plugins", "gradle_properties", "permissions",
                                      "manifest_xml", "manifest_application_xml"})) return false;
        return r.list(node["gradle_dependencies"], "android.gradle_dependencies", android.gradleDependencies) &&
               r.list(node["gradle_repositories"], "android.gradle_repositories", android.gradleRepositories) &&
               r.list(node["gradle_plugins"], "android.gradle_plugins", android.gradlePlugins) &&
               r.list(node["gradle_properties"], "android.gradle_properties", android.gradleProperties) &&
               r.list(node["permissions"], "android.permissions", android.extraPermissions) &&
               r.text(node["manifest_xml"], "android.manifest_xml", android.manifestXml) &&
               r.text(node["manifest_application_xml"], "android.manifest_application_xml", android.manifestApplicationXml);
    }

    bool readIos(ManifestReader& r, const YAML::Node& node, IOSProjectSettings& ios) {
        if (!node || node.IsNull()) return true;
        if (!r.keys(node, "ios", {"cocoapods", "swift_packages", "frameworks", "plist_entries", "plist_xml", "entitlements_xml"})) return false;
        if (node["cocoapods"] && !node["cocoapods"].IsNull()) {
            if (!node["cocoapods"].IsSequence()) return r.fail(node["cocoapods"], "ios.cocoapods must be a list of {name, version, source}");
            for (const YAML::Node& item : node["cocoapods"]) {
                NativeCocoaPod pod;
                if (!r.keys(item, "ios.cocoapods[]", {"name", "version", "source"}) || !r.text(item["name"], "ios.cocoapods[].name", pod.name) ||
                    !r.text(item["version"], "ios.cocoapods[].version", pod.version) || !r.text(item["source"], "ios.cocoapods[].source", pod.source))
                    return false;
                pod.name = mergeTrim(pod.name);
                if (pod.name.empty()) return r.fail(item, "ios.cocoapods[] needs a name");
                ios.cocoapods.push_back(pod);
            }
        }
        if (node["swift_packages"] && !node["swift_packages"].IsNull()) {
            if (!node["swift_packages"].IsSequence()) return r.fail(node["swift_packages"], "ios.swift_packages must be a list of {url, version, products}");
            for (const YAML::Node& item : node["swift_packages"]) {
                NativeSwiftPackage package;
                if (!r.keys(item, "ios.swift_packages[]", {"url", "version", "products"}) || !r.text(item["url"], "ios.swift_packages[].url", package.url) ||
                    !r.text(item["version"], "ios.swift_packages[].version", package.version) ||
                    !r.list(item["products"], "ios.swift_packages[].products", package.products))
                    return false;
                package.url = mergeTrim(package.url);
                if (package.url.empty()) return r.fail(item, "ios.swift_packages[] needs a url");
                ios.swiftPackages.push_back(package);
            }
        }
        return r.list(node["frameworks"], "ios.frameworks", ios.frameworks) && r.plist(node["plist_entries"], "ios.plist_entries", ios.plistEntries) &&
               r.text(node["plist_xml"], "ios.plist_xml", ios.plistXml) && r.text(node["entitlements_xml"], "ios.entitlements_xml", ios.entitlementsXml);
    }

    bool readPrivacy(ManifestReader& r, const YAML::Node& node, ApplePrivacy::Manifest& privacy) {
        if (!node || node.IsNull()) return true;
        if (!r.keys(node, "apple.privacy", {"tracking", "tracking_domains", "collected_data", "required_reason_apis"})) return false;
        if (!r.flag(node["tracking"], "apple.privacy.tracking", privacy.tracking) ||
            !r.list(node["tracking_domains"], "apple.privacy.tracking_domains", privacy.trackingDomains))
            return false;
        if (node["collected_data"] && !node["collected_data"].IsNull()) {
            if (!node["collected_data"].IsSequence()) return r.fail(node["collected_data"], "apple.privacy.collected_data must be a list");
            for (const YAML::Node& item : node["collected_data"]) {
                ApplePrivacy::CollectedData data;
                if (!r.keys(item, "apple.privacy.collected_data[]", {"type", "linked", "tracking", "purposes"}) ||
                    !r.text(item["type"], "apple.privacy.collected_data[].type", data.type) ||
                    !r.flag(item["linked"], "apple.privacy.collected_data[].linked", data.linked) ||
                    !r.flag(item["tracking"], "apple.privacy.collected_data[].tracking", data.tracking) ||
                    !r.list(item["purposes"], "apple.privacy.collected_data[].purposes", data.purposes))
                    return false;
                privacy.collectedData.push_back(data);
            }
        }
        if (node["required_reason_apis"] && !node["required_reason_apis"].IsNull()) {
            if (!node["required_reason_apis"].IsSequence()) return r.fail(node["required_reason_apis"], "apple.privacy.required_reason_apis must be a list");
            for (const YAML::Node& item : node["required_reason_apis"]) {
                ApplePrivacy::AccessedApi api;
                if (!r.keys(item, "apple.privacy.required_reason_apis[]", {"type", "reasons"}) ||
                    !r.text(item["type"], "apple.privacy.required_reason_apis[].type", api.type) ||
                    !r.list(item["reasons"], "apple.privacy.required_reason_apis[].reasons", api.reasons))
                    return false;
                privacy.accessedApis.push_back(api);
            }
        }
        privacy = ApplePrivacy::normalized(privacy);
        const std::string invalid = ApplePrivacy::validate(privacy);
        if (!invalid.empty()) return r.fail(node, "apple.privacy: " + invalid);
        return true;
    }

    // ---------------------------------------------------------------- substitution

    // every ${NAME} the plugin declares; the others (${applicationId}) are Gradle's and the merger's
    std::string substituteValues(const std::string& text, const std::map<std::string, std::string>& values) {
        if (text.find("${") == std::string::npos) return text;
        std::string out;
        size_t at = 0;
        while (at < text.size()) {
            const size_t open = text.find("${", at);
            if (open == std::string::npos) break;
            const size_t close = text.find('}', open + 2);
            if (close == std::string::npos) break;
            auto value = values.find(text.substr(open + 2, close - open - 2));
            out += text.substr(at, open - at);
            out += value == values.end() ? text.substr(open, close - open + 1) : value->second;
            at = close + 1;
        }
        return out + text.substr(at);
    }

    void substituteList(std::vector<std::string>& list, const std::map<std::string, std::string>& values) {
        for (std::string& item : list) item = substituteValues(item, values);
    }

    void substitutePlist(std::map<std::string, NativePlistValue>& entries, const std::map<std::string, std::string>& values) {
        for (auto& [key, value] : entries) {
            value.text = substituteValues(value.text, values);
            substituteList(value.items, values);
        }
    }

    NPM::Manifest substituted(NPM::Manifest m, const std::map<std::string, std::string>& values) {
        AndroidProjectSettings& a = m.android;
        for (auto* list : {&a.gradleDependencies, &a.gradleRepositories, &a.gradlePlugins, &a.gradleProperties, &a.extraPermissions})
            substituteList(*list, values);
        a.manifestXml = substituteValues(a.manifestXml, values);
        a.manifestApplicationXml = substituteValues(a.manifestApplicationXml, values);
        for (NativeCocoaPod& pod : m.ios.cocoapods) {
            pod.version = substituteValues(pod.version, values);
            pod.source = substituteValues(pod.source, values);
        }
        for (NativeSwiftPackage& package : m.ios.swiftPackages) {
            package.url = substituteValues(package.url, values);
            package.version = substituteValues(package.version, values);
        }
        substituteList(m.ios.frameworks, values);
        substitutePlist(m.ios.plistEntries, values);
        m.ios.plistXml = substituteValues(m.ios.plistXml, values);
        m.ios.entitlementsXml = substituteValues(m.ios.entitlementsXml, values);
        substituteList(m.macos.frameworks, values);
        substitutePlist(m.macos.plistEntries, values);
        substituteList(m.privacy.trackingDomains, values);
        substituteList(m.scriptUrls, values);
        return m;
    }

    std::string plistText(const NativePlistValue& value) {
        switch (value.kind) {
            case NativePlistValue::Kind::Bool: return value.flag ? "true" : "false";
            case NativePlistValue::Kind::Integer: return std::to_string(value.integer);
            case NativePlistValue::Kind::Real: {
                std::ostringstream out;
                out.imbue(std::locale::classic());
                out << value.real;
                return out.str();
            }
            case NativePlistValue::Kind::StringArray: {
                std::string text = "[";
                for (size_t i = 0; i < value.items.size(); i++) text += (i ? ", " : "") + value.items[i];
                return text + "]";
            }
            case NativePlistValue::Kind::String: break;
        }
        return value.text;
    }

    // ---------------------------------------------------------------- the merge

    struct PluginMerger {
        NPM::Effective& e;

        void item(const std::string& platform, const std::string& key, const std::string& value, const std::string& from) {
            for (NPM::Item& existing : e.items) {
                if (existing.platform == platform && existing.key == key && existing.value == value) {
                    mergeAddUnique(existing.from, from);
                    return;
                }
            }
            e.items.push_back({platform, key, value, {from}});
        }

        void conflict(const std::vector<std::string>& platforms, const std::string& key, const std::string& a, const std::string& b,
                      const std::string& message) {
            e.conflicts.push_back({platforms, key, {a, b}, message});
        }

        // "AdsKit" / "the project-wide settings"
        static std::string sourceName(const std::string& source) {
            return source == NPM::PROJECT ? "the project-wide settings" : source;
        }

        // Project Settings > Native Plugins > Android > Gradle Dependencies (android.gradle_dependencies)
        static std::string settingPlace(const std::string& key) {
            static const std::map<std::string, std::string> places = {
                {"android.gradle_dependencies", "Android > Gradle Dependencies"},
                {"android.gradle_plugins", "Android > Gradle Plugins"},
                {"android.gradle_properties", "Android > Gradle Properties"},
                {"ios.cocoapods", "iOS > CocoaPods"},
                {"ios.swift_packages", "iOS > Swift Packages"},
                {"ios.plist_entries", "iOS > Info.plist Entries"},
                {"macos.plist_entries", "macOS > Info.plist Entries"},
            };
            auto it = places.find(key);
            return "Project Settings > Native Plugins > " + (it == places.end() ? key : it->second) + " (" + key + ")";
        }

        // A versioned entry: id and version ("a:b:1.0" -> "a:b", "1.0"); nullopt for verbatim text
        using Parse = std::optional<std::pair<std::string, std::string>> (*)(const std::string&);

        struct Versioned {
            std::string version;
            std::string text;                 // the entry as first written
            std::vector<std::string> from;
            bool project = false;
        };

        // Maven coordinates, Gradle plugins: the same id and version from several sources is one
        // entry; different versions from two plugins are a conflict; a project-wide entry wins
        void versioned(const std::string& platform, const std::string& key, std::vector<std::string>& out,
                       const std::vector<std::pair<std::string, std::vector<std::string>>>& plugins, Parse parse) {
            std::map<std::string, Versioned> byId;
            std::map<std::string, std::vector<std::string>> verbatim;   // text -> sources
            for (const std::string& entry : out) {
                if (auto parsed = parse(entry)) byId.emplace(parsed->first, Versioned{parsed->second, entry, {NPM::PROJECT}, true});
                else mergeAddUnique(verbatim[entry], NPM::PROJECT);
                item(platform, key, entry, NPM::PROJECT);
            }
            for (const auto& [plugin, entries] : plugins) {
                for (const std::string& entry : entries) {
                    const auto parsed = parse(entry);
                    if (!parsed) {
                        if (verbatim.count(entry) == 0) out.push_back(entry);
                        mergeAddUnique(verbatim[entry], plugin);
                        item(platform, key, entry, plugin);
                        continue;
                    }
                    auto it = byId.find(parsed->first);
                    if (it == byId.end()) {
                        byId.emplace(parsed->first, Versioned{parsed->second, entry, {plugin}, false});
                        out.push_back(entry);
                        item(platform, key, entry, plugin);
                        continue;
                    }
                    Versioned& existing = it->second;
                    if (existing.project) {
                        if (existing.version != parsed->second) {
                            e.notes.push_back("The project-wide " + existing.text + " (" + key + ") overrides " + plugin + "'s " + parsed->second);
                        }
                        item(platform, key, existing.text, plugin);
                        continue;
                    }
                    if (existing.version == parsed->second) {
                        mergeAddUnique(existing.from, plugin);
                        item(platform, key, existing.text, plugin);
                        continue;
                    }
                    conflict({platform}, key, existing.from.front(), plugin,
                             existing.from.front() + " wants " + existing.text + ", " + plugin + " wants " + parsed->second + ": pin one version in " +
                                 settingPlace(key) + ", or remove one of the plugins");
                }
            }
        }

        // Lists of names: union in order, duplicates removed
        void names(const std::string& platform, const std::string& key, std::vector<std::string>& out,
                   const std::vector<std::pair<std::string, std::vector<std::string>>>& plugins) {
            for (const std::string& entry : out) item(platform, key, entry, NPM::PROJECT);
            for (const auto& [plugin, entries] : plugins) {
                for (const std::string& entry : entries) {
                    if (std::find(out.begin(), out.end(), entry) == out.end()) out.push_back(entry);
                    item(platform, key, entry, plugin);
                }
            }
        }

        // gradle_properties "key=value" lines: equal values merge, different ones from two
        // plugins are a conflict, a project-wide value wins
        void properties(const std::string& platform, const std::string& key, std::vector<std::string>& out,
                        const std::vector<std::pair<std::string, std::vector<std::string>>>& plugins) {
            auto split = [](const std::string& line) {
                const size_t eq = line.find('=');
                return std::make_pair(mergeTrim(line.substr(0, eq)), eq == std::string::npos ? std::string() : mergeTrim(line.substr(eq + 1)));
            };
            std::map<std::string, Versioned> byKey;
            for (const std::string& line : out) {
                byKey.emplace(split(line).first, Versioned{split(line).second, line, {NPM::PROJECT}, true});
                item(platform, key, line, NPM::PROJECT);
            }
            for (const auto& [plugin, lines] : plugins) {
                for (const std::string& line : lines) {
                    const auto [name, value] = split(line);
                    auto it = byKey.find(name);
                    if (it == byKey.end()) {
                        byKey.emplace(name, Versioned{value, line, {plugin}, false});
                        out.push_back(line);
                        item(platform, key, line, plugin);
                    } else if (it->second.project) {
                        if (it->second.version != value) e.notes.push_back("The project-wide " + it->second.text + " (" + key + ") overrides " + plugin + "'s " + line);
                        item(platform, key, it->second.text, plugin);
                    } else if (it->second.version == value) {
                        item(platform, key, it->second.text, plugin);
                    } else {
                        conflict({platform}, key, it->second.from.front(), plugin,
                                 it->second.from.front() + " wants " + it->second.text + ", " + plugin + " wants " + line + ": set " + name + " in " +
                                     settingPlace(key) + ", or remove one of the plugins");
                    }
                }
            }
        }

        // Info.plist entries: as properties, by key
        void plistEntries(const std::string& platform, const std::string& key, std::map<std::string, NativePlistValue>& out,
                          const std::vector<std::pair<std::string, const std::map<std::string, NativePlistValue>*>>& plugins) {
            std::map<std::string, std::string> owner;
            for (const auto& [name, value] : out) {
                owner[name] = NPM::PROJECT;
                item(platform, key, name + " = " + plistText(value), NPM::PROJECT);
            }
            for (const auto& [plugin, entries] : plugins) {
                for (const auto& [name, value] : *entries) {
                    auto it = out.find(name);
                    if (it == out.end()) {
                        out[name] = value;
                        owner[name] = plugin;
                        item(platform, key, name + " = " + plistText(value), plugin);
                    } else if (owner[name] == NPM::PROJECT) {
                        if (it->second != value) {
                            e.notes.push_back("The project-wide " + name + " (" + key + ") overrides " + plugin + "'s " + plistText(value));
                        }
                        item(platform, key, name + " = " + plistText(it->second), plugin);
                    } else if (it->second == value) {
                        item(platform, key, name + " = " + plistText(value), plugin);
                    } else {
                        conflict({platform}, key, owner[name], plugin,
                                 owner[name] + " wants " + name + " = " + plistText(it->second) + ", " + plugin + " wants " + plistText(value) +
                                     ": set " + name + " in " + settingPlace(key) + ", or remove one of the plugins");
                    }
                }
            }
        }

        // ---- XML fragments: concatenated after the project's, in plugin order

        struct XmlEntry {
            std::string printed;   // the element as tinyxml2 prints it
            std::string source;
        };

        static std::string printed(const tinyxml2::XMLNode* node) {
            tinyxml2::XMLPrinter printer(nullptr, true);
            node->Accept(&printer);
            return printer.CStr();
        }

        static std::string attribute(const tinyxml2::XMLElement* element, const char* name) {
            const char* value = element->Attribute(name);
            return value ? value : std::string();
        }

        // Android: <meta-data android:name> and <uses-permission android:name> declared twice.
        // An identical second one is dropped (the manifest merger refuses duplicates in one
        // manifest); a different one is a conflict naming both sources.
        void androidFragment(const std::string& key, std::string& out, const std::vector<std::pair<std::string, std::string>>& fragments) {
            std::map<std::string, XmlEntry> seen;
            auto scan = [&](const std::string& source, const std::string& xml, bool drop) -> std::string {
                tinyxml2::XMLDocument doc;
                const std::string wrapped = "<jasper-fragment>" + xml + "</jasper-fragment>";
                if (doc.Parse(wrapped.c_str()) != tinyxml2::XML_SUCCESS || !doc.RootElement()) return xml;
                bool dropped = false;
                std::vector<tinyxml2::XMLNode*> remove;
                for (tinyxml2::XMLElement* element = doc.RootElement()->FirstChildElement(); element; element = element->NextSiblingElement()) {
                    const std::string tag = element->Name();
                    if (tag != "meta-data" && tag != "uses-permission") continue;
                    const std::string name = attribute(element, "android:name");
                    if (name.empty()) continue;
                    const std::string id = tag + " " + name;
                    const std::string text = printed(element);
                    auto it = seen.find(id);
                    if (it == seen.end()) {
                        seen.emplace(id, XmlEntry{text, source});
                        continue;
                    }
                    if (it->second.printed == text) {
                        if (drop) {
                            remove.push_back(element);
                            dropped = true;
                        }
                        item("android", key, "<" + id + ">", source);
                        continue;
                    }
                    conflict({"android"}, key, it->second.source, source,
                             sourceName(it->second.source) + " and " + sourceName(source) + " declare <" + tag + " android:name=\"" + name +
                                 "\"> differently (" + key + "): keep one, or remove one of the plugins");
                }
                if (!dropped) return xml;
                for (tinyxml2::XMLNode* node : remove) doc.RootElement()->DeleteChild(node);
                std::string text;
                for (const tinyxml2::XMLNode* node = doc.RootElement()->FirstChild(); node; node = node->NextSibling()) text += printed(node) + "\n";
                return text;
            };
            if (mergeHasText(out)) {
                scan(NPM::PROJECT, out, false);
                item("android", key, mergeTrim(out), NPM::PROJECT);
            }
            for (const auto& [plugin, xml] : fragments) {
                if (!mergeHasText(xml)) continue;
                const std::string kept = scan(plugin, xml, true);
                if (!mergeHasText(kept)) continue;
                item("android", key, mergeTrim(kept), plugin);
                if (mergeHasText(out) && out.back() != '\n') out += "\n";
                out += kept;
            }
        }

        // Info.plist / entitlements XML: a top-level <key> given two different values
        void plistFragment(const std::vector<std::string>& platforms, const std::string& key, std::string& out,
                           const std::vector<std::pair<std::string, std::string>>& fragments) {
            std::map<std::string, XmlEntry> seen;
            auto scan = [&](const std::string& source, const std::string& xml) {
                tinyxml2::XMLDocument doc;
                const std::string wrapped = "<jasper-fragment>" + xml + "</jasper-fragment>";
                if (doc.Parse(wrapped.c_str()) != tinyxml2::XML_SUCCESS || !doc.RootElement()) return;
                for (const tinyxml2::XMLElement* element = doc.RootElement()->FirstChildElement("key"); element;
                     element = element->NextSiblingElement("key")) {
                    const std::string name = mergeTrim(element->GetText() ? element->GetText() : "");
                    const tinyxml2::XMLElement* value = element->NextSiblingElement();
                    const std::string text = value ? printed(value) : std::string();
                    auto it = seen.find(name);
                    if (it == seen.end()) seen.emplace(name, XmlEntry{text, source});
                    else if (it->second.printed != text) {
                        conflict(platforms, key, it->second.source, source,
                                 sourceName(it->second.source) + " and " + sourceName(source) + " give the key " + name + " different values (" + key +
                                     "): keep one, or remove one of the plugins");
                    }
                }
            };
            if (mergeHasText(out)) {
                scan(NPM::PROJECT, out);
                item(platforms.front(), key, mergeTrim(out), NPM::PROJECT);
            }
            for (const auto& [plugin, xml] : fragments) {
                if (!mergeHasText(xml)) continue;
                scan(plugin, xml);
                item(platforms.front(), key, mergeTrim(xml), plugin);
                if (mergeHasText(out) && out.back() != '\n') out += "\n";
                out += xml;
            }
        }
    };

    std::optional<std::pair<std::string, std::string>> mavenCoordinate(const std::string& entry) {
        const std::string text = mergeTrim(entry);
        if (std::count(text.begin(), text.end(), ':') < 2 || text.find_first_of(" \t\"'(){}") != std::string::npos) return std::nullopt;
        // group:name:version[:classifier][@type]: the id is everything but the version
        const size_t first = text.find(':');
        const size_t second = text.find(':', first + 1);
        size_t end = text.find_first_of(":@", second + 1);
        if (end == std::string::npos) end = text.size();
        return std::make_pair(text.substr(0, second) + text.substr(end), text.substr(second + 1, end - second - 1));
    }

    std::optional<std::pair<std::string, std::string>> gradlePlugin(const std::string& entry) {
        const std::string text = mergeTrim(entry);
        const size_t colon = text.rfind(':');
        if (colon == std::string::npos) return std::make_pair(text, std::string());
        return std::make_pair(text.substr(0, colon), text.substr(colon + 1));
    }

}

// ---------------------------------------------------------------- public

bool NPM::ValueSpec::appliesTo(const std::string& platform) const {
    if (platforms.empty() || platform == "all") return true;
    for (const std::string& p : platforms) {
        if (p == platform || (p == "apple" && (platform == "ios" || platform == "macos"))) return true;
    }
    return false;
}

bool NPM::MissingValue::appliesTo(const std::string& platform) const {
    if (platform == "all") return true;
    for (const std::string& p : platforms) {
        if (p == platform || (p == "apple" && (platform == "ios" || platform == "macos"))) return true;
    }
    return false;
}

bool NPM::isPluginName(const std::string& name) {
    if (name.empty() || !std::isalpha((unsigned char)name[0])) return false;
    if (!std::all_of(name.begin(), name.end(), [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '-'; })) return false;
    const auto& reserved = NativePlugins::platformNames();
    return std::find(reserved.begin(), reserved.end(), mergeLower(name)) == reserved.end();
}

bool NPM::parseManifest(const std::string& text, const std::string& file, const std::string& folderName, Manifest& out,
                        std::vector<std::string>& warnings, std::string& error) {
    out = Manifest();
    out.name = folderName;
    YAML::Node root;
    try {
        root = YAML::Load(text);
    } catch (const YAML::Exception& e) {
        error = file + ":" + std::to_string(e.mark.line + 1) + ": not valid YAML (" + e.msg + ")";
        return false;
    }
    ManifestReader r{file, warnings, std::string()};
    if (!root || root.IsNull()) {
        error = file + " is empty: it needs at least schemaVersion: 1 and name: " + folderName;
        return false;
    }
    try {
        if (!r.keys(root, "", {"schemaVersion", "name", "version", "description", "values", "android", "ios", "macos", "apple", "web"})) {
            error = r.error;
            return false;
        }
        if (root["schemaVersion"]) {
            const std::string schema = root["schemaVersion"].IsScalar() ? root["schemaVersion"].as<std::string>() : std::string();
            char* end = nullptr;
            const long major = std::strtol(schema.c_str(), &end, 10);
            if (schema.empty() || end == schema.c_str() || major < 1) {
                error = r.where(root["schemaVersion"]) + ": schemaVersion must be a number (1)";
                return false;
            }
            if (major > SCHEMA_VERSION) {
                error = file + " is schema " + std::to_string(major) + "; this editor (JasperEngine " + PlayerRuntimes::editorVersion() +
                        ") reads schema " + std::to_string(SCHEMA_VERSION) + ": open the project in an editor that reads plugin.yaml schema " +
                        std::to_string(major) + " or remove the folder";
                return false;
            }
            out.schemaVersion = static_cast<int>(major);
        }
        std::string name;
        if (!r.text(root["name"], "name", name)) {
            error = r.error;
            return false;
        }
        if (!name.empty() && mergeLower(name) != mergeLower(folderName)) {
            error = r.where(root["name"]) + ": name " + name + " must equal the folder's name, " + folderName;
            return false;
        }
        if (!r.text(root["version"], "version", out.version) || !r.text(root["description"], "description", out.description)) {
            error = r.error;
            return false;
        }
        if (root["values"] && !root["values"].IsNull()) {
            if (!root["values"].IsSequence()) {
                error = r.where(root["values"]) + ": values must be a list of {name, required, default, platforms, description}";
                return false;
            }
            std::set<std::string> names;
            for (const YAML::Node& item : root["values"]) {
                ValueSpec value;
                if (!r.keys(item, "values[]", {"name", "required", "default", "platforms", "description"}) ||
                    !r.text(item["name"], "values[].name", value.name) || !r.flag(item["required"], "values[].required", value.required) ||
                    !r.list(item["platforms"], "values[].platforms", value.platforms) ||
                    !r.text(item["description"], "values[].description", value.description)) {
                    error = r.error;
                    return false;
                }
                if (item["default"] && !item["default"].IsNull()) {
                    if (!r.text(item["default"], "values[].default", value.defaultValue)) {
                        error = r.error;
                        return false;
                    }
                    value.hasDefault = true;
                }
                if (!isValueName(value.name)) {
                    error = r.where(item) + ": values[].name \"" + value.name + "\" must be a NAME (letters, digits, _), used as ${NAME}";
                    return false;
                }
                if (!names.insert(value.name).second) {
                    error = r.where(item) + ": the value " + value.name + " is declared twice";
                    return false;
                }
                for (const std::string& platform : value.platforms) {
                    if (platform != "android" && platform != "ios" && platform != "macos" && platform != "apple" && platform != "web") {
                        error = r.where(item) + ": values[].platforms: unknown platform \"" + platform + "\" (android, ios, macos, apple, web)";
                        return false;
                    }
                }
                out.values.push_back(value);
            }
        }
        if (!readAndroid(r, root["android"], out.android) || !readIos(r, root["ios"], out.ios)) {
            error = r.error;
            return false;
        }
        if (root["macos"] && !root["macos"].IsNull()) {
            const YAML::Node macos = root["macos"];
            if (!r.keys(macos, "macos", {"frameworks", "plist_entries"}) || !r.list(macos["frameworks"], "macos.frameworks", out.macos.frameworks) ||
                !r.plist(macos["plist_entries"], "macos.plist_entries", out.macos.plistEntries)) {
                error = r.error;
                return false;
            }
        }
        if (root["apple"] && !root["apple"].IsNull()) {
            if (!r.keys(root["apple"], "apple", {"privacy"}) || !readPrivacy(r, root["apple"]["privacy"], out.privacy)) {
                error = r.error;
                return false;
            }
        }
        if (root["web"] && !root["web"].IsNull()) {
            if (!r.keys(root["web"], "web", {"script_urls"}) || !r.list(root["web"]["script_urls"], "web.script_urls", out.scriptUrls)) {
                error = r.error;
                return false;
            }
        }
    } catch (const YAML::Exception& e) {
        error = file + ":" + std::to_string(e.mark.line + 1) + ": " + e.msg;
        return false;
    }
    return true;
}

std::string NPM::manifestTemplate(const std::string& name) {
    std::string s;
    s += "# A drop-in native plugin (docs/mcp/guide/native-bridge.md, jasper://docs/native-bridge).\n";
    s += "# Its platform folders (android/, apple/, ios/, macos/, web/, cpp/) follow the rules of the flat ones,\n";
    s += "# mocks/*.lua answer in the editor. Every key below is optional; each has the meaning of the\n";
    s += "# project-wide setting of the same name. Builds merge them with the project's settings; deleting\n";
    s += "# this folder removes all of it from the next build.\n";
    s += "schemaVersion: 1\n";
    s += "name: " + name + "\n";
    s += "version: 0.1.0\n";
    s += "description: \"\"\n";
    s += "# Values each project fills in (Project Settings > Native Plugins > " + name + "), used as ${NAME}:\n";
    s += "values: []\n";
    s += "#  - {name: APP_ID, required: true, platforms: [android], description: \"The SDK's app ID\"}\n";
    s += "android:\n";
    s += "  gradle_dependencies: []      # \"group:name:version\"\n";
    s += "  gradle_repositories: []      # Maven repository URLs\n";
    s += "  gradle_plugins: []           # \"plugin.id:version\"\n";
    s += "  gradle_properties: []        # \"key=value\"\n";
    s += "  permissions: []              # full names: com.google.android.gms.permission.AD_ID\n";
    s += "  manifest_xml: \"\"             # XML inside <manifest>, before <application>\n";
    s += "  manifest_application_xml: \"\" # XML inside <application>: <meta-data android:name=\"...\" android:value=\"${APP_ID}\"/>\n";
    s += "ios:\n";
    s += "  cocoapods: []                # {name: Pod, version: \"~> 1.0\"}\n";
    s += "  swift_packages: []           # {url: https://..., version: 1.0.0, products: [Product]}\n";
    s += "  frameworks: []               # \"StoreKit\"; \"Name?\" = weak\n";
    s += "  plist_entries: {}            # Info.plist keys\n";
    s += "  plist_xml: \"\"\n";
    s += "  entitlements_xml: \"\"\n";
    s += "macos:\n";
    s += "  frameworks: []\n";
    s += "  plist_entries: {}\n";
    s += "apple:\n";
    s += "  privacy: {tracking: false, tracking_domains: [], collected_data: [], required_reason_apis: []}\n";
    s += "web:\n";
    s += "  script_urls: []\n";
    return s;
}

std::string NPM::androidModuleName(const std::string& plugin) {
    return "np-" + plugin;
}

std::vector<std::string> NPM::androidConfigFiles(const std::vector<std::string>& androidFiles) {
    std::vector<std::string> out;
    for (const std::string& file : androidFiles) {
        if (file.find('/') == std::string::npos && mergeLower(fs::path(file).extension().string()) == ".json") out.push_back(file);
    }
    return out;
}

std::vector<std::string> NPM::Effective::androidModules() const {
    std::vector<std::string> out;
    for (const Plugin& plugin : plugins) {
        if (!plugin.error.empty()) continue;
        auto files = plugin.files.find("android");
        if (files == plugin.files.end()) continue;
        const std::vector<std::string> config = NativePluginMerge::androidConfigFiles(files->second);
        if (files->second.size() > config.size()) out.push_back(plugin.name);
    }
    return out;
}

std::string NPM::Effective::errorFor(const std::string& platform) const {
    std::vector<std::string> lines;
    for (const Plugin& plugin : plugins) {
        if (!plugin.error.empty()) lines.push_back("Plugin " + plugin.name + ": " + plugin.error);
    }
    for (const Conflict& conflict : conflicts) {
        const bool applies = platform == "all" || conflict.platforms.empty() ||
                             std::find(conflict.platforms.begin(), conflict.platforms.end(), platform) != conflict.platforms.end();
        if (applies) lines.push_back(conflict.message);
    }
    for (const MissingValue& value : missing) {
        if (value.appliesTo(platform)) lines.push_back(value.message);
    }
    std::string text;
    std::set<std::string> written;
    for (const std::string& line : lines) {
        if (!written.insert(line).second) continue;
        text += (text.empty() ? "" : "\n") + line;
    }
    return text;
}

NPM::Effective NPM::merge(const ProjectInput& project, std::vector<Plugin> plugins) {
    Effective e;
    e.android = project.android;
    e.ios = project.ios;
    e.macos = project.macos;
    e.web = project.web;
    e.privacy = ApplePrivacy::normalized(project.privacy);
    std::stable_sort(plugins.begin(), plugins.end(), [](const Plugin& a, const Plugin& b) { return mergeLower(a.name) < mergeLower(b.name); });

    // the values, then each plugin's entries with them substituted
    std::vector<std::pair<std::string, Manifest>> manifests;
    for (Plugin& plugin : plugins) {
        if (!plugin.error.empty()) continue;
        std::map<std::string, std::string> values;
        auto stored = project.values.find(plugin.name);
        for (const ValueSpec& spec : plugin.manifest.values) {
            std::string value;
            if (stored != project.values.end() && stored->second.count(spec.name)) value = stored->second.at(spec.name);
            if (value.empty() && spec.hasDefault) value = spec.defaultValue;
            if (value.empty() && spec.required) {
                MissingValue missing;
                missing.plugin = plugin.name;
                missing.value = spec.name;
                // a value for every platform applies where the plugin contributes
                missing.platforms = spec.platforms.empty() ? plugin.platforms : spec.platforms;
                missing.message = "Plugin " + plugin.name + " needs " + spec.name + ": set it in Project Settings > Native Plugins > " + plugin.name;
                e.missing.push_back(missing);
            }
            values[spec.name] = value;
        }
        e.substituted[plugin.name] = values;
        const Manifest m = substituted(plugin.manifest, values);
        // XML fragments are checked as the project-wide ones are
        const std::string file = "plugins/native/" + plugin.name + "/plugin.yaml";
        const std::pair<std::string, const std::string*> fragments[] = {
            {"android.manifest_xml", &m.android.manifestXml}, {"android.manifest_application_xml", &m.android.manifestApplicationXml},
            {"ios.plist_xml", &m.ios.plistXml}, {"ios.entitlements_xml", &m.ios.entitlementsXml}};
        for (const auto& [key, xml] : fragments) {
            const std::string why = NativePlugins::xmlFragmentError(*xml);
            if (why.empty()) continue;
            const std::string platform = key.substr(0, key.find('.'));
            e.conflicts.push_back({{platform}, key, {plugin.name}, "Plugin " + plugin.name + ": " + key + " in " + file + " is " + why});
        }
        manifests.push_back({plugin.name, m});
    }

    PluginMerger merger{e};
    auto lists = [&](auto field) {
        std::vector<std::pair<std::string, std::vector<std::string>>> out;
        for (const auto& [name, m] : manifests) out.push_back({name, field(m)});
        return out;
    };
    auto fragments = [&](auto field) {
        std::vector<std::pair<std::string, std::string>> out;
        for (const auto& [name, m] : manifests) out.push_back({name, field(m)});
        return out;
    };

    // Android
    merger.versioned("android", "android.gradle_dependencies", e.android.gradleDependencies,
                     lists([](const Manifest& m) { return m.android.gradleDependencies; }), mavenCoordinate);
    merger.names("android", "android.gradle_repositories", e.android.gradleRepositories,
                 lists([](const Manifest& m) { return m.android.gradleRepositories; }));
    merger.versioned("android", "android.gradle_plugins", e.android.gradlePlugins, lists([](const Manifest& m) { return m.android.gradlePlugins; }),
                     gradlePlugin);
    merger.properties("android", "android.gradle_properties", e.android.gradleProperties,
                      lists([](const Manifest& m) { return m.android.gradleProperties; }));
    merger.names("android", "android.extra_permissions", e.android.extraPermissions,
                 lists([](const Manifest& m) { return m.android.extraPermissions; }));
    merger.androidFragment("android.manifest_xml", e.android.manifestXml, fragments([](const Manifest& m) { return m.android.manifestXml; }));
    merger.androidFragment("android.manifest_application_xml", e.android.manifestApplicationXml,
                           fragments([](const Manifest& m) { return m.android.manifestApplicationXml; }));

    // iOS: pods by name, Swift packages by URL, as Maven coordinates
    {
        struct Pod {
            NativeCocoaPod pod;
            std::string from;
            bool project = false;
        };
        std::map<std::string, Pod> pods;
        auto podText = [](const NativeCocoaPod& pod) {
            return pod.name + (pod.version.empty() ? "" : " " + pod.version) + (pod.source.empty() ? "" : " (" + pod.source + ")");
        };
        for (const NativeCocoaPod& pod : e.ios.cocoapods) {
            pods.emplace(pod.name, Pod{pod, PROJECT, true});
            merger.item("ios", "ios.cocoapods", podText(pod), PROJECT);
        }
        for (const auto& [plugin, m] : manifests) {
            for (const NativeCocoaPod& pod : m.ios.cocoapods) {
                auto it = pods.find(pod.name);
                if (it == pods.end()) {
                    pods.emplace(pod.name, Pod{pod, plugin, false});
                    e.ios.cocoapods.push_back(pod);
                    merger.item("ios", "ios.cocoapods", podText(pod), plugin);
                } else if (it->second.project) {
                    if (!(it->second.pod == pod)) e.notes.push_back("The project-wide pod " + podText(it->second.pod) + " (ios.cocoapods) overrides " + plugin + "'s " + podText(pod));
                    merger.item("ios", "ios.cocoapods", podText(it->second.pod), plugin);
                } else if (it->second.pod == pod) {
                    merger.item("ios", "ios.cocoapods", podText(pod), plugin);
                } else {
                    merger.conflict({"ios"}, "ios.cocoapods", it->second.from, plugin,
                                    it->second.from + " wants the pod " + podText(it->second.pod) + ", " + plugin + " wants " + podText(pod) +
                                        ": pin one version in " + PluginMerger::settingPlace("ios.cocoapods") + ", or remove one of the plugins");
                }
            }
        }
        struct Package {
            size_t index = 0;
            std::string from;
            bool project = false;
        };
        std::map<std::string, Package> packages;
        auto packageText = [](const NativeSwiftPackage& package) { return package.url + " " + package.version; };
        for (size_t i = 0; i < e.ios.swiftPackages.size(); i++) {
            packages.emplace(e.ios.swiftPackages[i].url, Package{i, PROJECT, true});
            merger.item("ios", "ios.swift_packages", packageText(e.ios.swiftPackages[i]), PROJECT);
        }
        for (const auto& [plugin, m] : manifests) {
            for (const NativeSwiftPackage& package : m.ios.swiftPackages) {
                auto it = packages.find(package.url);
                if (it == packages.end()) {
                    packages.emplace(package.url, Package{e.ios.swiftPackages.size(), plugin, false});
                    e.ios.swiftPackages.push_back(package);
                    merger.item("ios", "ios.swift_packages", packageText(package), plugin);
                    continue;
                }
                NativeSwiftPackage& existing = e.ios.swiftPackages[it->second.index];
                if (it->second.project && existing.version != package.version) {
                    e.notes.push_back("The project-wide Swift package " + packageText(existing) + " (ios.swift_packages) overrides " + plugin + "'s " +
                                      package.version);
                } else if (!it->second.project && existing.version != package.version) {
                    merger.conflict({"ios"}, "ios.swift_packages", it->second.from, plugin,
                                    it->second.from + " wants the Swift package " + packageText(existing) + ", " + plugin + " wants " + package.version +
                                        ": pin one version in " + PluginMerger::settingPlace("ios.swift_packages") + ", or remove one of the plugins");
                    continue;
                }
                // the same package: every product each source links
                for (const std::string& product : package.products) mergeAddUnique(existing.products, product);
                merger.item("ios", "ios.swift_packages", packageText(existing), plugin);
            }
        }
    }
    merger.names("ios", "ios.frameworks", e.ios.frameworks, lists([](const Manifest& m) { return m.ios.frameworks; }));
    {
        std::vector<std::pair<std::string, const std::map<std::string, NativePlistValue>*>> entries;
        for (const auto& [name, m] : manifests) entries.push_back({name, &m.ios.plistEntries});
        merger.plistEntries("ios", "ios.plist_entries", e.ios.plistEntries, entries);
    }
    merger.plistFragment({"ios"}, "ios.plist_xml", e.ios.plistXml, fragments([](const Manifest& m) { return m.ios.plistXml; }));
    merger.plistFragment({"ios"}, "ios.entitlements_xml", e.ios.entitlementsXml, fragments([](const Manifest& m) { return m.ios.entitlementsXml; }));

    // macOS
    merger.names("macos", "macos.frameworks", e.macos.frameworks, lists([](const Manifest& m) { return m.macos.frameworks; }));
    {
        std::vector<std::pair<std::string, const std::map<std::string, NativePlistValue>*>> entries;
        for (const auto& [name, m] : manifests) entries.push_back({name, &m.macos.plistEntries});
        merger.plistEntries("macos", "macos.plist_entries", e.macos.plistEntries, entries);
    }

    // the Apple privacy manifest: the union (tracking when any source tracks)
    {
        auto privacyItems = [&](const ApplePrivacy::Manifest& privacy, const std::string& from) {
            if (privacy.tracking) merger.item("apple", "apple.privacy_tracking", "true", from);
            for (const std::string& domain : privacy.trackingDomains) merger.item("apple", "apple.privacy_tracking_domains", domain, from);
            for (const ApplePrivacy::CollectedData& data : privacy.collectedData) merger.item("apple", "apple.privacy_collected_data", data.type, from);
            for (const ApplePrivacy::AccessedApi& api : privacy.accessedApis) {
                for (const std::string& reason : api.reasons) merger.item("apple", "apple.privacy_accessed_apis", api.type + " " + reason, from);
            }
        };
        privacyItems(e.privacy, PROJECT);
        for (const auto& [plugin, m] : manifests) {
            privacyItems(m.privacy, plugin);
            e.privacy = ApplePrivacy::merge(e.privacy, m.privacy);
        }
    }

    // the web: each plugin's SDK scripts after the project's
    merger.names("web", "web.script_urls", e.web.scriptUrls, lists([](const Manifest& m) { return m.scriptUrls; }));

    // Gradle plugin config files: one per file name
    for (const std::string& file : project.androidConfigFiles) e.androidConfigFiles[file] = "android";
    for (const Plugin& plugin : plugins) {
        if (!plugin.error.empty()) continue;
        auto files = plugin.files.find("android");
        if (files == plugin.files.end()) continue;
        for (const std::string& file : androidConfigFiles(files->second)) {
            const std::string where = plugin.name + "/android";
            auto [it, inserted] = e.androidConfigFiles.emplace(file, where);
            if (inserted) continue;
            const std::string first = NativePlugins::pluginOf(it->second + "/x");
            e.conflicts.push_back({{"android"}, "android.config_files", {first.empty() ? std::string(PROJECT) : first, plugin.name},
                                   "Two Gradle plugin config files are named " + file + ": plugins/native/" + it->second + "/" + file +
                                       " and plugins/native/" + where + "/" + file + ": keep one, or remove one of the plugins"});
        }
    }

    // a value stored for a plugin that is not there: kept, never applied
    for (const auto& [plugin, values] : project.values) {
        const bool present = std::any_of(plugins.begin(), plugins.end(), [&](const Plugin& p) { return p.name == plugin; });
        if (!present) e.orphanValues[plugin] = values;
    }
    e.plugins = std::move(plugins);
    return e;
}

std::vector<NPM::Plugin> NPM::scanPlugins(const fs::path& projectPath, std::vector<std::string>* warnings) {
    const NativePlugins::Scan scan = NativePlugins::scan(projectPath);
    std::vector<Plugin> plugins;
    if (warnings) {
        for (const std::string& name : scan.ignored) {
            warnings->push_back("plugins/native/" + name + " is ignored: a plugin folder needs a plugin.yaml (New Plugin Folder writes one), "
                                "and the platform folders are android, apple, ios, macos, web and cpp");
        }
    }
    std::map<std::string, std::string> seen;   // lowercase name -> name
    for (const NativePlugins::Scan::Folder& folder : scan.folders) {
        Plugin plugin;
        plugin.name = folder.name;
        plugin.files = folder.files;
        const std::string file = "plugins/native/" + folder.name + "/" + NativePlugins::PLUGIN_MANIFEST;
        if (!isPluginName(folder.name)) {
            plugin.error = "\"" + folder.name + "\" is not a plugin folder name (a letter, then letters, digits, _ or -): rename the folder";
        } else if (auto [it, inserted] = seen.emplace(mergeLower(folder.name), folder.name); !inserted) {
            plugin.error = "plugins/native/" + it->second + " and plugins/native/" + folder.name +
                           " differ only in letter case, which Windows and macOS see as one folder: rename or remove one";
        } else {
            std::ifstream in(scan.root / FileUtils::pathFromUtf8(folder.name) / NativePlugins::PLUGIN_MANIFEST, std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (!in && text.empty()) plugin.error = "cannot read " + file;
            else parseManifest(text, file, folder.name, plugin.manifest, plugin.warnings, plugin.error);
        }
        if (warnings) warnings->insert(warnings->end(), plugin.warnings.begin(), plugin.warnings.end());
        // what it contributes to
        const Manifest& m = plugin.manifest;
        const AndroidProjectSettings& a = m.android;
        auto has = [&](const char* platform) {
            auto it = plugin.files.find(platform);
            return it != plugin.files.end() && !it->second.empty();
        };
        const bool apple = has("apple") || !m.privacy.empty();
        if (has("android") || !a.gradleDependencies.empty() || !a.gradleRepositories.empty() || !a.gradlePlugins.empty() ||
            !a.gradleProperties.empty() || !a.extraPermissions.empty() || mergeHasText(a.manifestXml) || mergeHasText(a.manifestApplicationXml))
            plugin.platforms.push_back("android");
        if (apple || has("ios") || !m.ios.cocoapods.empty() || !m.ios.swiftPackages.empty() || !m.ios.frameworks.empty() ||
            !m.ios.plistEntries.empty() || mergeHasText(m.ios.plistXml) || mergeHasText(m.ios.entitlementsXml))
            plugin.platforms.push_back("ios");
        if (apple || has("macos") || !m.macos.frameworks.empty() || !m.macos.plistEntries.empty()) plugin.platforms.push_back("macos");
        if (has("web") || !m.scriptUrls.empty()) plugin.platforms.push_back("web");
        if (has("cpp")) plugin.platforms.push_back("cpp");
        plugins.push_back(std::move(plugin));
    }
    return plugins;
}

NPM::Effective NPM::compute(const Project& project) {
    ProjectInput input;
    input.android = project.getAndroidProjectSettings();
    input.ios = project.getIOSProjectSettings();
    input.macos = project.getMacOSProjectSettings();
    input.web = project.getWebProjectSettings();
    input.privacy = project.getApplePrivacy();
    input.values = project.getNativePluginValues();
    return compute(project.getProjectPath(), std::move(input));
}

NPM::Effective NPM::compute(const fs::path& projectPath, ProjectInput input) {
    const NativePlugins::Scan scan = NativePlugins::scan(projectPath);
    auto flatAndroid = scan.files.find("android");
    input.androidConfigFiles.clear();
    if (flatAndroid != scan.files.end()) input.androidConfigFiles = androidConfigFiles(flatAndroid->second);
    std::vector<std::string> warnings;
    Effective e = merge(input, scanPlugins(projectPath, &warnings));
    e.warnings.insert(e.warnings.begin(), warnings.begin(), warnings.end());

    // the bridge's registry spans every folder: two Android classes of one name are an error
    // naming both files (as collectClasses says for one folder)
    if (e.hasPluginFolders()) {
        std::map<std::string, std::string> classes;   // simple name -> file below plugins/native
        std::vector<std::string> folders = {"android"};
        for (const Plugin& plugin : e.plugins) {
            if (plugin.error.empty() && plugin.files.count("android")) folders.push_back(plugin.name + "/android");
        }
        for (const std::string& folder : folders) {
            const fs::path dir = scan.root / FileUtils::pathFromUtf8(folder);
            std::error_code ec;
            if (!fs::is_directory(dir, ec)) continue;
            std::vector<NativeExportAndroid::PluginClass> found;
            std::string error;
            if (!NativeExportAndroid::collectClasses(dir, found, error)) {
                e.conflicts.push_back({{"android"}, "android.classes", {NativePlugins::pluginOf(folder + "/x")}, error});
                continue;
            }
            for (const NativeExportAndroid::PluginClass& cls : found) {
                const std::string file = folder + "/" + cls.file;
                auto [it, inserted] = classes.emplace(cls.simpleName, file);
                if (inserted) continue;
                const std::string first = NativePlugins::pluginOf(it->second);
                e.conflicts.push_back({{"android"}, "android.classes", {first.empty() ? std::string(PROJECT) : first, NativePlugins::pluginOf(file)},
                                       "Two native plugin classes are named " + cls.simpleName + ": plugins/native/" + it->second +
                                           " and plugins/native/" + file + ". Lua calls a plugin by that name: rename one class"});
            }
        }
    }
    return e;
}

std::vector<std::pair<std::string, std::string>> NPM::androidFingerprintInputs(const Effective& effective, const fs::path& projectPath) {
    std::vector<std::pair<std::string, std::string>> out;
    auto index = [](size_t i) {
        std::ostringstream text;
        text << std::setw(4) << std::setfill('0') << i;
        return text.str();
    };
    const AndroidProjectSettings& a = effective.android;
    const std::pair<const char*, const std::vector<std::string>*> lists[] = {
        {"android.gradle_dependencies", &a.gradleDependencies}, {"android.gradle_repositories", &a.gradleRepositories},
        {"android.gradle_plugins", &a.gradlePlugins},           {"android.gradle_properties", &a.gradleProperties},
        {"android.extra_permissions", &a.extraPermissions}};
    for (const auto& [key, list] : lists) {
        for (size_t i = 0; i < list->size(); i++) out.push_back({"settings/" + std::string(key) + "/" + index(i), (*list)[i]});
    }
    if (mergeHasText(a.manifestXml)) out.push_back({"settings/android.manifest_xml/0000", a.manifestXml});
    if (mergeHasText(a.manifestApplicationXml)) out.push_back({"settings/android.manifest_application_xml/0000", a.manifestApplicationXml});
    const fs::path nativeRoot = NativePlugins::root(projectPath);
    for (const Plugin& plugin : effective.plugins) {
        if (std::find(plugin.platforms.begin(), plugin.platforms.end(), "android") == plugin.platforms.end()) continue;
        const std::string prefix = "plugin/" + plugin.name + "/";
        const fs::path folder = nativeRoot / FileUtils::pathFromUtf8(plugin.name);
        std::string hex;
        if (jasperengine::sha256File(folder / NativePlugins::PLUGIN_MANIFEST, hex)) out.push_back({prefix + NativePlugins::PLUGIN_MANIFEST, hex});
        auto files = plugin.files.find("android");
        if (files != plugin.files.end()) {
            for (const std::string& file : files->second) {
                if (jasperengine::sha256File(folder / "android" / FileUtils::pathFromUtf8(file), hex)) out.push_back({prefix + "android/" + file, hex});
            }
        }
        auto values = effective.substituted.find(plugin.name);
        if (values == effective.substituted.end()) continue;
        for (const ValueSpec& spec : plugin.manifest.values) {
            if (spec.appliesTo("android") && values->second.count(spec.name)) out.push_back({prefix + "value/" + spec.name, values->second.at(spec.name)});
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}
