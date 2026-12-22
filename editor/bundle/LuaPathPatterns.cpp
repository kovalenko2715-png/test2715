// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "bundle/LuaPathPatterns.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <set>
#include <tuple>
#include <unordered_map>

namespace jasperengine::editor {

    namespace {

        // a part known only at run time, inside a template; '*' itself is a character a literal may hold
        constexpr char PATH_SCAN_WILD = '\x01';
        // the alternatives an expression keeps (`a and "x" or "y"`); past it the part is a wildcard
        constexpr size_t PATH_SCAN_MAX_ALTERNATIVES = 8;
        // as AssetStripping's addLiteral: a longer text is no path
        constexpr size_t PATH_SCAN_MAX_LENGTH = 1024;
        constexpr int PATH_SCAN_MAX_DEPTH = 64;

        using PathScanValues = std::vector<std::string>;

        const LuaAstExpr& pathExpr(const LuaAstTree& tree, int32_t e) { return tree.exprs[static_cast<size_t>(e)]; }

        bool pathScanKnownExtension(std::string extension) {
            std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            static const char* const extensions[] = {
                "png", "jpg", "jpeg", "tga", "bmp", "gif", "psd", "psb", "hdr", "exr", "pic", "pnm", "tif", "tiff", "ktx", "ktx2", "dds",
                "basis", "webp", "svg", "glb", "gltf", "fbx", "obj", "dae", "ogg", "wav", "mp3", "flac", "opus", "mp4", "webm", "mov",
                "mkv", "ttf", "otf", "ttc", "fnt", "bitmapfont", "lua", "json", "xml", "yaml", "yml", "txt", "csv", "bytes", "html", "htm",
                "css", "rcss", "rml", "prefab", "scene", "material", "anim", "controller", "mask", "montage", "poseanim", "vat",
                "particles", "vfx", "soundevent", "spriteatlas", "tileset", "tilerules", "tmx", "tmj", "tsx", "ldtk", "ase", "aseprite",
                "dataasset", "dialogue", "stringtable", "translation", "titleart", "voxelvolume", "mesh", "cube", "ies", "palette",
                "procmat", "noisegraph", "terrainworld", "vcolors", "glsl", "frag", "vert", "inputactions", "fogprofile"};
            for (const char* known : extensions) {
                if (extension == known) return true;
            }
            return false;
        }

        // the text after a leading "asset://", "lua://" or root "/"; scheme: one of the first two
        std::string pathScanBody(const std::string& value, bool& scheme) {
            scheme = false;
            for (const char* prefix : {"asset://", "lua://"}) {
                const size_t length = std::strlen(prefix);
                if (value.compare(0, length, prefix) == 0) {
                    scheme = true;
                    return value.substr(length);
                }
            }
            if (value.size() > 1 && value[0] == '/' && value[1] != '/') return value.substr(1);
            return value;
        }

        // the heuristic of the header: a value with a run-time part that is a path
        bool pathScanLooksLikePath(const std::string& value) {
            bool scheme = false;
            const std::string body = pathScanBody(value, scheme);
            for (char c : body) {
                if (c == PATH_SCAN_WILD) continue;
                if (static_cast<unsigned char>(c) < 0x20 || std::strchr("\"<>|?*\\:", c) != nullptr) return false;
            }
            if (scheme) return true;
            const size_t lastWild = body.rfind(PATH_SCAN_WILD);
            const std::string tail = lastWild == std::string::npos ? body : body.substr(lastWild + 1);
            const size_t dot = tail.rfind('.');
            if (dot != std::string::npos && dot + 1 < tail.size() && pathScanKnownExtension(tail.substr(dot + 1))) return true;
            size_t segment = 0;     // where the run of literal characters before a '/' starts
            for (size_t i = 0; i < body.size(); i++) {
                const char c = body[i];
                if (c == PATH_SCAN_WILD) {
                    segment = i + 1;
                } else if (c == '/') {
                    const std::string folder = body.substr(segment, i - segment);
                    const bool more = i + 1 < body.size() && body[i + 1] != ' ' && body[i + 1] != '/';
                    if (!folder.empty() && folder.find(' ') == std::string::npos && more) return true;
                    segment = i + 1;
                }
            }
            return false;
        }

        // a literal folder, or a literal part of the file name other than its extension
        bool pathScanResolvable(const std::string& value) {
            bool scheme = false;
            const std::string body = pathScanBody(value, scheme);
            for (size_t i = 1; i < body.size(); i++) {
                if (body[i] == '/' && body[i - 1] != PATH_SCAN_WILD && body[i - 1] != '/') return true;
            }
            const size_t slash = body.rfind('/');
            std::string name = slash == std::string::npos ? body : body.substr(slash + 1);
            const size_t dot = name.rfind('.');
            const size_t wild = name.rfind(PATH_SCAN_WILD);
            if (dot != std::string::npos && (wild == std::string::npos || dot > wild)) name.erase(dot);
            return std::any_of(name.begin(), name.end(), [](char c) { return c != PATH_SCAN_WILD; });
        }

        // two run-time parts in a row are one
        void pathScanAppend(std::string& out, const std::string& part) {
            for (char c : part) {
                if (c == PATH_SCAN_WILD && !out.empty() && out.back() == PATH_SCAN_WILD) continue;
                out += c;
            }
        }

        void pathScanAddUnique(PathScanValues& values, std::string value) {
            if (std::find(values.begin(), values.end(), value) == values.end()) values.push_back(std::move(value));
        }

        // `'url("' .. dir .. name .. '")'` built for a style: the path inside, as AssetIndex reads it
        void pathScanUnwrapUrl(std::string& value) {
            if (value.size() < 5 || value.compare(0, 4, "url(") != 0 || value.back() != ')') return;
            std::string inner = value.substr(4, value.size() - 5);
            if (inner.size() >= 2 && (inner[0] == '"' || inner[0] == '\'') && inner.back() == inner[0]) inner = inner.substr(1, inner.size() - 2);
            value = inner;
        }

        class PathScanEvaluator {
        public:
            explicit PathScanEvaluator(const LuaAstTree& source) : tree(source), varState(source.vars.size(), 0), varValues(source.vars.size()) {
                // the fields a file assigns of each local table: those are not constants
                fieldWrites.resize(tree.vars.size());
                dynamicWrites.assign(tree.vars.size(), 0);
                for (size_t i = 0; i < tree.exprs.size(); i++) {
                    const LuaAstExpr& e = tree.exprs[i];
                    if (e.kind != LuaAstExprKind::Index || !e.target) continue;
                    const int32_t object = tree.unwrap(e.a);
                    if (pathExpr(tree, object).kind != LuaAstExprKind::Name || pathExpr(tree, object).var < 0) continue;
                    const size_t var = static_cast<size_t>(pathExpr(tree, object).var);
                    if (const std::string* name = tree.indexName(static_cast<int32_t>(i))) fieldWrites[var].insert(*name);
                    else dynamicWrites[var] = 1;
                }
            }

            PathScanValues eval(int32_t e) {
                if (depth >= PATH_SCAN_MAX_DEPTH) return wild();
                depth++;
                PathScanValues values = evalInner(tree.unwrap(e));
                depth--;
                return values;
            }

        private:
            const LuaAstTree& tree;
            std::vector<uint8_t> varState;          // 0 not evaluated, 1 being evaluated, 2 done
            std::vector<PathScanValues> varValues;
            std::unordered_map<std::string, uint8_t> globalState;
            std::unordered_map<std::string, PathScanValues> globalValues;
            std::vector<std::set<std::string>> fieldWrites;
            std::vector<uint8_t> dynamicWrites;
            int depth = 0;

            static PathScanValues wild() { return {std::string(1, PATH_SCAN_WILD)}; }

            bool constantLocal(int32_t var) const {
                const LuaAstVar& v = tree.vars[static_cast<size_t>(var)];
                return v.writes == 0 && v.origin == LuaAstVarOrigin::Local && v.init >= 0;
            }

            PathScanValues local(int32_t var) {
                const size_t index = static_cast<size_t>(var);
                if (varState[index] == 2) return varValues[index];
                if (varState[index] == 1 || !constantLocal(var)) return wild();
                varState[index] = 1;
                varValues[index] = eval(tree.vars[index].init);
                varState[index] = 2;
                return varValues[index];
            }

            PathScanValues global(const std::string& name) {
                const auto found = tree.globals.find(name);
                if (found == tree.globals.end() || found->second.writes != 1 || found->second.value < 0) return wild();
                uint8_t& state = globalState[name];
                if (state == 2) return globalValues[name];
                if (state == 1) return wild();
                state = 1;
                PathScanValues values = eval(found->second.value);
                globalState[name] = 2;
                globalValues[name] = values;
                return values;
            }

            // `P.name` of `local P = { name = <constant> }`, never assigned
            PathScanValues field(int32_t index) {
                const std::string* name = tree.indexName(index);
                const int32_t object = tree.unwrap(pathExpr(tree, index).a);
                if (!name || pathExpr(tree, object).kind != LuaAstExprKind::Name || pathExpr(tree, object).var < 0) return wild();
                const int32_t var = pathExpr(tree, object).var;
                if (!constantLocal(var) || dynamicWrites[static_cast<size_t>(var)] || fieldWrites[static_cast<size_t>(var)].count(*name)) return wild();
                const int32_t table = tree.unwrap(tree.vars[static_cast<size_t>(var)].init);
                if (pathExpr(tree, table).kind != LuaAstExprKind::Table) return wild();
                int32_t value = -1;
                for (const LuaAstField& f : tree.tables[static_cast<size_t>(pathExpr(tree, table).a)]) {
                    const bool named = f.kind == LuaAstField::Kind::Named && f.name == *name;
                    const int32_t key = f.kind == LuaAstField::Kind::Keyed ? tree.unwrap(f.key) : -1;
                    const bool keyed = key >= 0 && pathExpr(tree, key).kind == LuaAstExprKind::String && pathExpr(tree, key).text == *name;
                    if (!named && !keyed) continue;
                    if (value >= 0) return wild();
                    value = f.value;
                }
                return value < 0 ? wild() : eval(value);
            }

            static PathScanValues join(const PathScanValues& left, PathScanValues right) {
                if (left.size() * right.size() > PATH_SCAN_MAX_ALTERNATIVES) right = wild();
                const PathScanValues first = left.size() > PATH_SCAN_MAX_ALTERNATIVES ? wild() : left;
                PathScanValues joined;
                for (const std::string& a : first) {
                    for (const std::string& b : right) {
                        std::string value = a;
                        pathScanAppend(value, b);
                        pathScanAddUnique(joined, value.size() > PATH_SCAN_MAX_LENGTH ? std::string(1, PATH_SCAN_WILD) : value);
                    }
                }
                return joined;
            }

            // string.format, or a local that is it
            bool isFormat(int32_t callee) const {
                callee = tree.unwrap(callee);
                const LuaAstExpr& e = pathExpr(tree, callee);
                if (e.kind == LuaAstExprKind::Name && e.var >= 0 && constantLocal(e.var)) {
                    callee = tree.unwrap(tree.vars[static_cast<size_t>(e.var)].init);
                }
                const std::string* name = tree.indexName(callee);
                return name && *name == "format" && tree.isGlobal(pathExpr(tree, callee).a, "string");
            }

            // every specifier a run-time part, but `%s` of a constant and `%d` of an integer
            PathScanValues format(const PathScanValues& formats, const std::vector<int32_t>& args, size_t firstArg) {
                PathScanValues results;
                for (const std::string& text : formats) {
                    if (text.find(PATH_SCAN_WILD) != std::string::npos) {
                        pathScanAddUnique(results, std::string(1, PATH_SCAN_WILD));
                        continue;
                    }
                    std::string out;
                    size_t arg = firstArg;
                    for (size_t i = 0; i < text.size(); i++) {
                        if (text[i] != '%') {
                            out += text[i];
                            continue;
                        }
                        if (i + 1 < text.size() && text[i + 1] == '%') {
                            out += '%';
                            i++;
                            continue;
                        }
                        size_t at = i + 1;
                        while (at < text.size() && std::strchr("-+ #0", text[at]) && text[at] != '\0') at++;
                        while (at < text.size() && text[at] >= '0' && text[at] <= '9') at++;
                        if (at < text.size() && text[at] == '.') {
                            at++;
                            while (at < text.size() && text[at] >= '0' && text[at] <= '9') at++;
                        }
                        if (at >= text.size()) {
                            out += text.substr(i);
                            break;
                        }
                        const char conversion = text[at];
                        std::string part(1, PATH_SCAN_WILD);
                        if (arg < args.size() && at == i + 1 && (conversion == 's' || conversion == 'd' || conversion == 'i')) {
                            const PathScanValues value = eval(args[arg]);
                            const bool integer = value.size() == 1 && !value[0].empty() &&
                                                 std::all_of(value[0].begin(), value[0].end(), [](char c) { return c >= '0' && c <= '9'; });
                            if (value.size() == 1 && (conversion == 's' || integer)) part = value[0];
                        }
                        arg++;
                        pathScanAppend(out, part);
                        i = at;
                    }
                    pathScanAddUnique(results, out.size() > PATH_SCAN_MAX_LENGTH ? std::string(1, PATH_SCAN_WILD) : out);
                }
                return results;
            }

            PathScanValues evalInner(int32_t e) {
                const LuaAstExpr& expr = pathExpr(tree, e);
                switch (expr.kind) {
                    case LuaAstExprKind::String:
                        return expr.text.size() > PATH_SCAN_MAX_LENGTH ? wild() : PathScanValues{expr.text};
                    case LuaAstExprKind::Number:
                        // Lua writes an integer as its digits; a float's text is not what it wrote
                        return std::all_of(expr.text.begin(), expr.text.end(), [](char c) { return c >= '0' && c <= '9'; }) ? PathScanValues{expr.text} : wild();
                    case LuaAstExprKind::Nil:
                    case LuaAstExprKind::False:
                        return {};
                    case LuaAstExprKind::Name:
                        return expr.var >= 0 ? local(expr.var) : global(expr.text);
                    case LuaAstExprKind::Index:
                        return field(e);
                    case LuaAstExprKind::Binary: {
                        if (expr.text == "..") return join(eval(expr.a), eval(expr.b));
                        if (expr.text == "and") return eval(expr.b);
                        if (expr.text == "or") {
                            PathScanValues values = eval(expr.a);
                            for (std::string& value : eval(expr.b)) pathScanAddUnique(values, std::move(value));
                            return values.size() > PATH_SCAN_MAX_ALTERNATIVES ? wild() : values;
                        }
                        return wild();
                    }
                    case LuaAstExprKind::Call:
                        if (isFormat(expr.a) && !expr.args.empty()) return format(eval(expr.args[0]), expr.args, 1);
                        return wild();
                    case LuaAstExprKind::MethodCall:
                        if (expr.text == "format") return format(eval(expr.a), expr.args, 0);
                        return wild();
                    default:
                        return wild();
                }
            }

        public:
            bool formatCall(int32_t e) const {
                const LuaAstExpr& expr = pathExpr(tree, e);
                return (expr.kind == LuaAstExprKind::Call && isFormat(expr.a) && !expr.args.empty()) ||
                       (expr.kind == LuaAstExprKind::MethodCall && expr.text == "format");
            }
        };

        // a part of a longer concatenation (through parentheses and `and` / `or`) is read with it
        bool pathScanInsideJoin(const LuaAstTree& tree, int32_t e) {
            int32_t parent = pathExpr(tree, e).parent;
            while (parent >= 0) {
                const LuaAstExpr& owner = pathExpr(tree, parent);
                if (owner.kind == LuaAstExprKind::Binary && owner.text == "..") return true;
                if (owner.kind != LuaAstExprKind::Paren && !(owner.kind == LuaAstExprKind::Binary && (owner.text == "and" || owner.text == "or"))) return false;
                parent = owner.parent;
            }
            return false;
        }

    }

    LuaPathScan scanLuaPaths(const std::string& source) {
        return scanLuaPaths(parseLuaAst(source));
    }

    LuaPathScan scanLuaPaths(const LuaAstTree& tree) {
        LuaPathScan scan;
        scan.parsed = tree.parsed;
        scan.diagnostics = tree.diagnostics;
        if (!tree.parsed) return scan;

        PathScanEvaluator evaluator(tree);
        std::set<std::tuple<int, uint32_t, std::string>> seen;
        auto report = [&](uint32_t line, const PathScanValues& values, bool module) {
            for (std::string value : values) {
                if (!module) pathScanUnwrapUrl(value);
                if (module) {
                    // the loader turns every dot of the name into a folder
                    for (char& c : value) {
                        if (c == '.') c = '/';
                    }
                    value += ".lua";
                }
                const bool runtime = value.find(PATH_SCAN_WILD) != std::string::npos;
                if (!runtime && !module) {
                    if (seen.insert({0, line, value}).second) scan.fixed.push_back({value, line});
                    continue;
                }
                if (runtime) {
                    const bool literal = std::any_of(value.begin(), value.end(), [](char c) { return c != PATH_SCAN_WILD; });
                    if (!literal || (!module && !pathScanLooksLikePath(value))) continue;
                }
                const bool resolvable = !runtime || pathScanResolvable(value);
                std::string glob = value;
                std::replace(glob.begin(), glob.end(), PATH_SCAN_WILD, '*');
                if (!seen.insert({resolvable ? 1 : 2, line, glob}).second) continue;
                (resolvable ? scan.patterns : scan.unresolved).push_back({glob, line, module});
            }
        };

        for (size_t i = 0; i < tree.exprs.size(); i++) {
            const int32_t index = static_cast<int32_t>(i);
            const LuaAstExpr& e = tree.exprs[i];
            if (e.kind == LuaAstExprKind::String) {
                if (seen.insert({0, e.line, e.text}).second) scan.fixed.push_back({e.text, e.line});
            } else if (e.kind == LuaAstExprKind::Call && tree.isGlobal(e.a, "require") && !e.args.empty()) {
                if (pathExpr(tree, tree.unwrap(e.args[0])).kind != LuaAstExprKind::String) report(e.line, evaluator.eval(e.args[0]), true);
            } else if (((e.kind == LuaAstExprKind::Binary && e.text == "..") || evaluator.formatCall(index)) && !pathScanInsideJoin(tree, index)) {
                report(e.line, evaluator.eval(index), false);
            }
        }
        return scan;
    }

}
