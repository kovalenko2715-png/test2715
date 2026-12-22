// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// A syntax tree of a Lua 5.4 source, for the analyses a bundle export runs on its scripts
// (docs/specs/content-bundles.md R5, R20, D9): the API a file uses and defines, and the paths it
// builds. A recursive-descent parser of the whole grammar, written here rather than driven
// through the vendored Lua's: that one emits bytecode with no tree, reports errors by longjmp
// and needs a lua_State. Names are resolved to their declarations while parsing, as Lua scopes
// them, so an analysis never mistakes a shadowing local for the module of the same name.
//
// A source that does not lex or parse gives parsed = false, one diagnostic and an empty tree;
// nesting is capped as Lua caps it, so no input recurses without bound. Linear in the source.

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace jasperengine::editor {

    struct LuaDiagnostic {
        uint32_t line = 0;      // 1-based; 0 for the whole file
        std::string message;
    };

    enum class LuaAstExprKind : uint8_t {
        Nil, True, False, Number, String, Vararg,
        Function,       // a = the function's index
        Table,          // a = the table's index (LuaAstTree::tables)
        Name,           // text = the name, var = its local (-1: a global)
        Index,          // a = object; `a.b`: text = "b", b = -1; `a[k]`: b = k
        Call,           // a = callee, args
        MethodCall,     // a = object, text = method, args
        Binary,         // text = operator ("..", "+", "and", ...), a and b
        Unary,          // text = operator ("-", "not", "#", "~"), a
        Paren           // a: `(e)`, which keeps one value
    };

    struct LuaAstExpr {
        LuaAstExprKind kind = LuaAstExprKind::Nil;
        bool target = false;    // assigned to (an assignment's left side, `function a.b()`'s name)
        uint32_t line = 1;      // of the expression's first token
        std::string text;       // String: the value, escapes decoded; Number: as written
        int32_t a = -1;
        int32_t b = -1;
        int32_t var = -1;
        int32_t parent = -1;    // the expression it is part of; -1 when a statement holds it
        int32_t stat = -1;      // the statement that holds it directly, else -1
        std::vector<int32_t> args;
    };

    struct LuaAstField {
        enum class Kind : uint8_t { Positional, Named, Keyed } kind = Kind::Positional;
        std::string name;       // Named: `name = v`
        int32_t key = -1;       // Keyed: `[key] = v`
        int32_t value = -1;
        uint32_t line = 1;
    };

    enum class LuaAstVarOrigin : uint8_t { Local, LocalFunction, Parameter, Self, LoopVariable };

    struct LuaAstVar {
        std::string name;
        uint32_t line = 1;
        LuaAstVarOrigin origin = LuaAstVarOrigin::Local;
        int32_t function = 0;   // the function declaring it (0: the main chunk)
        int32_t init = -1;      // the expression a `local` or `local function` gives it, else -1
        uint32_t writes = 0;    // assignments after its declaration
    };

    struct LuaAstGlobal {
        uint32_t writes = 0;
        int32_t value = -1;     // the expression its first assignment gives it, -1 when there is none
    };

    enum class LuaAstStatKind : uint8_t {
        Local, Assign, Call, Do, While, Repeat, If, NumericFor, GenericFor,
        Function, LocalFunction, Return, Break, Goto, Label
    };

    struct LuaAstStat {
        LuaAstStatKind kind = LuaAstStatKind::Do;
        bool method = false;            // Function: `function a:b()`
        uint32_t line = 1;
        int32_t function = 0;           // the function it is in (0: the main chunk)
        std::vector<int32_t> vars;      // Local, LocalFunction, the fors: the locals declared
        std::vector<int32_t> targets;   // Assign: the left side; Function: the name
        // Local, Assign, Return: the values; Call: the call; If: the conditions; While, Repeat:
        // the condition; the fors: the range or the iterator list; Function, LocalFunction: the
        // function expression
        std::vector<int32_t> exprs;
        std::vector<int32_t> blocks;    // the bodies; If: one per condition, then the else
    };

    struct LuaAstBlock {
        std::vector<int32_t> stats;
    };

    struct LuaAstFunction {
        uint32_t line = 1;
        int32_t body = -1;
        int32_t self = -1;              // `function a:b()`'s implicit self
        bool vararg = false;
        std::vector<int32_t> params;
    };

    // a whole-line `---@<text>` comment: the annotations of docs/specs/content-bundles.md D14
    struct LuaAnnotation {
        uint32_t line = 1;
        std::string text;               // after "---@"
    };

    struct LuaAstTree {
        bool parsed = false;
        std::vector<LuaDiagnostic> diagnostics;
        std::vector<LuaAnnotation> annotations;     // also when the source does not parse: up to where it lexed
        std::vector<LuaAstExpr> exprs;
        std::vector<LuaAstStat> stats;
        std::vector<LuaAstBlock> blocks;
        std::vector<LuaAstFunction> functions;      // [0]: the main chunk
        std::vector<LuaAstVar> vars;                // in declaration order
        std::vector<std::vector<LuaAstField>> tables;
        std::unordered_map<std::string, LuaAstGlobal> globals;     // the globals the file assigns

        // e without the parentheses around it
        int32_t unwrap(int32_t e) const;
        // the name an Index reads with a literal (`a.b`, `a["b"]`), nullptr otherwise
        const std::string* indexName(int32_t e) const;
        // e is the global `name`, not shadowed by a local
        bool isGlobal(int32_t e, const char* name) const;
    };

    LuaAstTree parseLuaAst(const std::string& source);

}
