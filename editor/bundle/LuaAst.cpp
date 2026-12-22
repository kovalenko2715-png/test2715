// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "bundle/LuaAst.h"

#include <cstring>
#include <utility>

namespace jasperengine::editor {

    namespace {

        enum class LuaAstTokenKind : uint8_t { Eof, Name, String, Number, Keyword, Symbol };

        struct LuaAstToken {
            LuaAstTokenKind kind = LuaAstTokenKind::Eof;
            uint32_t line = 1;
            std::string text;
        };

        // what a failed lex or parse throws: the parse stops there and keeps nothing of the tree
        struct LuaAstSyntaxError {
            uint32_t line = 0;
            std::string message;
        };

        // LUAI_MAXCCALLS: Lua refuses deeper nesting too, so no file that runs is cut by it
        constexpr int LUA_AST_MAX_DEPTH = 200;

        bool luaAstIsKeyword(const std::string& word) {
            static const char* const words[] = {"and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto", "if", "in",
                                                "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while"};
            for (const char* candidate : words) {
                if (word == candidate) return true;
            }
            return false;
        }

        bool luaAstIsAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
        bool luaAstIsDigit(char c) { return c >= '0' && c <= '9'; }
        bool luaAstIsHex(char c) { return luaAstIsDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
        int luaAstHexValue(char c) { return luaAstIsDigit(c) ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : c - 'A' + 10; }

        // a numeral as Lua's reader accepts it: decimal or hexadecimal, a fraction, an exponent
        bool luaAstValidNumber(const std::string& text) {
            size_t i = 0;
            const bool hex = text.size() > 1 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X');
            if (hex) i = 2;
            auto digit = [&](char c) { return hex ? luaAstIsHex(c) : luaAstIsDigit(c); };
            size_t digits = 0;
            while (i < text.size() && digit(text[i])) { i++; digits++; }
            if (i < text.size() && text[i] == '.') {
                i++;
                while (i < text.size() && digit(text[i])) { i++; digits++; }
            }
            if (digits == 0) return false;
            if (i < text.size() && (hex ? (text[i] == 'p' || text[i] == 'P') : (text[i] == 'e' || text[i] == 'E'))) {
                i++;
                if (i < text.size() && (text[i] == '+' || text[i] == '-')) i++;
                size_t exponent = 0;
                while (i < text.size() && luaAstIsDigit(text[i])) { i++; exponent++; }
                if (exponent == 0) return false;
            }
            return i == text.size();
        }

        void luaAstAppendUtf8(std::string& out, uint32_t code) {
            // as luaO_utf8esc: up to 6 bytes, for code points up to 2^31
            if (code < 0x80) {
                out += static_cast<char>(code);
                return;
            }
            char buffer[8];
            int count = 0;
            uint32_t limit = 0x3f;
            do {
                buffer[7 - count++] = static_cast<char>(0x80 | (code & 0x3f));
                code >>= 6;
                limit >>= 1;
            } while (code > limit);
            buffer[7 - count] = static_cast<char>((~limit << 1) | code);
            out.append(buffer + 7 - count, static_cast<size_t>(count) + 1);
        }

        class LuaAstLexer {
        public:
            LuaAstLexer(const std::string& source, LuaAstTree& tree) : s(source), tree(tree) {}

            void run(std::vector<LuaAstToken>& tokens) {
                // a UTF-8 byte order mark is not code
                if (s.compare(0, 3, "\xEF\xBB\xBF") == 0) i = 3;
                while (i < s.size()) {
                    const char c = s[i];
                    if (c == '\n' || c == '\r') {
                        skipNewline();
                        continue;
                    }
                    if (c == ' ' || c == '\t' || c == '\f' || c == '\v') {
                        i++;
                        continue;
                    }
                    const uint32_t start = line;
                    if (c == '-' && i + 1 < s.size() && s[i + 1] == '-') {
                        comment();
                        continue;
                    }
                    if (c == '[') {
                        const int level = longBracket(true);
                        if (level >= 0) {
                            std::string value;
                            readLong(static_cast<size_t>(level), &value, "string");
                            push(tokens, LuaAstTokenKind::String, start, std::move(value));
                            continue;
                        }
                    }
                    if (c == '"' || c == '\'') {
                        push(tokens, LuaAstTokenKind::String, start, readString(c));
                        continue;
                    }
                    if (luaAstIsDigit(c) || (c == '.' && i + 1 < s.size() && luaAstIsDigit(s[i + 1]))) {
                        push(tokens, LuaAstTokenKind::Number, start, readNumber());
                        continue;
                    }
                    if (luaAstIsAlpha(c)) {
                        const size_t begin = i;
                        while (i < s.size() && (luaAstIsAlpha(s[i]) || luaAstIsDigit(s[i]))) i++;
                        std::string word = s.substr(begin, i - begin);
                        const LuaAstTokenKind kind = luaAstIsKeyword(word) ? LuaAstTokenKind::Keyword : LuaAstTokenKind::Name;
                        push(tokens, kind, start, std::move(word));
                        continue;
                    }
                    push(tokens, LuaAstTokenKind::Symbol, start, readSymbol());
                }
                push(tokens, LuaAstTokenKind::Eof, line, std::string());
            }

        private:
            const std::string& s;
            LuaAstTree& tree;
            size_t i = 0;
            uint32_t line = 1;
            bool lineHasToken = false;

            [[noreturn]] void fail(const std::string& message) const { throw LuaAstSyntaxError{line, message}; }

            void push(std::vector<LuaAstToken>& tokens, LuaAstTokenKind kind, uint32_t at, std::string text) {
                tokens.push_back({kind, at, std::move(text)});
                lineHasToken = true;
            }

            // "\n", "\r", "\r\n" and "\n\r" are one line break each, as Lua counts them
            void skipNewline() {
                const char first = s[i++];
                if (i < s.size() && (s[i] == '\n' || s[i] == '\r') && s[i] != first) i++;
                line++;
                lineHasToken = false;
            }

            // the level of a long bracket opening at s[i] ("[[" 0, "[==[" 2), -1 when there is none;
            // "[=" without its second bracket is an error in code, a short comment after "--"
            int longBracket(bool strict) const {
                size_t at = i + 1;
                while (at < s.size() && s[at] == '=') at++;
                if (at < s.size() && s[at] == '[') return static_cast<int>(at - i - 1);
                if (strict && at > i + 1) fail("invalid long string delimiter");
                return -1;
            }

            void readLong(size_t level, std::string* value, const char* what) {
                i += level + 2;
                // a line break right after the opening bracket is not part of the text
                if (i < s.size() && (s[i] == '\n' || s[i] == '\r')) skipNewline();
                for (;;) {
                    if (i >= s.size()) fail(std::string("unfinished long ") + what);
                    const char c = s[i];
                    if (c == ']') {
                        size_t at = i + 1;
                        while (at < s.size() && s[at] == '=') at++;
                        if (at < s.size() && s[at] == ']' && at - i - 1 == level) {
                            i = at + 1;
                            return;
                        }
                        if (value) value->append(s, i, at - i);
                        i = at;
                        continue;
                    }
                    if (c == '\n' || c == '\r') {
                        skipNewline();
                        if (value) *value += '\n';
                        continue;
                    }
                    if (value) *value += c;
                    i++;
                }
            }

            void comment() {
                i += 2;
                if (i < s.size() && s[i] == '[') {
                    const int level = longBracket(false);
                    if (level >= 0) {
                        readLong(static_cast<size_t>(level), nullptr, "comment");
                        return;
                    }
                }
                const size_t begin = i;
                while (i < s.size() && s[i] != '\n' && s[i] != '\r') i++;
                if (!lineHasToken && i - begin >= 2 && s[begin] == '-' && s[begin + 1] == '@') {
                    tree.annotations.push_back({line, s.substr(begin + 2, i - begin - 2)});
                }
            }

            std::string readString(char quote) {
                std::string value;
                i++;
                for (;;) {
                    if (i >= s.size() || s[i] == '\n' || s[i] == '\r') fail("unfinished string");
                    const char c = s[i];
                    if (c == quote) {
                        i++;
                        return value;
                    }
                    if (c != '\\') {
                        value += c;
                        i++;
                        continue;
                    }
                    i++;
                    if (i >= s.size()) fail("unfinished string");
                    const char e = s[i];
                    switch (e) {
                        case 'a': value += '\a'; i++; break;
                        case 'b': value += '\b'; i++; break;
                        case 'f': value += '\f'; i++; break;
                        case 'n': value += '\n'; i++; break;
                        case 'r': value += '\r'; i++; break;
                        case 't': value += '\t'; i++; break;
                        case 'v': value += '\v'; i++; break;
                        case '\\': case '"': case '\'': value += e; i++; break;
                        case '\n': case '\r': value += '\n'; skipNewline(); break;
                        case 'x': {
                            if (i + 2 >= s.size() || !luaAstIsHex(s[i + 1]) || !luaAstIsHex(s[i + 2])) fail("hexadecimal digit expected");
                            value += static_cast<char>(luaAstHexValue(s[i + 1]) * 16 + luaAstHexValue(s[i + 2]));
                            i += 3;
                            break;
                        }
                        case 'z': {
                            i++;
                            while (i < s.size()) {
                                if (s[i] == '\n' || s[i] == '\r') skipNewline();
                                else if (s[i] == ' ' || s[i] == '\t' || s[i] == '\f' || s[i] == '\v') i++;
                                else break;
                            }
                            break;
                        }
                        case 'u': {
                            i++;
                            if (i >= s.size() || s[i] != '{') fail("missing '{' in \\u{xxxx}");
                            i++;
                            uint32_t code = 0;
                            size_t digits = 0;
                            while (i < s.size() && luaAstIsHex(s[i])) {
                                if (code > (0x7FFFFFFFu >> 4)) fail("UTF-8 value too large");
                                code = code * 16 + static_cast<uint32_t>(luaAstHexValue(s[i]));
                                i++;
                                digits++;
                            }
                            if (digits == 0) fail("hexadecimal digit expected");
                            if (i >= s.size() || s[i] != '}') fail("missing '}' in \\u{xxxx}");
                            i++;
                            luaAstAppendUtf8(value, code);
                            break;
                        }
                        default: {
                            if (!luaAstIsDigit(e)) fail("invalid escape sequence");
                            int code = 0;
                            for (int digits = 0; digits < 3 && i < s.size() && luaAstIsDigit(s[i]); digits++) code = code * 10 + (s[i++] - '0');
                            if (code > 255) fail("decimal escape too large");
                            value += static_cast<char>(code);
                            break;
                        }
                    }
                }
            }

            std::string readNumber() {
                const size_t begin = i;
                char exponent[2] = {'e', 'E'};
                if (s[i] == '0' && i + 1 < s.size() && (s[i + 1] == 'x' || s[i + 1] == 'X')) {
                    exponent[0] = 'p';
                    exponent[1] = 'P';
                    i += 2;
                }
                for (;;) {
                    if (i < s.size() && (s[i] == exponent[0] || s[i] == exponent[1])) {
                        i++;
                        if (i < s.size() && (s[i] == '+' || s[i] == '-')) i++;
                    } else if (i < s.size() && (luaAstIsHex(s[i]) || s[i] == '.')) {
                        i++;
                    } else {
                        break;
                    }
                }
                while (i < s.size() && (luaAstIsAlpha(s[i]) || luaAstIsDigit(s[i]))) i++;
                std::string text = s.substr(begin, i - begin);
                if (!luaAstValidNumber(text)) fail("malformed number near '" + text + "'");
                return text;
            }

            std::string readSymbol() {
                static const char* const symbols[] = {"...", "..", "==", "~=", "<=", ">=", "//", "::", "<<", ">>"};
                for (const char* symbol : symbols) {
                    const size_t length = std::strlen(symbol);
                    if (s.compare(i, length, symbol) == 0) {
                        i += length;
                        return symbol;
                    }
                }
                const char c = s[i];
                if (std::strchr("+-*/%^#&~|<>=(){}[];:,.", c) == nullptr || c == '\0') {
                    fail(std::string("unexpected symbol near '") + c + "'");
                }
                i++;
                return std::string(1, c);
            }
        };

        class LuaAstParser {
        public:
            LuaAstParser(const std::vector<LuaAstToken>& tokens, LuaAstTree& tree) : tokens(tokens), tree(tree) {}

            void run() {
                tree.functions.push_back({});
                tree.functions[0].vararg = true;
                const int32_t body = block();
                tree.functions[0].body = body;
                if (tok().kind != LuaAstTokenKind::Eof) fail("'<eof>' expected near " + nearText());
            }

        private:
            const std::vector<LuaAstToken>& tokens;
            LuaAstTree& tree;
            size_t pos = 0;
            int depth = 0;
            int32_t function = 0;
            std::vector<int32_t> active;
            std::unordered_map<std::string, std::vector<int32_t>> byName;

            struct DepthGuard {
                LuaAstParser& parser;
                explicit DepthGuard(LuaAstParser& owner) : parser(owner) {
                    if (++parser.depth > LUA_AST_MAX_DEPTH) parser.fail("too deeply nested");
                }
                ~DepthGuard() { parser.depth--; }
                DepthGuard(const DepthGuard&) = delete;
                DepthGuard& operator=(const DepthGuard&) = delete;
            };

            // ---- tokens ----

            const LuaAstToken& tok() const { return tokens[pos]; }
            const LuaAstToken& peek() const { return tokens[pos + 1 < tokens.size() ? pos + 1 : pos]; }
            void next() {
                if (tokens[pos].kind != LuaAstTokenKind::Eof) pos++;
            }
            bool isSym(const char* text) const { return tok().kind == LuaAstTokenKind::Symbol && tok().text == text; }
            bool isKw(const char* text) const { return tok().kind == LuaAstTokenKind::Keyword && tok().text == text; }
            bool testSym(const char* text) {
                if (!isSym(text)) return false;
                next();
                return true;
            }
            bool testKw(const char* text) {
                if (!isKw(text)) return false;
                next();
                return true;
            }

            [[noreturn]] void fail(const std::string& message) const { throw LuaAstSyntaxError{tok().line, message}; }

            std::string nearText() const {
                switch (tok().kind) {
                    case LuaAstTokenKind::Eof: return "<eof>";
                    case LuaAstTokenKind::String: return "'\"" + tok().text.substr(0, 40) + "\"'";
                    default: return "'" + tok().text + "'";
                }
            }

            void expectSym(const char* text) {
                if (!testSym(text)) fail(std::string("'") + text + "' expected near " + nearText());
            }
            void expectKw(const char* text) {
                if (!testKw(text)) fail(std::string("'") + text + "' expected near " + nearText());
            }
            // the closing word of a construct opened at `line`
            void expectClose(const char* text, const char* opener, uint32_t line) {
                const bool found = tok().kind != LuaAstTokenKind::Eof && tok().text == text &&
                                   (tok().kind == LuaAstTokenKind::Keyword || tok().kind == LuaAstTokenKind::Symbol);
                if (found) {
                    next();
                    return;
                }
                if (line == tok().line) fail(std::string("'") + text + "' expected near " + nearText());
                fail(std::string("'") + text + "' expected (to close '" + opener + "' at line " + std::to_string(line) + ") near " + nearText());
            }
            std::string checkName() {
                if (tok().kind != LuaAstTokenKind::Name) fail("<name> expected near " + nearText());
                std::string name = tok().text;
                next();
                return name;
            }

            // ---- tree ----

            int32_t newExpr(LuaAstExprKind kind, uint32_t line) {
                tree.exprs.push_back({});
                tree.exprs.back().kind = kind;
                tree.exprs.back().line = line;
                return static_cast<int32_t>(tree.exprs.size() - 1);
            }
            void adopt(int32_t parent, int32_t child) {
                if (child >= 0) tree.exprs[static_cast<size_t>(child)].parent = parent;
            }
            int32_t newStat(LuaAstStatKind kind, uint32_t line) {
                tree.stats.push_back({});
                tree.stats.back().kind = kind;
                tree.stats.back().line = line;
                tree.stats.back().function = function;
                return static_cast<int32_t>(tree.stats.size() - 1);
            }
            // the statement holds its expressions directly
            void own(int32_t stat) {
                const LuaAstStat& owner = tree.stats[static_cast<size_t>(stat)];
                for (int32_t e : owner.exprs) tree.exprs[static_cast<size_t>(e)].stat = stat;
                for (int32_t e : owner.targets) tree.exprs[static_cast<size_t>(e)].stat = stat;
            }

            // ---- scopes ----

            int32_t declare(const std::string& name, uint32_t line, LuaAstVarOrigin origin) {
                tree.vars.push_back({});
                LuaAstVar& var = tree.vars.back();
                var.name = name;
                var.line = line;
                var.origin = origin;
                var.function = function;
                return static_cast<int32_t>(tree.vars.size() - 1);
            }
            void activate(int32_t var) {
                active.push_back(var);
                byName[tree.vars[static_cast<size_t>(var)].name].push_back(var);
            }
            void closeScope(size_t mark) {
                while (active.size() > mark) {
                    byName[tree.vars[static_cast<size_t>(active.back())].name].pop_back();
                    active.pop_back();
                }
            }
            int32_t resolve(const std::string& name) const {
                const auto found = byName.find(name);
                return found == byName.end() || found->second.empty() ? -1 : found->second.back();
            }

            void countWrite(int32_t target, int32_t value) {
                LuaAstExpr& e = tree.exprs[static_cast<size_t>(target)];
                e.target = true;
                if (e.kind != LuaAstExprKind::Name) return;
                if (e.var >= 0) {
                    tree.vars[static_cast<size_t>(e.var)].writes++;
                    return;
                }
                LuaAstGlobal& global = tree.globals[e.text];
                if (global.writes++ == 0) global.value = value;
            }

            // ---- statements ----

            bool blockEnd() const {
                return tok().kind == LuaAstTokenKind::Eof || isKw("end") || isKw("else") || isKw("elseif") || isKw("until");
            }

            int32_t block() {
                DepthGuard guard(*this);
                const size_t mark = active.size();
                const int32_t b = statements();
                closeScope(mark);
                return b;
            }

            int32_t statements() {
                tree.blocks.push_back({});
                const int32_t b = static_cast<int32_t>(tree.blocks.size() - 1);
                while (!blockEnd()) {
                    if (isKw("return")) {
                        const int32_t s = returnStat();
                        tree.blocks[static_cast<size_t>(b)].stats.push_back(s);
                        break;
                    }
                    const int32_t s = statement();
                    if (s >= 0) tree.blocks[static_cast<size_t>(b)].stats.push_back(s);
                }
                return b;
            }

            int32_t returnStat() {
                const int32_t s = newStat(LuaAstStatKind::Return, tok().line);
                next();
                if (!blockEnd() && !isSym(";")) {
                    std::vector<int32_t> values = exprList();
                    tree.stats[static_cast<size_t>(s)].exprs = std::move(values);
                }
                testSym(";");
                own(s);
                return s;
            }

            int32_t statement() {
                const uint32_t line = tok().line;
                if (testSym(";")) return -1;
                if (isKw("if")) return ifStat(line);
                if (testKw("while")) {
                    const int32_t condition = expr();
                    expectKw("do");
                    const int32_t body = block();
                    expectClose("end", "while", line);
                    const int32_t s = newStat(LuaAstStatKind::While, line);
                    tree.stats[static_cast<size_t>(s)].exprs = {condition};
                    tree.stats[static_cast<size_t>(s)].blocks = {body};
                    own(s);
                    return s;
                }
                if (testKw("do")) {
                    const int32_t body = block();
                    expectClose("end", "do", line);
                    const int32_t s = newStat(LuaAstStatKind::Do, line);
                    tree.stats[static_cast<size_t>(s)].blocks = {body};
                    return s;
                }
                if (isKw("for")) return forStat(line);
                if (testKw("repeat")) {
                    DepthGuard guard(*this);
                    // the condition sees the body's locals
                    const size_t mark = active.size();
                    const int32_t body = statements();
                    expectClose("until", "repeat", line);
                    const int32_t condition = expr();
                    closeScope(mark);
                    const int32_t s = newStat(LuaAstStatKind::Repeat, line);
                    tree.stats[static_cast<size_t>(s)].exprs = {condition};
                    tree.stats[static_cast<size_t>(s)].blocks = {body};
                    own(s);
                    return s;
                }
                if (isKw("function")) return functionStat(line);
                if (testKw("local")) {
                    if (testKw("function")) return localFunction(line);
                    return localStat(line);
                }
                if (testSym("::")) {
                    checkName();
                    expectSym("::");
                    return newStat(LuaAstStatKind::Label, line);
                }
                if (testKw("break")) return newStat(LuaAstStatKind::Break, line);
                if (testKw("goto")) {
                    checkName();
                    return newStat(LuaAstStatKind::Goto, line);
                }
                return exprStat(line);
            }

            int32_t ifStat(uint32_t line) {
                std::vector<int32_t> conditions;
                std::vector<int32_t> bodies;
                do {
                    next();     // "if" or "elseif"
                    conditions.push_back(expr());
                    expectKw("then");
                    bodies.push_back(block());
                } while (isKw("elseif"));
                if (testKw("else")) bodies.push_back(block());
                expectClose("end", "if", line);
                const int32_t s = newStat(LuaAstStatKind::If, line);
                tree.stats[static_cast<size_t>(s)].exprs = std::move(conditions);
                tree.stats[static_cast<size_t>(s)].blocks = std::move(bodies);
                own(s);
                return s;
            }

            int32_t forStat(uint32_t line) {
                next();
                std::vector<std::string> names = {checkName()};
                std::vector<int32_t> exprs;
                LuaAstStatKind kind = LuaAstStatKind::NumericFor;
                if (testSym("=")) {
                    exprs.push_back(expr());
                    expectSym(",");
                    exprs.push_back(expr());
                    if (testSym(",")) exprs.push_back(expr());
                } else if (isSym(",") || isKw("in")) {
                    kind = LuaAstStatKind::GenericFor;
                    while (testSym(",")) names.push_back(checkName());
                    expectKw("in");
                    exprs = exprList();
                } else {
                    fail("'=' or 'in' expected near " + nearText());
                }
                expectKw("do");
                const size_t mark = active.size();
                std::vector<int32_t> vars;
                for (const std::string& name : names) {
                    vars.push_back(declare(name, line, LuaAstVarOrigin::LoopVariable));
                    activate(vars.back());
                }
                const int32_t body = block();
                closeScope(mark);
                expectClose("end", "for", line);
                const int32_t s = newStat(kind, line);
                tree.stats[static_cast<size_t>(s)].vars = std::move(vars);
                tree.stats[static_cast<size_t>(s)].exprs = std::move(exprs);
                tree.stats[static_cast<size_t>(s)].blocks = {body};
                own(s);
                return s;
            }

            int32_t functionStat(uint32_t line) {
                next();
                const uint32_t nameLine = tok().line;
                const std::string first = checkName();
                int32_t target = newExpr(LuaAstExprKind::Name, nameLine);
                tree.exprs[static_cast<size_t>(target)].text = first;
                tree.exprs[static_cast<size_t>(target)].var = resolve(first);
                bool method = false;
                while (isSym(".") || isSym(":")) {
                    method = isSym(":");
                    next();
                    target = fieldIndex(target, checkName());
                    if (method) break;
                }
                const int32_t fn = body(method, line);
                countWrite(target, fn);
                const int32_t s = newStat(LuaAstStatKind::Function, line);
                tree.stats[static_cast<size_t>(s)].method = method;
                tree.stats[static_cast<size_t>(s)].targets = {target};
                tree.stats[static_cast<size_t>(s)].exprs = {fn};
                own(s);
                return s;
            }

            int32_t localFunction(uint32_t line) {
                const std::string name = checkName();
                // the function sees itself: it can recurse
                const int32_t var = declare(name, line, LuaAstVarOrigin::LocalFunction);
                activate(var);
                const int32_t fn = body(false, line);
                tree.vars[static_cast<size_t>(var)].init = fn;
                const int32_t s = newStat(LuaAstStatKind::LocalFunction, line);
                tree.stats[static_cast<size_t>(s)].vars = {var};
                tree.stats[static_cast<size_t>(s)].exprs = {fn};
                own(s);
                return s;
            }

            int32_t localStat(uint32_t line) {
                std::vector<std::string> names;
                do {
                    names.push_back(checkName());
                    if (testSym("<")) {
                        const std::string attribute = checkName();
                        if (attribute != "const" && attribute != "close") fail("unknown attribute '" + attribute + "'");
                        expectSym(">");
                    }
                } while (testSym(","));
                std::vector<int32_t> values;
                if (testSym("=")) values = exprList();
                // declared after the values: `local x = x` reads the outer x
                std::vector<int32_t> vars;
                for (size_t i = 0; i < names.size(); i++) {
                    const int32_t var = declare(names[i], line, LuaAstVarOrigin::Local);
                    tree.vars[static_cast<size_t>(var)].init = i < values.size() ? values[i] : -1;
                    vars.push_back(var);
                }
                for (int32_t var : vars) activate(var);
                const int32_t s = newStat(LuaAstStatKind::Local, line);
                tree.stats[static_cast<size_t>(s)].vars = std::move(vars);
                tree.stats[static_cast<size_t>(s)].exprs = std::move(values);
                own(s);
                return s;
            }

            int32_t exprStat(uint32_t line) {
                const int32_t first = suffixedExpr();
                if (isSym("=") || isSym(",")) {
                    std::vector<int32_t> targets = {first};
                    while (testSym(",")) targets.push_back(suffixedExpr());
                    expectSym("=");
                    std::vector<int32_t> values = exprList();
                    for (size_t i = 0; i < targets.size(); i++) {
                        const LuaAstExprKind kind = tree.exprs[static_cast<size_t>(targets[i])].kind;
                        if (kind != LuaAstExprKind::Name && kind != LuaAstExprKind::Index) fail("syntax error near " + nearText());
                        countWrite(targets[i], i < values.size() ? values[i] : -1);
                    }
                    const int32_t s = newStat(LuaAstStatKind::Assign, line);
                    tree.stats[static_cast<size_t>(s)].targets = std::move(targets);
                    tree.stats[static_cast<size_t>(s)].exprs = std::move(values);
                    own(s);
                    return s;
                }
                const LuaAstExprKind kind = tree.exprs[static_cast<size_t>(first)].kind;
                if (kind != LuaAstExprKind::Call && kind != LuaAstExprKind::MethodCall) fail("syntax error near " + nearText());
                const int32_t s = newStat(LuaAstStatKind::Call, line);
                tree.stats[static_cast<size_t>(s)].exprs = {first};
                own(s);
                return s;
            }

            // ---- expressions ----

            std::vector<int32_t> exprList() {
                std::vector<int32_t> list = {expr()};
                while (testSym(",")) list.push_back(expr());
                return list;
            }

            int32_t expr() { return subExpr(0); }

            // lparser.c's priority table: left and right priority of each binary operator
            static bool binaryPriority(const LuaAstToken& token, int& left, int& right) {
                struct Entry { const char* op; int left; int right; };
                static const Entry table[] = {
                    {"or", 1, 1}, {"and", 2, 2},
                    {"<", 3, 3}, {">", 3, 3}, {"<=", 3, 3}, {">=", 3, 3}, {"~=", 3, 3}, {"==", 3, 3},
                    {"|", 4, 4}, {"~", 5, 5}, {"&", 6, 6}, {"<<", 7, 7}, {">>", 7, 7},
                    {"..", 9, 8}, {"+", 10, 10}, {"-", 10, 10},
                    {"*", 11, 11}, {"/", 11, 11}, {"//", 11, 11}, {"%", 11, 11}, {"^", 14, 13}};
                if (token.kind != LuaAstTokenKind::Symbol && token.kind != LuaAstTokenKind::Keyword) return false;
                for (const Entry& entry : table) {
                    if (token.text == entry.op) {
                        left = entry.left;
                        right = entry.right;
                        return true;
                    }
                }
                return false;
            }

            int32_t subExpr(int limit) {
                DepthGuard guard(*this);
                int32_t left = -1;
                const uint32_t line = tok().line;
                if (isKw("not") || isSym("-") || isSym("#") || isSym("~")) {
                    const std::string op = tok().text;
                    next();
                    const int32_t operand = subExpr(12);
                    left = newExpr(LuaAstExprKind::Unary, line);
                    tree.exprs[static_cast<size_t>(left)].text = op;
                    tree.exprs[static_cast<size_t>(left)].a = operand;
                    adopt(left, operand);
                } else {
                    left = simpleExpr();
                }
                int leftPriority = 0;
                int rightPriority = 0;
                while (binaryPriority(tok(), leftPriority, rightPriority) && leftPriority > limit) {
                    const std::string op = tok().text;
                    next();
                    const int32_t right = subExpr(rightPriority);
                    const int32_t binary = newExpr(LuaAstExprKind::Binary, tree.exprs[static_cast<size_t>(left)].line);
                    tree.exprs[static_cast<size_t>(binary)].text = op;
                    tree.exprs[static_cast<size_t>(binary)].a = left;
                    tree.exprs[static_cast<size_t>(binary)].b = right;
                    adopt(binary, left);
                    adopt(binary, right);
                    left = binary;
                }
                return left;
            }

            int32_t simpleExpr() {
                const uint32_t line = tok().line;
                switch (tok().kind) {
                    case LuaAstTokenKind::Number:
                    case LuaAstTokenKind::String: {
                        const int32_t e = newExpr(tok().kind == LuaAstTokenKind::Number ? LuaAstExprKind::Number : LuaAstExprKind::String, line);
                        tree.exprs[static_cast<size_t>(e)].text = tok().text;
                        next();
                        return e;
                    }
                    case LuaAstTokenKind::Keyword:
                        if (testKw("nil")) return newExpr(LuaAstExprKind::Nil, line);
                        if (testKw("true")) return newExpr(LuaAstExprKind::True, line);
                        if (testKw("false")) return newExpr(LuaAstExprKind::False, line);
                        if (testKw("function")) return body(false, line);
                        break;
                    case LuaAstTokenKind::Symbol:
                        if (isSym("...")) {
                            if (!tree.functions[static_cast<size_t>(function)].vararg) fail("cannot use '...' outside a vararg function near '...'");
                            next();
                            return newExpr(LuaAstExprKind::Vararg, line);
                        }
                        if (isSym("{")) return constructor();
                        break;
                    default:
                        break;
                }
                return suffixedExpr();
            }

            int32_t primaryExpr() {
                const uint32_t line = tok().line;
                if (tok().kind == LuaAstTokenKind::Name) {
                    const int32_t e = newExpr(LuaAstExprKind::Name, line);
                    tree.exprs[static_cast<size_t>(e)].text = tok().text;
                    tree.exprs[static_cast<size_t>(e)].var = resolve(tok().text);
                    next();
                    return e;
                }
                if (testSym("(")) {
                    const int32_t inner = expr();
                    expectClose(")", "(", line);
                    const int32_t e = newExpr(LuaAstExprKind::Paren, line);
                    tree.exprs[static_cast<size_t>(e)].a = inner;
                    adopt(e, inner);
                    return e;
                }
                fail("unexpected symbol near " + nearText());
            }

            int32_t fieldIndex(int32_t object, const std::string& name) {
                const int32_t e = newExpr(LuaAstExprKind::Index, tree.exprs[static_cast<size_t>(object)].line);
                tree.exprs[static_cast<size_t>(e)].a = object;
                tree.exprs[static_cast<size_t>(e)].text = name;
                adopt(e, object);
                return e;
            }

            int32_t suffixedExpr() {
                int32_t e = primaryExpr();
                for (;;) {
                    const uint32_t line = tree.exprs[static_cast<size_t>(e)].line;
                    if (testSym(".")) {
                        e = fieldIndex(e, checkName());
                    } else if (testSym("[")) {
                        const int32_t key = expr();
                        expectSym("]");
                        const int32_t index = newExpr(LuaAstExprKind::Index, line);
                        tree.exprs[static_cast<size_t>(index)].a = e;
                        tree.exprs[static_cast<size_t>(index)].b = key;
                        adopt(index, e);
                        adopt(index, key);
                        e = index;
                    } else if (testSym(":")) {
                        const std::string method = checkName();
                        std::vector<int32_t> args = callArgs();
                        const int32_t call = newExpr(LuaAstExprKind::MethodCall, line);
                        tree.exprs[static_cast<size_t>(call)].a = e;
                        tree.exprs[static_cast<size_t>(call)].text = method;
                        adopt(call, e);
                        for (int32_t arg : args) adopt(call, arg);
                        tree.exprs[static_cast<size_t>(call)].args = std::move(args);
                        e = call;
                    } else if (isSym("(") || isSym("{") || tok().kind == LuaAstTokenKind::String) {
                        std::vector<int32_t> args = callArgs();
                        const int32_t call = newExpr(LuaAstExprKind::Call, line);
                        tree.exprs[static_cast<size_t>(call)].a = e;
                        adopt(call, e);
                        for (int32_t arg : args) adopt(call, arg);
                        tree.exprs[static_cast<size_t>(call)].args = std::move(args);
                        e = call;
                    } else {
                        return e;
                    }
                }
            }

            std::vector<int32_t> callArgs() {
                const uint32_t line = tok().line;
                if (tok().kind == LuaAstTokenKind::String) {
                    const int32_t e = newExpr(LuaAstExprKind::String, line);
                    tree.exprs[static_cast<size_t>(e)].text = tok().text;
                    next();
                    return {e};
                }
                if (isSym("{")) return {constructor()};
                expectSym("(");
                std::vector<int32_t> args;
                if (!isSym(")")) args = exprList();
                expectClose(")", "(", line);
                return args;
            }

            int32_t constructor() {
                const uint32_t line = tok().line;
                expectSym("{");
                std::vector<LuaAstField> fields;
                while (!isSym("}")) {
                    LuaAstField field;
                    field.line = tok().line;
                    if (tok().kind == LuaAstTokenKind::Name && peek().kind == LuaAstTokenKind::Symbol && peek().text == "=") {
                        field.kind = LuaAstField::Kind::Named;
                        field.name = tok().text;
                        next();
                        next();
                        field.value = expr();
                    } else if (testSym("[")) {
                        field.kind = LuaAstField::Kind::Keyed;
                        field.key = expr();
                        expectSym("]");
                        expectSym("=");
                        field.value = expr();
                    } else {
                        field.value = expr();
                    }
                    fields.push_back(std::move(field));
                    if (!testSym(",") && !testSym(";")) break;
                }
                expectClose("}", "{", line);
                const int32_t e = newExpr(LuaAstExprKind::Table, line);
                for (const LuaAstField& field : fields) {
                    adopt(e, field.key);
                    adopt(e, field.value);
                }
                tree.exprs[static_cast<size_t>(e)].a = static_cast<int32_t>(tree.tables.size());
                tree.tables.push_back(std::move(fields));
                return e;
            }

            int32_t body(bool method, uint32_t line) {
                DepthGuard guard(*this);
                const int32_t index = static_cast<int32_t>(tree.functions.size());
                tree.functions.push_back({});
                tree.functions.back().line = line;
                const int32_t outer = function;
                function = index;
                const size_t mark = active.size();
                if (method) {
                    const int32_t self = declare("self", line, LuaAstVarOrigin::Self);
                    activate(self);
                    tree.functions[static_cast<size_t>(index)].self = self;
                }
                expectSym("(");
                if (!isSym(")")) {
                    do {
                        if (testSym("...")) {
                            tree.functions[static_cast<size_t>(index)].vararg = true;
                            break;
                        }
                        const uint32_t paramLine = tok().line;
                        const int32_t param = declare(checkName(), paramLine, LuaAstVarOrigin::Parameter);
                        activate(param);
                        tree.functions[static_cast<size_t>(index)].params.push_back(param);
                    } while (testSym(","));
                }
                expectSym(")");
                const int32_t statementsBlock = statements();
                tree.functions[static_cast<size_t>(index)].body = statementsBlock;
                expectClose("end", "function", line);
                closeScope(mark);
                function = outer;
                const int32_t e = newExpr(LuaAstExprKind::Function, line);
                tree.exprs[static_cast<size_t>(e)].a = index;
                return e;
            }
        };

    }

    int32_t LuaAstTree::unwrap(int32_t e) const {
        while (e >= 0 && exprs[static_cast<size_t>(e)].kind == LuaAstExprKind::Paren) e = exprs[static_cast<size_t>(e)].a;
        return e;
    }

    const std::string* LuaAstTree::indexName(int32_t e) const {
        if (e < 0 || exprs[static_cast<size_t>(e)].kind != LuaAstExprKind::Index) return nullptr;
        const LuaAstExpr& index = exprs[static_cast<size_t>(e)];
        if (index.b < 0) return &index.text;
        const int32_t key = unwrap(index.b);
        return exprs[static_cast<size_t>(key)].kind == LuaAstExprKind::String ? &exprs[static_cast<size_t>(key)].text : nullptr;
    }

    bool LuaAstTree::isGlobal(int32_t e, const char* name) const {
        e = unwrap(e);
        if (e < 0) return false;
        const LuaAstExpr& expr = exprs[static_cast<size_t>(e)];
        return expr.kind == LuaAstExprKind::Name && expr.var < 0 && expr.text == name;
    }

    LuaAstTree parseLuaAst(const std::string& source) {
        LuaAstTree tree;
        try {
            std::vector<LuaAstToken> tokens;
            LuaAstLexer(source, tree).run(tokens);
            LuaAstParser(tokens, tree).run();
            tree.parsed = true;
        } catch (const LuaAstSyntaxError& error) {
            // nothing of a source that does not parse is known; its annotations were read before
            LuaAstTree failed;
            failed.annotations = std::move(tree.annotations);
            failed.diagnostics.push_back({error.line, error.message});
            return failed;
        }
        return tree;
    }

}
