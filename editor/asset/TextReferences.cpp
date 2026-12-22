// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "TextReferences.h"

#include <algorithm>
#include <cctype>
#include <unordered_map>
#include <string>
#include <utility>

using namespace jasperengine::editor;

namespace {

    uint32_t lineAt(const std::string& text, size_t offset, size_t& lastOffset, uint32_t& lastLine) {
        // (an attribute found before another of its tag: the later one's line, never counted twice)
        if (offset < lastOffset) return lastLine;
        for (size_t i = lastOffset; i < offset && i < text.size(); i++) {
            if (text[i] == '\n') lastLine++;
        }
        lastOffset = offset;
        return lastLine;
    }

    std::string stripQuery(std::string target) {
        const size_t cut = target.find_first_of("?#");
        if (cut != std::string::npos) {
            target.erase(cut);
        }
        return target;
    }

    // the entities an attribute value may quote its CSS with (style="url(&quot;a.png&quot;)")
    std::string decodeAttributeEntities(const std::string& value) {
        std::string result;
        for (size_t i = 0; i < value.size(); i++) {
            if (value[i] == '&') {
                static const std::pair<const char*, char> entities[] = {{"&quot;", '"'}, {"&apos;", '\''}, {"&#39;", '\''}, {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}};
                bool decoded = false;
                for (const auto& [name, character] : entities) {
                    if (value.compare(i, std::char_traits<char>::length(name), name) == 0) {
                        result += character;
                        i += std::char_traits<char>::length(name) - 1;
                        decoded = true;
                        break;
                    }
                }
                if (decoded) continue;
            }
            result += value[i];
        }
        return result;
    }

    bool startsWithNoCase(const std::string& text, size_t at, const char* word) {
        for (size_t i = 0; word[i]; i++) {
            if (at + i >= text.size() || std::tolower(static_cast<unsigned char>(text[at + i])) != word[i]) {
                return false;
            }
        }
        return true;
    }

    // The quoted (or, for CSS url(), unquoted) value starting at text[at]
    bool readValue(const std::string& text, size_t at, std::string& value, size_t& end, bool allowUnquoted) {
        while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at]))) at++;
        if (at >= text.size()) return false;
        const char quote = text[at];
        if (quote == '"' || quote == '\'') {
            const size_t close = text.find(quote, at + 1);
            if (close == std::string::npos) return false;
            value = text.substr(at + 1, close - at - 1);
            end = close + 1;
            return true;
        }
        if (!allowUnquoted) return false;
        size_t close = at;
        while (close < text.size() && text[close] != ')' && !std::isspace(static_cast<unsigned char>(text[close]))) close++;
        value = text.substr(at, close - at);
        end = close;
        return !value.empty();
    }

}

bool TextReferences::isLocalTarget(const std::string& target) {
    if (target.empty() || target[0] == '#' || target[0] == '/' || target[0] == '\\') {
        return false;
    }
    const size_t colon = target.find(':');
    const size_t slash = target.find('/');
    if (colon != std::string::npos && (slash == std::string::npos || colon < slash)) {
        return false; // a scheme: http:, https:, data:, file:, mailto:, javascript:
    }
    return target.find("{{") == std::string::npos && target.find("${") == std::string::npos;
}

std::string TextReferences::assetRootTarget(const std::string& target) {
    // the HTML UI reads "/x" and "asset://x" from the assets directory (compat UrlResolver,
    // RootRelative); "//host/x" is a URL
    std::string rest;
    if (target.size() > 1 && target[0] == '/' && target[1] != '/') {
        rest = target.substr(1);
    } else if (target.size() > 8 && (target.compare(0, 8, "asset://") == 0 || target.compare(0, 8, "ASSET://") == 0)) {
        rest = target.substr(8);
    }
    return isLocalTarget(rest) ? rest : std::string();
}

bool TextReferences::isUiTarget(const std::string& target) {
    return isLocalTarget(target) || !assetRootTarget(target).empty();
}

std::string TextReferences::luaModulePath(const std::string& module) {
    std::string path = module;
    std::replace(path.begin(), path.end(), '.', '/');
    return path + ".lua";
}

std::vector<TextReference> TextReferences::scanHtml(const std::string& text) {
    std::vector<TextReference> found;
    size_t lastOffset = 0;
    uint32_t lastLine = 1;
    for (size_t i = 0; i < text.size(); i++) {
        if (text[i] != '<') continue;
        if (text.compare(i, 4, "<!--") == 0) {
            const size_t close = text.find("-->", i + 4);
            if (close == std::string::npos) break;
            i = close + 2;
            continue;
        }
        const size_t tagEnd = text.find('>', i);
        if (tagEnd == std::string::npos) break;
        const std::string tag = text.substr(i, tagEnd - i);
        // a stylesheet link, else any src / href is an image or another document, and a video's
        // poster an image (the HTML UI reads it from its source file, so an export ships it)
        std::string lowerTag = tag;
        std::transform(lowerTag.begin(), lowerTag.end(), lowerTag.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const bool stylesheet = lowerTag.compare(0, 5, "<link") == 0 && lowerTag.find("stylesheet") != std::string::npos;
        for (const char* attribute : {"href", "src", "poster"}) {
            for (size_t at = lowerTag.find(attribute); at != std::string::npos; at = lowerTag.find(attribute, at + 1)) {
                if (at > 0 && !std::isspace(static_cast<unsigned char>(lowerTag[at - 1]))) continue;
                size_t eq = at + std::char_traits<char>::length(attribute);
                while (eq < tag.size() && std::isspace(static_cast<unsigned char>(tag[eq]))) eq++;
                if (eq >= tag.size() || tag[eq] != '=') continue;
                std::string value;
                size_t end = 0;
                if (!readValue(tag, eq + 1, value, end, false)) continue;
                value = stripQuery(value);
                if (!isUiTarget(value)) continue;
                const bool isLinkHref = stylesheet && std::string(attribute) == "href";
                found.push_back({value, lineAt(text, i + at, lastOffset, lastLine),
                                 isLinkHref ? DepEdgeKind::UIStylesheet : DepEdgeKind::UIImage});
            }
        }
        // inline styles and <style> blocks reference files through CSS
        for (size_t at = lowerTag.find("style"); at != std::string::npos; at = lowerTag.find("style", at + 1)) {
            if (at == 0 || !std::isspace(static_cast<unsigned char>(lowerTag[at - 1]))) continue;
            size_t eq = at + 5;
            while (eq < tag.size() && std::isspace(static_cast<unsigned char>(tag[eq]))) eq++;
            if (eq >= tag.size() || tag[eq] != '=') continue;
            std::string value;
            size_t end = 0;
            if (!readValue(tag, eq + 1, value, end, false)) continue;
            const uint32_t baseLine = lineAt(text, i + at, lastOffset, lastLine);
            for (TextReference reference : scanCss(decodeAttributeEntities(value))) {
                reference.line += baseLine - 1;
                found.push_back(reference);
            }
        }
        if (lowerTag.compare(0, 6, "<style") == 0) {
            const size_t close = text.find("</style", tagEnd);
            const std::string css = text.substr(tagEnd + 1, close == std::string::npos ? std::string::npos : close - tagEnd - 1);
            const uint32_t baseLine = lineAt(text, tagEnd, lastOffset, lastLine);
            for (TextReference reference : scanCss(css)) {
                reference.line += baseLine - 1;
                found.push_back(reference);
            }
        }
        i = tagEnd;
    }
    return found;
}

std::vector<TextReference> TextReferences::scanCss(const std::string& text) {
    std::vector<TextReference> found;
    size_t lastOffset = 0;
    uint32_t lastLine = 1;
    for (size_t i = 0; i < text.size(); i++) {
        if (text.compare(i, 2, "/*") == 0) {
            const size_t close = text.find("*/", i + 2);
            if (close == std::string::npos) break;
            i = close + 1;
            continue;
        }
        if (text[i] == '@' && startsWithNoCase(text, i + 1, "import")) {
            size_t at = i + 7;
            while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at]))) at++;
            std::string value;
            size_t end = 0;
            if (startsWithNoCase(text, at, "url(")) {
                if (!readValue(text, at + 4, value, end, true)) continue;
            } else if (!readValue(text, at, value, end, false)) {
                continue;
            }
            value = stripQuery(value);
            if (isUiTarget(value)) {
                found.push_back({value, lineAt(text, i, lastOffset, lastLine), DepEdgeKind::UIStylesheet});
            }
            i = end;
            continue;
        }
        if (text[i] == '@' && startsWithNoCase(text, i + 1, "spritesheet")) {
            // @spritesheet name { src: atlas.png; ... }: the atlas, beside the sheet
            const size_t open = text.find('{', i);
            const size_t close = open == std::string::npos ? std::string::npos : text.find('}', open);
            if (close == std::string::npos) break;
            for (size_t at = text.find("src", open); at != std::string::npos && at < close; at = text.find("src", at + 3)) {
                if (std::isalnum(static_cast<unsigned char>(text[at - 1])) || text[at - 1] == '-') continue;
                size_t colon = at + 3;
                while (colon < close && std::isspace(static_cast<unsigned char>(text[colon]))) colon++;
                if (colon >= close || text[colon] != ':') continue;
                size_t begin = colon + 1;
                while (begin < close && std::isspace(static_cast<unsigned char>(text[begin]))) begin++;
                size_t stop = begin;
                while (stop < close && text[stop] != ';') stop++;
                std::string value = text.substr(begin, stop - begin);
                while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) value.pop_back();
                if (value.size() >= 2 && (value[0] == '"' || value[0] == '\'') && value.back() == value[0]) value = value.substr(1, value.size() - 2);
                value = stripQuery(value);
                if (isUiTarget(value)) {
                    found.push_back({value, lineAt(text, begin, lastOffset, lastLine), DepEdgeKind::UIImage});
                }
                break;
            }
            i = close;
            continue;
        }
        // RCSS decorators: image(path ...) and svg(path ...), when the first token is a path (else a sprite's name)
        bool decorated = false;
        for (const char* decorator : {"image(", "svg("}) {
            const size_t length = std::char_traits<char>::length(decorator);
            if (!startsWithNoCase(text, i, decorator) || (i > 0 && (std::isalnum(static_cast<unsigned char>(text[i - 1])) || text[i - 1] == '-' || text[i - 1] == '_'))) continue;
            size_t begin = i + length;
            while (begin < text.size() && std::isspace(static_cast<unsigned char>(text[begin]))) begin++;
            std::string value;
            size_t end = begin;
            if (begin < text.size() && (text[begin] == '"' || text[begin] == '\'')) {
                if (!readValue(text, begin, value, end, false)) break;
            } else {
                while (end < text.size() && text[end] != ')' && text[end] != ',' && !std::isspace(static_cast<unsigned char>(text[end]))) end++;
                value = text.substr(begin, end - begin);
            }
            value = stripQuery(value);
            if ((value.find('.') != std::string::npos || value.find('/') != std::string::npos) && isUiTarget(value)) {
                found.push_back({value, lineAt(text, i, lastOffset, lastLine), DepEdgeKind::UIImage});
            }
            i = end > i ? end - 1 : i;
            decorated = true;
            break;
        }
        if (decorated) continue;
        if (startsWithNoCase(text, i, "url(") && (i == 0 || !std::isalnum(static_cast<unsigned char>(text[i - 1])))) {
            std::string value;
            size_t end = 0;
            if (!readValue(text, i + 4, value, end, true)) continue;
            value = stripQuery(value);
            if (isUiTarget(value)) {
                found.push_back({value, lineAt(text, i, lastOffset, lastLine), DepEdgeKind::UIImage});
            }
            i = end;
        }
    }
    return found;
}

std::vector<TextReference> TextReferences::scanLua(const std::string& text) {
    std::vector<TextReference> found;
    uint32_t line = 1;
    for (size_t i = 0; i < text.size(); i++) {
        const char c = text[i];
        if (c == '\n') {
            line++;
            continue;
        }
        if (c == '-' && text.compare(i, 2, "--") == 0) {
            // a comment to the end of the line, or a --[[ ]] block
            if (text.compare(i, 4, "--[[") == 0) {
                const size_t close = text.find("]]", i + 4);
                const size_t stop = close == std::string::npos ? text.size() : close + 2;
                line += static_cast<uint32_t>(std::count(text.begin() + static_cast<std::ptrdiff_t>(i), text.begin() + static_cast<std::ptrdiff_t>(stop), '\n'));
                i = stop - 1;
            } else {
                const size_t newline = text.find('\n', i);
                i = (newline == std::string::npos ? text.size() : newline) - 1;
            }
            continue;
        }
        if (c == '"' || c == '\'') {
            // skip string literals that are not require arguments
            const size_t close = text.find(c, i + 1);
            if (close == std::string::npos) break;
            i = close;
            continue;
        }
        if (text.compare(i, 7, "require") != 0 || (i > 0 && (std::isalnum(static_cast<unsigned char>(text[i - 1])) || text[i - 1] == '_' || text[i - 1] == '.'))) {
            continue;
        }
        size_t at = i + 7;
        if (at < text.size() && (std::isalnum(static_cast<unsigned char>(text[at])) || text[at] == '_')) continue;
        while (at < text.size() && (text[at] == ' ' || text[at] == '\t')) at++;
        if (at < text.size() && text[at] == '(') at++;
        std::string value;
        size_t end = 0;
        if (readValue(text, at, value, end, false) && !value.empty()) {
            found.push_back({value, line, DepEdgeKind::LuaRequire});
            i = end - 1;
        }
    }
    return found;
}

std::vector<std::string> TextReferences::scanStringLiterals(const std::string& text, bool lua) {
    std::vector<std::string> found;
    // Lua's long brackets: [[, [=[, [==[ ... (also after "--", a block comment)
    auto longBracket = [&](size_t at, size_t& level) {
        if (at >= text.size() || text[at] != '[') return false;
        size_t i = at + 1;
        while (i < text.size() && text[i] == '=') i++;
        if (i >= text.size() || text[i] != '[') return false;
        level = i - at - 1;
        return true;
    };
    auto longClose = [&](size_t from, size_t level) { return text.find("]" + std::string(level, '=') + "]", from); };
    for (size_t i = 0; i < text.size(); i++) {
        const char c = text[i];
        size_t level = 0;
        if (lua && c == '-' && text.compare(i, 2, "--") == 0) {
            if (longBracket(i + 2, level)) {
                const size_t close = longClose(i + 4 + level, level);
                i = close == std::string::npos ? text.size() : close + level + 1;
            } else {
                const size_t newline = text.find('\n', i);
                i = newline == std::string::npos ? text.size() : newline;
            }
            continue;
        }
        if (!lua && c == '/' && text.compare(i, 2, "//") == 0) {
            const size_t newline = text.find('\n', i);
            i = newline == std::string::npos ? text.size() : newline;
            continue;
        }
        if (!lua && c == '/' && text.compare(i, 2, "/*") == 0) {
            const size_t close = text.find("*/", i + 2);
            i = close == std::string::npos ? text.size() : close + 1;
            continue;
        }
        if (lua && longBracket(i, level)) {
            const size_t begin = i + 2 + level;
            const size_t close = longClose(begin, level);
            if (close == std::string::npos) break;
            found.push_back(text.substr(begin, close - begin));
            i = close + level + 1;
            continue;
        }
        if (c != '"' && c != '\'') continue;
        size_t end = i + 1;
        while (end < text.size() && text[end] != c && text[end] != '\n') end += text[end] == '\\' ? 2 : 1;
        if (end >= text.size()) break;
        if (text[end] == c) found.push_back(text.substr(i + 1, end - i - 1));
        i = end;
    }
    return found;
}

namespace {

    struct ConcatToken {
        enum Kind { String, Name, Concat, Other } kind = Other;
        std::string text;       // a string's value as written, a name, else the character
        uint32_t line = 1;
    };

    // Lua source as strings, names (dotted: a.b.c), `..` and single characters, comments skipped
    std::vector<ConcatToken> concatTokens(const std::string& text) {
        std::vector<ConcatToken> tokens;
        uint32_t line = 1;
        auto longBracket = [&](size_t at, size_t& level) {
            if (at >= text.size() || text[at] != '[') return false;
            size_t i = at + 1;
            while (i < text.size() && text[i] == '=') i++;
            if (i >= text.size() || text[i] != '[') return false;
            level = i - at - 1;
            return true;
        };
        auto countLines = [&](size_t from, size_t to) {
            line += static_cast<uint32_t>(std::count(text.begin() + static_cast<std::ptrdiff_t>(from), text.begin() + static_cast<std::ptrdiff_t>(std::min(to, text.size())), '\n'));
        };
        for (size_t i = 0; i < text.size();) {
            const char c = text[i];
            size_t level = 0;
            if (c == '\n') {
                line++;
                i++;
            } else if (std::isspace(static_cast<unsigned char>(c))) {
                i++;
            } else if (c == '-' && text.compare(i, 2, "--") == 0) {
                if (longBracket(i + 2, level)) {
                    const size_t close = text.find("]" + std::string(level, '=') + "]", i + 4 + level);
                    const size_t stop = close == std::string::npos ? text.size() : close + level + 2;
                    countLines(i, stop);
                    i = stop;
                } else {
                    const size_t newline = text.find('\n', i);
                    i = newline == std::string::npos ? text.size() : newline;
                }
            } else if (longBracket(i, level)) {
                const size_t begin = i + 2 + level;
                const size_t close = text.find("]" + std::string(level, '=') + "]", begin);
                const size_t stop = close == std::string::npos ? text.size() : close;
                tokens.push_back({ConcatToken::String, text.substr(begin, stop - begin), line});
                countLines(i, stop);
                i = close == std::string::npos ? text.size() : close + level + 2;
            } else if (c == '"' || c == '\'') {
                size_t end = i + 1;
                while (end < text.size() && text[end] != c && text[end] != '\n') end += text[end] == '\\' ? 2 : 1;
                end = std::min(end, text.size());
                tokens.push_back({ConcatToken::String, text.substr(i + 1, end - i - 1), line});
                i = end + 1;
            } else if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
                size_t end = i;
                while (end < text.size() && (std::isalnum(static_cast<unsigned char>(text[end])) || text[end] == '_' ||
                                             (text[end] == '.' && end + 1 < text.size() && text[end + 1] != '.'))) end++;
                tokens.push_back({ConcatToken::Name, text.substr(i, end - i), line});
                i = end;
            } else if (std::isdigit(static_cast<unsigned char>(c))) {
                size_t end = i;
                while (end < text.size() && (std::isalnum(static_cast<unsigned char>(text[end])) || (text[end] == '.' && text.compare(end, 2, "..") != 0))) end++;
                tokens.push_back({ConcatToken::Other, text.substr(i, end - i), line});
                i = end;
            } else if (text.compare(i, 3, "...") == 0) {
                tokens.push_back({ConcatToken::Other, "...", line});
                i += 3;
            } else if (text.compare(i, 2, "..") == 0) {
                tokens.push_back({ConcatToken::Concat, "..", line});
                i += 2;
            } else {
                tokens.push_back({ConcatToken::Other, std::string(1, c), line});
                i++;
            }
        }
        return tokens;
    }

    bool isConcatOther(const std::vector<ConcatToken>& tokens, size_t at, const char* text) {
        return at < tokens.size() && tokens[at].kind == ConcatToken::Other && tokens[at].text == text;
    }

}

std::vector<LuaConcatenation> TextReferences::scanLuaConcatenations(const std::string& text) {
    const std::vector<ConcatToken> tokens = concatTokens(text);

    // a local assigned once in the file, to a lone literal: its value is known
    std::unordered_map<std::string, int> assignments;
    std::unordered_map<std::string, std::string> literals;
    for (size_t i = 0; i + 1 < tokens.size(); i++) {
        if (tokens[i].kind != ConcatToken::Name || !isConcatOther(tokens, i + 1, "=") || isConcatOther(tokens, i + 2, "=")) continue;
        if (i > 0 && tokens[i - 1].kind == ConcatToken::Other && std::string("=~<>").find(tokens[i - 1].text) != std::string::npos) continue;
        assignments[tokens[i].text]++;
        const bool local = i > 0 && tokens[i - 1].kind == ConcatToken::Name && tokens[i - 1].text == "local";
        if (local && i + 2 < tokens.size() && tokens[i + 2].kind == ConcatToken::String && (i + 3 >= tokens.size() || tokens[i + 3].kind != ConcatToken::Concat)) {
            literals[tokens[i].text] = tokens[i + 2].text;
        }
    }
    // (a loop variable or a parameter of the same name is a second assignment too)
    for (size_t i = 0; i + 1 < tokens.size(); i++) {
        if (tokens[i].kind == ConcatToken::Name && (tokens[i].text == "for" || tokens[i].text == "function")) {
            for (size_t j = i + 1; j < tokens.size() && !(tokens[j].kind == ConcatToken::Name && (tokens[j].text == "in" || tokens[j].text == "do")) &&
                                   !isConcatOther(tokens, j, ")") && !isConcatOther(tokens, j, "="); j++) {
                if (tokens[j].kind == ConcatToken::Name) assignments[tokens[j].text] += 2;
            }
        }
    }

    // one operand at `at`: its value when known; `next` after it; false when there is none
    auto operand = [&](size_t at, std::optional<std::string>& value, size_t& next) {
        if (at >= tokens.size()) return false;
        const ConcatToken& token = tokens[at];
        next = at + 1;
        auto skipGroups = [&](size_t from) {
            size_t i = from;
            while (i < tokens.size() && (isConcatOther(tokens, i, "(") || isConcatOther(tokens, i, "[") || isConcatOther(tokens, i, ":") || tokens[i].kind == ConcatToken::String ||
                                         isConcatOther(tokens, i, "{"))) {
                if (isConcatOther(tokens, i, ":")) {
                    i += 2;
                    continue;
                }
                if (tokens[i].kind == ConcatToken::String) {
                    i++;
                    continue;
                }
                const std::string open = tokens[i].text;
                const std::string close = open == "(" ? ")" : open == "[" ? "]" : "}";
                int depth = 0;
                for (; i < tokens.size(); i++) {
                    if (isConcatOther(tokens, i, open.c_str())) depth++;
                    else if (isConcatOther(tokens, i, close.c_str()) && --depth == 0) break;
                }
                i++;
            }
            return i;
        };
        if (token.kind == ConcatToken::String) {
            value = token.text;
            return true;
        }
        static const char* const keywords[] = {"and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto", "if", "in",
                                               "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while"};
        if (token.kind == ConcatToken::Name && std::find_if(std::begin(keywords), std::end(keywords), [&](const char* word) { return token.text == word; }) != std::end(keywords)) {
            return false;
        }
        if (token.kind == ConcatToken::Name) {
            next = skipGroups(at + 1);
            const auto known = literals.find(token.text);
            if (next == at + 1 && known != literals.end() && assignments[token.text] == 1) value = known->second;
            else value.reset();
            return true;
        }
        if (isConcatOther(tokens, at, "(") || (token.kind == ConcatToken::Other && std::isdigit(static_cast<unsigned char>(token.text[0])))) {
            next = isConcatOther(tokens, at, "(") ? skipGroups(at) : at + 1;
            value.reset();
            return true;
        }
        return false;
    };

    // the call each token is an argument of (its name as written, "" outside any call)
    std::vector<std::string> enclosing(tokens.size());
    {
        std::vector<std::string> calls;
        for (size_t i = 0; i < tokens.size(); i++) {
            enclosing[i] = calls.empty() ? std::string() : calls.back();
            if (isConcatOther(tokens, i, "(")) calls.push_back(i > 0 && tokens[i - 1].kind == ConcatToken::Name ? tokens[i - 1].text : std::string());
            else if (isConcatOther(tokens, i, ")") && !calls.empty()) calls.pop_back();
        }
    }
    // tokens [first, end) are one whole argument of the call around them
    auto wholeArgument = [&](size_t first, size_t end) {
        return first > 0 && (isConcatOther(tokens, first - 1, "(") || isConcatOther(tokens, first - 1, ",")) &&
               (isConcatOther(tokens, end, ")") || isConcatOther(tokens, end, ",")) && !enclosing[first].empty();
    };

    std::vector<LuaConcatenation> found;
    for (size_t i = 0; i < tokens.size();) {
        LuaConcatenation chain;
        chain.line = tokens[i].line;
        bool literal = false;
        size_t at = i;
        std::optional<std::string> value;
        size_t next = i + 1;
        while (operand(at, value, next)) {
            literal = literal || tokens[at].kind == ConcatToken::String;
            chain.parts.push_back(value);
            at = next;
            if (at >= tokens.size() || tokens[at].kind != ConcatToken::Concat) break;
            at++;
        }
        const size_t parts = chain.parts.size();
        if (parts >= 2 && literal) {
            // the calls it is handed to: as an argument, or through a local assigned it once
            if (wholeArgument(i, at)) chain.callees.push_back(enclosing[i]);
            if (i >= 3 && isConcatOther(tokens, i - 1, "=") && tokens[i - 2].kind == ConcatToken::Name && tokens[i - 3].kind == ConcatToken::Name &&
                    tokens[i - 3].text == "local" && assignments[tokens[i - 2].text] == 1) {
                for (size_t j = 0; j < tokens.size(); j++) {
                    if (j != i - 2 && tokens[j].kind == ConcatToken::Name && tokens[j].text == tokens[i - 2].text && wholeArgument(j, j + 1))
                        chain.callees.push_back(enclosing[j]);
                }
            }
            found.push_back(std::move(chain));
        }
        // (a lone operand, a call say, is stepped into: a chain may be one of its arguments)
        i = parts >= 2 ? std::max(at, i + 1) : i + 1;
    }
    return found;
}

std::vector<TextReference> TextReferences::scanShader(const std::string& text) {
    std::vector<TextReference> found;
    uint32_t line = 1;
    for (size_t begin = 0; begin < text.size();) {
        size_t end = text.find('\n', begin);
        if (end == std::string::npos) end = text.size();
        size_t at = begin;
        while (at < end && (text[at] == ' ' || text[at] == '\t')) at++;
        if (at < end && text[at] == '#') {
            at++;
            while (at < end && (text[at] == ' ' || text[at] == '\t')) at++;
            if (text.compare(at, 7, "include") == 0) {
                at += 7;
                while (at < end && (text[at] == ' ' || text[at] == '\t')) at++;
                if (at < end && (text[at] == '"' || text[at] == '<')) {
                    const char close = text[at] == '"' ? '"' : '>';
                    const size_t stop = text.find(close, at + 1);
                    if (stop != std::string::npos && stop < end) {
                        found.push_back({text.substr(at + 1, stop - at - 1), line, DepEdgeKind::ShaderInclude});
                    }
                }
            }
        }
        line++;
        begin = end + 1;
    }
    return found;
}
