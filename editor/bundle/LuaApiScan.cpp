// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "bundle/LuaApiScan.h"

#include "asset/TextReferences.h"
#include "script/ScriptProperty.h"

#include <algorithm>
#include <climits>
#include <map>
#include <set>
#include <unordered_map>

namespace jasperengine::editor {

    namespace {

        // Where a value goes: what its nearest enclosing expression or statement does with it
        enum class LuaApiRoleKind {
            Object,         // read from or called through: `v.x`, `v[k]`, `v:m()`
            Callee,         // `v(...)`
            Harmless,       // compared, tested, measured, printed, iterated, or the assigned name itself
            Alias,          // the value of `local x = v` (var: x)
            Assigned,       // the value of `x = v` (target: x)
            MainReturn,     // returned by the main chunk
            MetatableOf,    // setmetatable(v, ...)
            RawsetOf,       // rawset(v, ...) (call: the call)
            Escape          // passed to a function, stored in a table, returned from a function...
        };

        struct LuaApiRole {
            LuaApiRoleKind kind = LuaApiRoleKind::Escape;
            int32_t node = -1;      // Object: the Index or MethodCall; Alias: the var; Assigned: the target; RawsetOf: the call
        };

        const LuaAstExpr& apiExpr(const LuaAstTree& tree, int32_t e) { return tree.exprs[static_cast<size_t>(e)]; }

        // builtins that read a table and keep no reference to it
        bool apiScanHarmlessBuiltin(const LuaAstTree& tree, int32_t callee) {
            static const char* const names[] = {"pairs", "ipairs", "next", "type", "tostring", "tonumber", "rawget", "rawequal",
                                                "rawlen", "print", "select", "getmetatable", "unpack"};
            for (const char* name : names) {
                if (tree.isGlobal(callee, name)) return true;
            }
            return false;
        }

        LuaApiRole apiScanRole(const LuaAstTree& tree, int32_t e) {
            int32_t child = e;
            int32_t parent = apiExpr(tree, e).parent;
            while (parent >= 0 && apiExpr(tree, parent).kind == LuaAstExprKind::Paren) {
                child = parent;
                parent = apiExpr(tree, parent).parent;
            }
            if (parent < 0) {
                const int32_t statIndex = apiExpr(tree, child).stat;
                if (statIndex < 0) return {};
                const LuaAstStat& stat = tree.stats[static_cast<size_t>(statIndex)];
                switch (stat.kind) {
                    case LuaAstStatKind::Local:
                        for (size_t i = 0; i < stat.exprs.size(); i++) {
                            if (stat.exprs[i] == child) return {LuaApiRoleKind::Alias, i < stat.vars.size() ? stat.vars[i] : -1};
                        }
                        return {};
                    case LuaAstStatKind::Assign:
                        if (std::find(stat.targets.begin(), stat.targets.end(), child) != stat.targets.end()) return {LuaApiRoleKind::Harmless, -1};
                        for (size_t i = 0; i < stat.exprs.size(); i++) {
                            if (stat.exprs[i] == child) return {LuaApiRoleKind::Assigned, i < stat.targets.size() ? stat.targets[i] : -1};
                        }
                        return {};
                    case LuaAstStatKind::Return:
                        return stat.function == 0 ? LuaApiRole{LuaApiRoleKind::MainReturn, -1} : LuaApiRole{};
                    default:
                        // a call statement's discarded value, conditions, loop ranges, a function statement's name
                        return {LuaApiRoleKind::Harmless, -1};
                }
            }
            const LuaAstExpr& owner = apiExpr(tree, parent);
            switch (owner.kind) {
                case LuaAstExprKind::Index:
                    return owner.a == child ? LuaApiRole{LuaApiRoleKind::Object, parent} : LuaApiRole{LuaApiRoleKind::Harmless, -1};
                case LuaAstExprKind::MethodCall:
                    return owner.a == child ? LuaApiRole{LuaApiRoleKind::Object, parent} : LuaApiRole{};
                case LuaAstExprKind::Call: {
                    if (owner.a == child) return {LuaApiRoleKind::Callee, -1};
                    const bool first = !owner.args.empty() && owner.args[0] == child;
                    if (tree.isGlobal(owner.a, "setmetatable")) {
                        // as the second argument it becomes the metatable of another table, unchanged itself
                        return first ? LuaApiRole{LuaApiRoleKind::MetatableOf, parent} : LuaApiRole{LuaApiRoleKind::Harmless, -1};
                    }
                    if (first && tree.isGlobal(owner.a, "rawset")) return {LuaApiRoleKind::RawsetOf, parent};
                    if (apiScanHarmlessBuiltin(tree, owner.a)) return {LuaApiRoleKind::Harmless, -1};
                    return {};
                }
                case LuaAstExprKind::Binary:
                    if (owner.text == "and" || owner.text == "or") {
                        // the value is the operator's result: harmless only where that is
                        return apiScanRole(tree, parent).kind == LuaApiRoleKind::Harmless ? LuaApiRole{LuaApiRoleKind::Harmless, -1} : LuaApiRole{};
                    }
                    return {LuaApiRoleKind::Harmless, -1};
                case LuaAstExprKind::Unary:
                    return {LuaApiRoleKind::Harmless, -1};
                case LuaAstExprKind::Table: {
                    // a field of a metatable given to another table: setmetatable(o, {__index = v})
                    int32_t table = parent;
                    int32_t call = owner.parent;
                    while (call >= 0 && apiExpr(tree, call).kind == LuaAstExprKind::Paren) {
                        table = call;
                        call = apiExpr(tree, call).parent;
                    }
                    const bool metatable = call >= 0 && apiExpr(tree, call).kind == LuaAstExprKind::Call && tree.isGlobal(apiExpr(tree, call).a, "setmetatable") &&
                                           apiExpr(tree, call).args.size() > 1 && apiExpr(tree, call).args[1] == table;
                    return metatable ? LuaApiRole{LuaApiRoleKind::Harmless, -1} : LuaApiRole{};
                }
                default:
                    return {};
            }
        }

        // the module of `require("a.b")` (also `require "a.b"`), "" for anything else
        std::string apiScanRequiredModule(const LuaAstTree& tree, int32_t e) {
            e = tree.unwrap(e);
            if (e < 0) return std::string();
            const LuaAstExpr& call = apiExpr(tree, e);
            if (call.kind != LuaAstExprKind::Call || !tree.isGlobal(call.a, "require") || call.args.empty()) return std::string();
            const int32_t argument = tree.unwrap(call.args[0]);
            return apiExpr(tree, argument).kind == LuaAstExprKind::String ? apiExpr(tree, argument).text : std::string();
        }

        bool apiScanIsWord(const std::string& text, const char* word, std::string& rest) {
            const size_t length = std::char_traits<char>::length(word);
            if (text.compare(0, length, word) != 0) return false;
            if (text.size() > length && text[length] != ' ' && text[length] != '\t') return false;
            rest = text.substr(length);
            return true;
        }

        void apiScanAnnotations(const LuaAstTree& tree, LuaApiScan& scan) {
            bool compatSeen = false;
            for (const LuaAnnotation& annotation : tree.annotations) {
                std::string rest;
                if (apiScanIsWord(annotation.text, "single_copy", rest)) {
                    scan.singleCopy = true;
                    continue;
                }
                if (!apiScanIsWord(annotation.text, "compat", rest)) continue;
                size_t at = rest.find_first_not_of(" \t");
                long long value = 0;
                size_t digits = 0;
                while (at != std::string::npos && at < rest.size() && rest[at] >= '0' && rest[at] <= '9' && value <= INT_MAX) {
                    value = value * 10 + (rest[at] - '0');
                    at++;
                    digits++;
                }
                const bool ends = at == std::string::npos || at >= rest.size() || rest[at] == ' ' || rest[at] == '\t';
                if (digits == 0 || !ends || value > INT_MAX) {
                    scan.diagnostics.push_back({annotation.line, "---@compat takes a whole number from 0 (---@compat 2): this one is ignored"});
                    continue;
                }
                if (!compatSeen) {
                    scan.compat = static_cast<int>(value);
                    compatSeen = true;
                } else if (static_cast<int>(value) != scan.compat) {
                    scan.diagnostics.push_back({annotation.line, "a second ---@compat (" + std::to_string(value) + ") differs from the first (" +
                                                                     std::to_string(scan.compat) + "): the first counts, keep one"});
                }
            }
        }

        void apiScanUses(const LuaAstTree& tree, LuaApiScan& scan) {
            std::map<std::string, LuaModuleUse> uses;
            std::map<std::string, std::set<std::string>> names;
            auto addModule = [&](const std::string& module, uint32_t line) {
                LuaModuleUse& use = uses[module];
                if (use.module.empty()) {
                    use.module = module;
                    use.path = TextReferences::luaModulePath(module);
                    use.line = line;
                }
            };
            auto unfollowed = [&](uint32_t line, const char* what) { scan.unfollowed.push_back({line, what}); };
            // a name read from a module value: `m.name`, `m["name"]`, `m:name()`; not `m.name = v`
            auto useThrough = [&](const LuaApiRole& role, const std::string& module, uint32_t line) {
                const LuaAstExpr& access = apiExpr(tree, role.node);
                if (access.kind == LuaAstExprKind::MethodCall) {
                    names[module].insert(access.text);
                } else if (const std::string* name = tree.indexName(role.node)) {
                    if (!access.target) names[module].insert(*name);
                } else {
                    unfollowed(line, "a module indexed with a computed key");
                }
            };

            // the locals and globals bound once to a module, and the locals that alias them
            std::vector<std::string> varModule(tree.vars.size());
            for (size_t v = 0; v < tree.vars.size(); v++) {
                const LuaAstVar& var = tree.vars[v];
                if (var.writes != 0 || var.origin != LuaAstVarOrigin::Local || var.init < 0) continue;
                varModule[v] = apiScanRequiredModule(tree, var.init);
                const int32_t init = tree.unwrap(var.init);
                if (varModule[v].empty() && apiExpr(tree, init).kind == LuaAstExprKind::Name && apiExpr(tree, init).var >= 0) {
                    varModule[v] = varModule[static_cast<size_t>(apiExpr(tree, init).var)];
                }
            }
            std::unordered_map<std::string, std::string> globalModule;
            for (const auto& [name, global] : tree.globals) {
                if (global.writes != 1 || global.value < 0) continue;
                const std::string module = apiScanRequiredModule(tree, global.value);
                if (!module.empty()) globalModule[name] = module;
            }
            auto moduleOf = [&](const LuaAstExpr& e) -> const std::string* {
                if (e.kind != LuaAstExprKind::Name) return nullptr;
                if (e.var >= 0) return varModule[static_cast<size_t>(e.var)].empty() ? nullptr : &varModule[static_cast<size_t>(e.var)];
                const auto found = globalModule.find(e.text);
                return found == globalModule.end() ? nullptr : &found->second;
            };

            for (size_t i = 0; i < tree.exprs.size(); i++) {
                const int32_t index = static_cast<int32_t>(i);
                const LuaAstExpr& e = tree.exprs[i];
                if (e.kind == LuaAstExprKind::Call && tree.isGlobal(e.a, "require")) {
                    const std::string module = apiScanRequiredModule(tree, index);
                    if (module.empty()) {
                        scan.dynamicRequires.push_back(e.line);
                        unfollowed(e.line, "a require of a computed module name");
                        continue;
                    }
                    addModule(module, e.line);
                    const LuaApiRole role = apiScanRole(tree, index);
                    switch (role.kind) {
                        case LuaApiRoleKind::Object:
                            useThrough(role, module, e.line);
                            break;
                        case LuaApiRoleKind::Alias:
                            if (role.node < 0 || varModule[static_cast<size_t>(role.node)] != module) unfollowed(e.line, "a module kept in a local that is assigned again");
                            break;
                        case LuaApiRoleKind::Assigned: {
                            const LuaAstExpr& target = apiExpr(tree, role.node < 0 ? index : role.node);
                            const std::string* bound = role.node < 0 ? nullptr : moduleOf(target);
                            if (!bound || *bound != module) unfollowed(e.line, "a module stored where it is assigned again");
                            break;
                        }
                        case LuaApiRoleKind::Callee:
                        case LuaApiRoleKind::Harmless:
                        case LuaApiRoleKind::MainReturn:
                            break;
                        default:
                            unfollowed(e.line, "a module passed on or stored");
                            break;
                    }
                    continue;
                }
                if (e.kind != LuaAstExprKind::Name || e.target) continue;
                if (e.var < 0 && e.text == "require") {
                    if (apiScanRole(tree, index).kind != LuaApiRoleKind::Callee) unfollowed(e.line, "require used as a value");
                    continue;
                }
                const std::string* module = moduleOf(e);
                if (!module) continue;
                const LuaApiRole role = apiScanRole(tree, index);
                switch (role.kind) {
                    case LuaApiRoleKind::Object:
                        useThrough(role, *module, e.line);
                        break;
                    case LuaApiRoleKind::Alias:
                        if (role.node < 0 || varModule[static_cast<size_t>(role.node)] != *module) unfollowed(e.line, "a module kept in a local that is assigned again");
                        break;
                    case LuaApiRoleKind::Callee:
                    case LuaApiRoleKind::Harmless:
                    case LuaApiRoleKind::MainReturn:
                        break;
                    default:
                        unfollowed(e.line, "a module passed on or stored");
                        break;
                }
            }
            for (auto& [module, use] : uses) {
                const std::set<std::string>& read = names[module];
                use.names.assign(read.begin(), read.end());
                scan.uses.push_back(std::move(use));
            }
        }

        // the exports of a table constructor; false (reason set) when a key is computed
        bool apiScanTableFields(const LuaAstTree& tree, int32_t table, std::set<std::string>& exports, std::string& reason) {
            for (const LuaAstField& field : tree.tables[static_cast<size_t>(apiExpr(tree, table).a)]) {
                if (field.kind == LuaAstField::Kind::Named) {
                    exports.insert(field.name);
                } else if (field.kind == LuaAstField::Kind::Keyed) {
                    const LuaAstExpr& key = apiExpr(tree, tree.unwrap(field.key));
                    if (key.kind == LuaAstExprKind::String) exports.insert(key.text);
                    else if (key.kind != LuaAstExprKind::Number && key.kind != LuaAstExprKind::True && key.kind != LuaAstExprKind::False) {
                        reason = "a field of the returned table has a computed key (line " + std::to_string(field.line) + ")";
                        return false;
                    }
                }
            }
            return true;
        }

        void apiScanExports(const LuaAstTree& tree, LuaApiScan& scan) {
            std::vector<int32_t> values;
            for (const LuaAstStat& stat : tree.stats) {
                if (stat.kind != LuaAstStatKind::Return || stat.function != 0) continue;
                if (stat.exprs.size() != 1) {
                    scan.openReason = stat.exprs.empty() ? "the file returns nothing (line " + std::to_string(stat.line) + ")"
                                                         : "the file returns several values (line " + std::to_string(stat.line) + ")";
                    return;
                }
                values.push_back(tree.unwrap(stat.exprs[0]));
            }
            if (values.empty()) {
                scan.openReason = "the file returns nothing";
                return;
            }
            const LuaAstExpr& first = apiExpr(tree, values[0]);
            std::set<std::string> exports;
            if (first.kind == LuaAstExprKind::Table) {
                if (values.size() != 1) {
                    scan.openReason = "the file returns different values";
                    return;
                }
                if (!apiScanTableFields(tree, values[0], exports, scan.openReason)) return;
                scan.exportsOpen = false;
                scan.exports.assign(exports.begin(), exports.end());
                return;
            }
            if (first.kind != LuaAstExprKind::Name || first.var < 0) {
                if (first.kind == LuaAstExprKind::Name) scan.openReason = "the file returns a global";
                else if (first.kind == LuaAstExprKind::Function) scan.openReason = "the file returns a function";
                else if (first.kind == LuaAstExprKind::Call && tree.isGlobal(first.a, "setmetatable")) scan.openReason = "the file returns setmetatable(...)";
                else if (first.kind == LuaAstExprKind::Call && tree.isGlobal(first.a, "require")) scan.openReason = "the file returns another module";
                else if (first.kind == LuaAstExprKind::Call || first.kind == LuaAstExprKind::MethodCall) scan.openReason = "the file returns the result of a call";
                else scan.openReason = "the file returns a value built at run time";
                return;
            }
            for (int32_t value : values) {
                if (apiExpr(tree, value).kind != LuaAstExprKind::Name || apiExpr(tree, value).var != first.var) {
                    scan.openReason = "the file returns different values";
                    return;
                }
            }
            const int32_t returned = first.var;
            const LuaAstVar& var = tree.vars[static_cast<size_t>(returned)];
            const int32_t init = tree.unwrap(var.init);
            if (var.origin != LuaAstVarOrigin::Local || init < 0 || apiExpr(tree, init).kind != LuaAstExprKind::Table) {
                scan.openReason = "the file returns '" + var.name + "', which is not a table constructor";
                return;
            }
            if (var.writes != 0) {
                scan.openReason = "the returned '" + var.name + "' is assigned again";
                return;
            }
            if (!apiScanTableFields(tree, init, exports, scan.openReason)) return;

            // the locals that are the same table, and the self of its methods
            std::vector<uint8_t> alias(tree.vars.size(), 0);
            std::vector<uint8_t> self(tree.vars.size(), 0);
            alias[static_cast<size_t>(returned)] = 1;
            for (size_t v = static_cast<size_t>(returned) + 1; v < tree.vars.size(); v++) {
                const LuaAstVar& candidate = tree.vars[v];
                const int32_t value = tree.unwrap(candidate.init);
                if (candidate.writes == 0 && candidate.origin == LuaAstVarOrigin::Local && value >= 0 &&
                    apiExpr(tree, value).kind == LuaAstExprKind::Name && apiExpr(tree, value).var >= 0 && alias[static_cast<size_t>(apiExpr(tree, value).var)]) {
                    alias[v] = 1;
                }
            }
            for (const LuaAstStat& stat : tree.stats) {
                if (stat.kind != LuaAstStatKind::Function || !stat.method) continue;
                const int32_t object = tree.unwrap(apiExpr(tree, stat.targets[0]).a);
                if (object < 0 || apiExpr(tree, object).kind != LuaAstExprKind::Name || apiExpr(tree, object).var < 0 ||
                    !alias[static_cast<size_t>(apiExpr(tree, object).var)]) continue;
                const int32_t selfVar = tree.functions[static_cast<size_t>(apiExpr(tree, stat.exprs[0]).a)].self;
                if (selfVar >= 0) self[static_cast<size_t>(selfVar)] = 1;
            }

            auto open = [&](const std::string& why, uint32_t line) {
                scan.openReason = why + " (line " + std::to_string(line) + ")";
            };
            for (size_t i = 0; i < tree.exprs.size(); i++) {
                const LuaAstExpr& e = tree.exprs[i];
                if (e.kind != LuaAstExprKind::Name || e.var < 0 || e.target) continue;
                const bool isAlias = alias[static_cast<size_t>(e.var)] != 0;
                const bool isSelf = self[static_cast<size_t>(e.var)] != 0;
                if (!isAlias && !isSelf) continue;
                const LuaApiRole role = apiScanRole(tree, static_cast<int32_t>(i));
                switch (role.kind) {
                    case LuaApiRoleKind::Object: {
                        const LuaAstExpr& access = apiExpr(tree, role.node);
                        if (access.kind != LuaAstExprKind::Index || !access.target) break;
                        if (const std::string* name = tree.indexName(role.node)) {
                            exports.insert(*name);
                        } else {
                            open("a field of the returned table is assigned through a computed key", e.line);
                            return;
                        }
                        break;
                    }
                    case LuaApiRoleKind::RawsetOf: {
                        const LuaAstExpr& call = apiExpr(tree, role.node);
                        const int32_t key = call.args.size() > 1 ? tree.unwrap(call.args[1]) : -1;
                        if (key >= 0 && apiExpr(tree, key).kind == LuaAstExprKind::String) {
                            exports.insert(apiExpr(tree, key).text);
                        } else {
                            open("rawset sets a computed key of the returned table", e.line);
                            return;
                        }
                        break;
                    }
                    case LuaApiRoleKind::Alias:
                        if (isAlias && (role.node < 0 || !alias[static_cast<size_t>(role.node)])) {
                            open("the returned table is kept in a local that is assigned again", e.line);
                            return;
                        }
                        break;
                    case LuaApiRoleKind::MetatableOf:
                        // (an instance's self given a metatable is not the module's table)
                        if (isAlias) {
                            open("the returned table gets a metatable", e.line);
                            return;
                        }
                        break;
                    case LuaApiRoleKind::Assigned: {
                        // `M.__index = M`: stored in itself, which keeps it in the file
                        const int32_t object = role.node < 0 || apiExpr(tree, role.node).kind != LuaAstExprKind::Index ? -1 : tree.unwrap(apiExpr(tree, role.node).a);
                        const bool itself = object >= 0 && apiExpr(tree, object).kind == LuaAstExprKind::Name && apiExpr(tree, object).var >= 0 &&
                                            alias[static_cast<size_t>(apiExpr(tree, object).var)];
                        if (isAlias && !itself) {
                            open("the returned table is stored elsewhere", e.line);
                            return;
                        }
                        break;
                    }
                    case LuaApiRoleKind::Callee:
                    case LuaApiRoleKind::Harmless:
                    case LuaApiRoleKind::MainReturn:
                        break;
                    default:
                        // a method's self is passed on as an instance is: it is not followed
                        if (isAlias) {
                            open("the returned table is passed to a function or stored", e.line);
                            return;
                        }
                        break;
                }
            }
            scan.exportsOpen = false;
            scan.exports.assign(exports.begin(), exports.end());
        }

        const char* apiScanPropertyTypeName(ScriptPropertyType type) {
            switch (type) {
                case ScriptPropertyType::Bool: return "Bool";
                case ScriptPropertyType::Int: return "Int";
                case ScriptPropertyType::Float: return "Float";
                case ScriptPropertyType::String: return "String";
                case ScriptPropertyType::Vector2: return "Vector2";
                case ScriptPropertyType::Vector3: return "Vector3";
                case ScriptPropertyType::Vector4: return "Vector4";
                case ScriptPropertyType::Color3: return "Color3";
                case ScriptPropertyType::Color4: return "Color4";
                case ScriptPropertyType::EntityReference: return "EntityReference";
                case ScriptPropertyType::Prefab: return "Prefab";
                case ScriptPropertyType::Asset: return "Asset";
                case ScriptPropertyType::List: return "List";
                case ScriptPropertyType::Enum: return "Enum";
            }
            return "Unknown";
        }

    }

    LuaApiScan scanLuaApi(const std::string& source) {
        return scanLuaApi(parseLuaAst(source));
    }

    LuaApiScan scanLuaApi(const LuaAstTree& tree) {
        LuaApiScan scan;
        scan.parsed = tree.parsed;
        scan.diagnostics = tree.diagnostics;
        apiScanAnnotations(tree, scan);
        if (!tree.parsed) {
            scan.openReason = "the file does not parse";
            return scan;
        }
        apiScanUses(tree, scan);
        apiScanExports(tree, scan);
        return scan;
    }

    std::vector<std::string> luaModuleCandidates(const std::string& module) {
        const std::string path = TextReferences::luaModulePath(module);
        return {path, "lua/" + path};
    }

    std::string scriptPropertyKind(const ScriptProperty& property) {
        std::string kind = apiScanPropertyTypeName(property.type);
        ScriptPropertyType valueType = property.type;
        if (property.type == ScriptPropertyType::List) {
            kind += ':';
            kind += apiScanPropertyTypeName(property.elementType);
            valueType = property.elementType;
        }
        if (valueType == ScriptPropertyType::Asset && !property.assetType.empty()) kind += ':' + property.assetType;
        return kind;
    }

    std::vector<DeclaredScriptProperty> declaredScriptProperties(const std::vector<ScriptProperty>& properties) {
        std::vector<DeclaredScriptProperty> declared;
        declared.reserve(properties.size());
        for (const ScriptProperty& property : properties) declared.push_back({property.name, scriptPropertyKind(property)});
        return declared;
    }

}
