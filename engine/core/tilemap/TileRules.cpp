// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/TileRules.h"

#include "io/AtomicFile.h"

#include "json.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <random>
#include <set>

using namespace jasperengine;

namespace {

    using TrJson = nlohmann::json;

    // ---- writing: by hand, because §6.2's key order and one item per line are the format

    std::string trQuoted(const std::string& text){
        return TrJson(text).dump(-1, ' ', false, TrJson::error_handler_t::replace);
    }

    // through nlohmann's float overload: the shortest text that reads back as this float (a double
    // path would print 0.3f as 0.30000001192...)
    std::string trFloatText(float value){
        char buffer[64];
        char* end = nlohmann::detail::to_chars(buffer, buffer + sizeof(buffer), std::isfinite(value) ? value : 0.0f);
        return std::string(buffer, end);
    }

    std::string trPairText(int64_t a, int64_t b){
        return "[" + std::to_string(a) + ", " + std::to_string(b) + "]";
    }

    class TrObject{
    public:
        explicit TrObject(std::string& target): out(target){
            out.push_back('{');
        }
        void raw(const char* key, const std::string& value){
            if (!first)
                out += ", ";
            first = false;
            out += '"';
            out += key;
            out += "\": ";
            out += value;
        }
        void end(){
            out.push_back('}');
        }

    private:
        std::string& out;
        bool first = true;
    };

    const char* trOneWayName(TileOneWayDirection direction){
        switch (direction){
            case TileOneWayDirection::Up: return "up";
            case TileOneWayDirection::Down: return "down";
            case TileOneWayDirection::Left: return "left";
            case TileOneWayDirection::Right: return "right";
        }
        return "up";
    }

    std::string trAssetRefText(const AssetRef& ref){
        std::string text;
        TrObject object(text);
        object.raw("path", trQuoted(ref.path));
        if (!ref.guid.isNull())
            object.raw("guid", trQuoted(ref.guid.str()));
        object.end();
        return text;
    }

    std::string trTileRefText(const TileRef& ref){
        if (ref.id >= 0)
            return std::to_string(ref.id);
        if (!ref.name.empty())
            return trQuoted(ref.name);
        return "null";
    }

    std::string trValueText(const TileValueDef& value){
        std::string text;
        TrObject object(text);
        object.raw("value", std::to_string(value.value));
        object.raw("name", trQuoted(value.name));
        object.raw("color", trQuoted(value.color));
        if (!value.group.empty())
            object.raw("group", trQuoted(value.group));
        switch (value.collision){
            case TileValueCollision::None: break;
            case TileValueCollision::Solid: object.raw("collision", "\"solid\""); break;
            case TileValueCollision::Sensor: object.raw("collision", "\"sensor\""); break;
            case TileValueCollision::OneWay:{
                std::string collision;
                TrObject inner(collision);
                inner.raw("kind", "\"one_way\"");
                inner.raw("direction", trQuoted(trOneWayName(value.oneWay)));
                inner.end();
                object.raw("collision", collision);
                break;
            }
        }
        if (value.navArea != -1)
            object.raw("nav_area", std::to_string(value.navArea));
        object.end();
        return text;
    }

    std::string trPatternText(const TileRulesData& data, const TilePattern& pattern){
        std::string text = "[";
        for (int row = 0; row < pattern.side; row++){
            std::string line;
            for (int column = 0; column < pattern.side; column++){
                if (column)
                    line += ' ';
                const size_t index = (size_t)(row * pattern.side + column);
                line += index < pattern.cells.size() ? tilerules::patternToken(data, pattern.cells[index]) : std::string(".");
            }
            text += (row ? ", " : "") + trQuoted(line);
        }
        return text + "]";
    }

    std::string trRuleText(const TileRulesData& data, const TileRule& rule){
        std::string text;
        TrObject object(text);
        object.raw("id", std::to_string(rule.id));
        object.raw("salt", std::to_string(rule.salt));
        if (!rule.name.empty())
            object.raw("name", trQuoted(rule.name));
        if (!rule.piece.empty())
            object.raw("piece", trQuoted(rule.piece));
        if (!rule.enabled)
            object.raw("enabled", "false");
        object.raw("pattern", trPatternText(data, rule.pattern));
        if (!rule.stop)
            object.raw("stop", "false");
        if (rule.mirror != TileRuleMirror::None)
            object.raw("mirror", trQuoted(tilerules::mirrorName(rule.mirror)));
        if (rule.rotate)
            object.raw("rotate", "true");
        if (!rule.tiles.empty()){
            std::string tiles = "[";
            for (size_t i = 0; i < rule.tiles.size(); i++){
                tiles += i ? ", " : "";
                if (rule.tiles[i].weight == 1.0f){
                    tiles += trTileRefText(rule.tiles[i].tile);
                }else{
                    std::string entry;
                    TrObject alternative(entry);
                    alternative.raw("tile", trTileRefText(rule.tiles[i].tile));
                    alternative.raw("weight", trFloatText(rule.tiles[i].weight));
                    alternative.end();
                    tiles += entry;
                }
            }
            object.raw("tiles", tiles + "]");
        }
        if (!rule.stamps.empty()){
            std::string stamps = "[";
            for (size_t s = 0; s < rule.stamps.size(); s++){
                const TileRuleStamp& stamp = rule.stamps[s];
                std::string entry;
                TrObject alternative(entry);
                std::string rows = "[";
                // the JSON's rows are top first
                for (int row = stamp.height - 1; row >= 0; row--){
                    rows += row == stamp.height - 1 ? "[" : ", [";
                    for (int column = 0; column < stamp.width; column++){
                        const size_t index = (size_t)(row * stamp.width + column);
                        rows += (column ? ", " : "") + (index < stamp.tiles.size() ? trTileRefText(stamp.tiles[index]) : std::string("null"));
                    }
                    rows += "]";
                }
                alternative.raw("tiles", rows + "]");
                alternative.raw("anchor", trPairText(stamp.anchorX, stamp.anchorY));
                if (stamp.weight != 1.0f)
                    alternative.raw("weight", trFloatText(stamp.weight));
                alternative.end();
                stamps += (s ? ", " : "") + entry;
            }
            object.raw("stamps", stamps + "]");
        }
        if (rule.chance != 1.0f)
            object.raw("chance", trFloatText(rule.chance));
        if (!rule.every.isDefault()){
            std::string every;
            TrObject inner(every);
            inner.raw("x", std::to_string(rule.every.x));
            inner.raw("y", std::to_string(rule.every.y));
            if (rule.every.offsetX != 0)
                inner.raw("offset_x", std::to_string(rule.every.offsetX));
            if (rule.every.offsetY != 0)
                inner.raw("offset_y", std::to_string(rule.every.offsetY));
            inner.end();
            object.raw("every", every);
        }
        if (rule.checker != TileRuleChecker::None)
            object.raw("checker", trQuoted(tilerules::checkerName(rule.checker)));
        if (rule.offsetX != 0 || rule.offsetY != 0)
            object.raw("offset", trPairText(rule.offsetX, rule.offsetY));
        if (rule.hasJitter()){
            std::string jitter;
            TrObject inner(jitter);
            inner.raw("x", trPairText(rule.jitterMinX, rule.jitterMaxX));
            inner.raw("y", trPairText(rule.jitterMinY, rule.jitterMaxY));
            inner.end();
            object.raw("jitter", jitter);
        }
        if (rule.noise.enabled){
            std::string noise;
            TrObject inner(noise);
            inner.raw("scale", std::to_string(rule.noise.scale));
            inner.raw("octaves", std::to_string(rule.noise.octaves));
            inner.raw("seed", std::to_string(rule.noise.seed));
            inner.raw("coverage", trFloatText(rule.noise.coverage));
            inner.end();
            object.raw("noise", noise);
        }
        if (rule.alpha != 1.0f)
            object.raw("alpha", trFloatText(rule.alpha));
        if (rule.outside.mode != TileOutside::Mode::Inherit)
            object.raw("outside", trQuoted(tilerules::outsideText(data, rule.outside)));
        object.end();
        return text;
    }

    std::string trGroupHead(const TileRuleGroup& group){
        std::string text = "{\"name\": " + trQuoted(group.name);
        if (!group.enabled)
            text += ", \"enabled\": false";
        if (group.optional)
            text += ", \"optional\": true";
        if (!group.color.empty())
            text += ", \"color\": " + trQuoted(group.color);
        if (!group.templateRef.name.empty()){
            std::string ref;
            TrObject object(ref);
            object.raw("name", trQuoted(group.templateRef.name));
            object.raw("origin", trPairText(group.templateRef.originX, group.templateRef.originY));
            if (!group.templateRef.value.empty())
                object.raw("value", trQuoted(group.templateRef.value));
            if (!group.templateRef.outer.empty())
                object.raw("outer", trQuoted(group.templateRef.outer));
            object.end();
            text += ", \"template\": " + ref;
        }
        return text + ", \"rules\": [";
    }

    // ---- reading

    // nlohmann's DOM builder without exceptions, keeping where the text stopped being JSON
    class TrSaxParser : public nlohmann::detail::json_sax_dom_parser<TrJson>{
    public:
        explicit TrSaxParser(TrJson& root): json_sax_dom_parser<TrJson>(root, false){}

        template<class Exception>
        bool parse_error(std::size_t position, const std::string& lastToken, const Exception& ex){
            failed = true;
            errorPosition = position;
            message = ex.what();
            return json_sax_dom_parser<TrJson>::parse_error(position, lastToken, ex);
        }

        bool failed = false;
        std::size_t errorPosition = 0;
        std::string message;
    };

    class TrReader{
    public:
        explicit TrReader(std::vector<TilesetProblem>& list): problems(list){}

        // false, so that a caller can `return fail(...)`
        bool fail(const std::string& field, const std::string& message, const std::string& fix = std::string(), const char* kind = "parse"){
            problems.push_back(TilesetProblem{kind, field, message, fix});
            return false;
        }

        void warn(const std::string& kind, const std::string& field, const std::string& message, const std::string& fix){
            problems.push_back(TilesetProblem{kind, field, message, fix});
        }

        void unknownKeys(const TrJson& object, const std::string& path, std::initializer_list<const char*> known){
            for (auto it = object.begin(); it != object.end(); ++it){
                bool found = false;
                for (const char* name : known)
                    found = found || it.key() == name;
                if (!found)
                    warn("parse", field(path, it.key().c_str()), "unknown key, skipped", "remove the key");
            }
        }

        bool object(const TrJson& value, const std::string& path){
            return value.is_object() || fail(path, "expected an object");
        }

        bool integer(const TrJson& value, const std::string& path, int64_t minValue, int64_t maxValue, int64_t& out){
            if (!value.is_number_integer())
                return fail(path, "expected an integer");
            const bool isUnsigned = value.is_number_unsigned();
            if (isUnsigned && value.get<uint64_t>() > (uint64_t)maxValue)
                return fail(path, "the integer is out of range (at most " + std::to_string(maxValue) + ")");
            out = isUnsigned ? (int64_t)value.get<uint64_t>() : value.get<int64_t>();
            if (out < minValue || out > maxValue)
                return fail(path, "the integer " + std::to_string(out) + " is out of range (" + std::to_string(minValue) + " to " + std::to_string(maxValue) + ")");
            return true;
        }

        bool intField(const TrJson& parent, const char* key, const std::string& path, int64_t minValue, int64_t maxValue, int& out, bool required = false){
            auto it = parent.find(key);
            if (it == parent.end())
                return !required || fail(field(path, key), "missing required key");
            int64_t value = 0;
            if (!integer(*it, field(path, key), minValue, maxValue, value))
                return false;
            out = (int)value;
            return true;
        }

        bool floatField(const TrJson& parent, const char* key, const std::string& path, float& out){
            auto it = parent.find(key);
            if (it == parent.end())
                return true;
            if (!it->is_number() || !std::isfinite(it->get<double>()))
                return fail(field(path, key), "expected a number");
            out = (float)it->get<double>();
            return true;
        }

        bool boolField(const TrJson& parent, const char* key, const std::string& path, bool& out){
            auto it = parent.find(key);
            if (it == parent.end())
                return true;
            if (!it->is_boolean())
                return fail(field(path, key), "expected true or false");
            out = it->get<bool>();
            return true;
        }

        bool stringField(const TrJson& parent, const char* key, const std::string& path, std::string& out, bool required = false){
            auto it = parent.find(key);
            if (it == parent.end())
                return !required || fail(field(path, key), "missing required key");
            if (!it->is_string())
                return fail(field(path, key), "expected a string");
            out = it->get<std::string>();
            return true;
        }

        bool pair(const TrJson& value, const std::string& where, int64_t minValue, int64_t maxValue, int& a, int& b){
            if (!value.is_array() || value.size() != 2)
                return fail(where, "expected an array of two integers");
            int64_t first = 0, second = 0;
            if (!integer(value[0], where + "[0]", minValue, maxValue, first) || !integer(value[1], where + "[1]", minValue, maxValue, second))
                return false;
            a = (int)first;
            b = (int)second;
            return true;
        }

        bool assetRef(const TrJson& value, const std::string& where, AssetRef& out){
            if (value.is_null()){
                out.clear();
                return true;
            }
            if (value.is_string()){
                out.set(value.get<std::string>(), Guid());
                return true;
            }
            if (!object(value, where))
                return false;
            unknownKeys(value, where, {"path", "guid"});
            std::string assetPath, guidText;
            if (!stringField(value, "path", where, assetPath) || !stringField(value, "guid", where, guidText))
                return false;
            Guid guid;
            if (!guidText.empty()){
                guid = Guid::parse(guidText);
                if (guid.isNull())
                    return fail(where + ".guid", "\"" + guidText + "\" is not 32 hex digits");
            }
            out.set(assetPath, guid);
            return true;
        }

        static std::string field(const std::string& path, const char* key){
            return path.empty() ? std::string(key) : path + "." + key;
        }

    private:
        std::vector<TilesetProblem>& problems;
    };

    std::string trIndexed(const std::string& path, size_t index){
        return path + "[" + std::to_string(index) + "]";
    }

    bool trParseValue(TrReader& reader, const TrJson& j, const std::string& path, TileValueDef& value, bool& numbered){
        if (!reader.object(j, path))
            return false;
        reader.unknownKeys(j, path, {"value", "name", "color", "group", "collision", "nav_area"});
        numbered = j.contains("value");
        if (!reader.intField(j, "value", path, INT32_MIN, INT32_MAX, value.value) || !reader.stringField(j, "name", path, value.name, true) ||
            !reader.stringField(j, "color", path, value.color) || !reader.stringField(j, "group", path, value.group) ||
            !reader.intField(j, "nav_area", path, -1, 1 << 16, value.navArea))
            return false;
        auto collision = j.find("collision");
        if (collision == j.end())
            return true;
        const std::string where = TrReader::field(path, "collision");
        std::string kind, direction = "up";
        if (collision->is_string()){
            kind = collision->get<std::string>();
        }else if (collision->is_object()){
            reader.unknownKeys(*collision, where, {"kind", "direction"});
            if (!reader.stringField(*collision, "kind", where, kind, true) || !reader.stringField(*collision, "direction", where, direction))
                return false;
        }else{
            return reader.fail(where, "expected a collision kind or {kind, direction}");
        }
        bool found = false;
        for (TileValueCollision candidate : {TileValueCollision::None, TileValueCollision::Solid, TileValueCollision::OneWay, TileValueCollision::Sensor}){
            if (kind == tilerules::collisionName(candidate)){
                value.collision = candidate;
                found = true;
            }
        }
        if (!found)
            return reader.fail(where, "unknown collision \"" + kind + "\"", "use none, solid, one_way or sensor");
        found = false;
        for (TileOneWayDirection candidate : {TileOneWayDirection::Up, TileOneWayDirection::Down, TileOneWayDirection::Left, TileOneWayDirection::Right}){
            if (direction == trOneWayName(candidate)){
                value.oneWay = candidate;
                found = true;
            }
        }
        if (!found)
            return reader.fail(where + ".direction", "unknown one-way direction \"" + direction + "\"", "use up, down, left or right");
        return true;
    }

    std::string trValueNames(const TileRulesData& data){
        std::string names;
        for (const TileValueDef& value : data.values)
            names += (names.empty() ? "" : ", ") + value.name;
        return names.empty() ? std::string("(the table has none: add the value first)") : names;
    }

    bool trParseToken(TrReader& reader, const TileRulesData& data, const std::string& token, const std::string& where, TilePatternCell& cell){
        cell = TilePatternCell();
        if (token == "."){
            cell.kind = TilePatternKind::Ignore;
            return true;
        }
        if (token == "*"){
            cell.kind = TilePatternKind::Any;
            return true;
        }
        if (token == "_"){
            cell.kind = TilePatternKind::Empty;
            return true;
        }
        const bool negated = token[0] == '!';
        std::string_view rest = std::string_view(token).substr(negated ? 1 : 0);
        if (!rest.empty() && rest[0] == '#'){
            rest.remove_prefix(1);
            if (rest.empty())
                return reader.fail(where, "\"" + token + "\" names no group", "write #Group or !#Group", "invalid_pattern");
            cell.kind = negated ? TilePatternKind::NotGroup : TilePatternKind::Group;
            cell.group = std::string(rest);
            return true;
        }
        if (rest.empty())
            return reader.fail(where, "\"" + token + "\" names no value", "write Name or !Name", "invalid_pattern");
        const int value = data.findValueByName(rest);
        if (value == 0)
            return reader.fail(where, "the pattern names the value \"" + std::string(rest) + "\", which the table lacks", "use a value of the table: " + trValueNames(data),
                               "unknown_value");
        cell.kind = negated ? TilePatternKind::NotValue : TilePatternKind::Value;
        cell.value = value;
        return true;
    }

    bool trParsePattern(TrReader& reader, const TileRulesData& data, const TrJson& j, const std::string& where, TilePattern& pattern){
        if (!j.is_array() || j.empty())
            return reader.fail(where, "expected an array of rows (strings of space-separated tokens, the top row first)", "write [\". _ .\", \". Solid .\", \". . .\"]",
                               "invalid_pattern");
        std::vector<std::vector<std::string>> rows;
        for (size_t r = 0; r < j.size(); r++){
            if (!j[r].is_string())
                return reader.fail(trIndexed(where, r), "expected a row string", "write tokens separated by spaces", "invalid_pattern");
            std::vector<std::string> tokens;
            const std::string row = j[r].get<std::string>();
            size_t at = 0;
            while (at < row.size()){
                while (at < row.size() && (row[at] == ' ' || row[at] == '\t'))
                    at++;
                size_t end = at;
                while (end < row.size() && row[end] != ' ' && row[end] != '\t')
                    end++;
                if (end > at)
                    tokens.push_back(row.substr(at, end - at));
                at = end;
            }
            rows.push_back(std::move(tokens));
        }
        const size_t side = rows.size();
        if (side % 2 == 0 || side > (size_t)MAX_TILE_PATTERN_SIDE)
            return reader.fail(where, "the pattern has " + std::to_string(side) + " rows; a pattern is an odd square of side 1, 3, 5, 7 or 9",
                               "give an odd number of rows, at most 9, each with as many tokens", "invalid_pattern");
        pattern.side = (int)side;
        pattern.cells.assign(side * side, TilePatternCell());
        for (size_t r = 0; r < side; r++){
            if (rows[r].size() != side)
                return reader.fail(trIndexed(where, r), "the row has " + std::to_string(rows[r].size()) + " tokens; a pattern of " + std::to_string(side) + " rows needs " +
                                   std::to_string(side) + " in each", "make the pattern square", "invalid_pattern");
            for (size_t c = 0; c < side; c++){
                if (!trParseToken(reader, data, rows[r][c], trIndexed(where, r), pattern.cells[r * side + c]))
                    return false;
            }
        }
        pattern.trim();
        return true;
    }

    bool trParseTileRef(TrReader& reader, const TrJson& j, const std::string& where, TileRef& ref, bool allowNull){
        ref = TileRef();
        if (j.is_null() && allowNull)
            return true;
        if (j.is_string()){
            ref.name = j.get<std::string>();
            if (ref.name.empty())
                return reader.fail(where, "an empty tile name", "give a tile id or name");
            return true;
        }
        int64_t id = 0;
        if (!reader.integer(j, where, 0, MAX_TILE_ID, id))
            return false;
        ref.id = (int32_t)id;
        return true;
    }

    bool trParseOutside(TrReader& reader, const TileRulesData& data, const std::string& text, const std::string& where, TileOutside& out){
        if (text == "extend"){
            out = TileOutside{TileOutside::Mode::Extend, 0};
        }else if (text == "empty"){
            out = TileOutside{TileOutside::Mode::Empty, 0};
        }else if (text == "fail"){
            out = TileOutside{TileOutside::Mode::Fail, 0};
        }else{
            const int value = data.findValueByName(text);
            if (value == 0)
                return reader.fail(where, "\"" + text + "\" is not extend, empty, fail or a value of the table", "use extend, empty, fail or one of: " + trValueNames(data),
                                   "unknown_value");
            out = TileOutside{TileOutside::Mode::Value, value};
        }
        return true;
    }

    bool trParseRule(TrReader& reader, const TileRulesData& data, const TrJson& j, const std::string& path, TileRule& rule, bool& hasId, bool& hasSalt){
        if (!reader.object(j, path))
            return false;
        reader.unknownKeys(j, path, {"id", "salt", "name", "piece", "enabled", "pattern", "stop", "mirror", "rotate", "tiles", "stamps", "chance", "every", "checker",
                                     "offset", "jitter", "noise", "alpha", "outside"});
        hasId = j.contains("id");
        hasSalt = j.contains("salt");
        if (!reader.intField(j, "id", path, 0, INT32_MAX - 1, rule.id) || !reader.stringField(j, "name", path, rule.name) ||
            !reader.stringField(j, "piece", path, rule.piece) || !reader.boolField(j, "enabled", path, rule.enabled) || !reader.boolField(j, "stop", path, rule.stop) ||
            !reader.boolField(j, "rotate", path, rule.rotate) || !reader.floatField(j, "chance", path, rule.chance) || !reader.floatField(j, "alpha", path, rule.alpha))
            return false;
        if (auto salt = j.find("salt"); salt != j.end()){
            int64_t value = 0;
            if (!reader.integer(*salt, TrReader::field(path, "salt"), 0, UINT32_MAX, value))
                return false;
            rule.salt = (uint32_t)value;
        }
        auto pattern = j.find("pattern");
        if (pattern == j.end())
            return reader.fail(TrReader::field(path, "pattern"), "missing required key", "give the pattern rows, e.g. [\"Solid\"]", "invalid_pattern");
        if (!trParsePattern(reader, data, *pattern, TrReader::field(path, "pattern"), rule.pattern))
            return false;

        std::string mirror = "none", checker = "none", outside;
        if (!reader.stringField(j, "mirror", path, mirror) || !reader.stringField(j, "checker", path, checker) || !reader.stringField(j, "outside", path, outside))
            return false;
        bool found = false;
        for (TileRuleMirror candidate : {TileRuleMirror::None, TileRuleMirror::X, TileRuleMirror::Y, TileRuleMirror::XY}){
            if (mirror == tilerules::mirrorName(candidate)){
                rule.mirror = candidate;
                found = true;
            }
        }
        if (!found)
            return reader.fail(TrReader::field(path, "mirror"), "unknown mirror \"" + mirror + "\"", "use none, x, y or xy");
        found = false;
        for (TileRuleChecker candidate : {TileRuleChecker::None, TileRuleChecker::Rows, TileRuleChecker::Columns}){
            if (checker == tilerules::checkerName(candidate)){
                rule.checker = candidate;
                found = true;
            }
        }
        if (!found)
            return reader.fail(TrReader::field(path, "checker"), "unknown checker \"" + checker + "\"", "use none, rows or columns");
        if (j.contains("outside") && !trParseOutside(reader, data, outside, TrReader::field(path, "outside"), rule.outside))
            return false;

        if (auto tiles = j.find("tiles"); tiles != j.end()){
            const std::string where = TrReader::field(path, "tiles");
            if (!tiles->is_array())
                return reader.fail(where, "expected an array of tile ids, names or {tile, weight}");
            for (size_t i = 0; i < tiles->size(); i++){
                const TrJson& entry = (*tiles)[i];
                const std::string at = trIndexed(where, i);
                TileRuleTile tile;
                if (entry.is_object()){
                    reader.unknownKeys(entry, at, {"tile", "weight"});
                    auto ref = entry.find("tile");
                    if (ref == entry.end())
                        return reader.fail(TrReader::field(at, "tile"), "missing required key");
                    if (!trParseTileRef(reader, *ref, TrReader::field(at, "tile"), tile.tile, false) || !reader.floatField(entry, "weight", at, tile.weight))
                        return false;
                }else if (!trParseTileRef(reader, entry, at, tile.tile, false)){
                    return false;
                }
                rule.tiles.push_back(std::move(tile));
            }
        }
        if (auto stamps = j.find("stamps"); stamps != j.end()){
            const std::string where = TrReader::field(path, "stamps");
            if (!stamps->is_array())
                return reader.fail(where, "expected an array of {tiles, anchor}");
            for (size_t s = 0; s < stamps->size(); s++){
                const TrJson& entry = (*stamps)[s];
                const std::string at = trIndexed(where, s);
                if (!reader.object(entry, at))
                    return false;
                reader.unknownKeys(entry, at, {"tiles", "anchor", "weight"});
                TileRuleStamp stamp;
                auto rows = entry.find("tiles");
                const std::string rowsPath = TrReader::field(at, "tiles");
                if (rows == entry.end() || !rows->is_array() || rows->empty() || !(*rows)[0].is_array() || (*rows)[0].empty())
                    return reader.fail(rowsPath, "expected rows of tiles, the top row first", "write [[10, 11], [22, 23]]");
                stamp.height = (int)rows->size();
                stamp.width = (int)(*rows)[0].size();
                if (stamp.width > 64 || stamp.height > 64)
                    return reader.fail(rowsPath, "a stamp is at most 64 x 64 tiles", "split the stamp");
                stamp.tiles.assign((size_t)(stamp.width * stamp.height), TileRef());
                for (int r = 0; r < stamp.height; r++){
                    const TrJson& row = (*rows)[(size_t)r];
                    if (!row.is_array() || (int)row.size() != stamp.width)
                        return reader.fail(trIndexed(rowsPath, (size_t)r), "every row of a stamp has " + std::to_string(stamp.width) + " tiles", "make the rows equal");
                    // JSON row r (top first) is stored row height - 1 - r (bottom first)
                    const int stored = stamp.height - 1 - r;
                    for (int c = 0; c < stamp.width; c++){
                        if (!trParseTileRef(reader, row[(size_t)c], trIndexed(trIndexed(rowsPath, (size_t)r), (size_t)c), stamp.tiles[(size_t)(stored * stamp.width + c)], true))
                            return false;
                    }
                }
                if (auto anchor = entry.find("anchor"); anchor != entry.end() && !reader.pair(*anchor, TrReader::field(at, "anchor"), 0, 63, stamp.anchorX, stamp.anchorY))
                    return false;
                if (!reader.floatField(entry, "weight", at, stamp.weight))
                    return false;
                rule.stamps.push_back(std::move(stamp));
            }
        }
        if (auto every = j.find("every"); every != j.end()){
            const std::string where = TrReader::field(path, "every");
            if (!reader.object(*every, where))
                return false;
            reader.unknownKeys(*every, where, {"x", "y", "offset_x", "offset_y"});
            if (!reader.intField(*every, "x", where, 1, 1 << 16, rule.every.x) || !reader.intField(*every, "y", where, 1, 1 << 16, rule.every.y) ||
                !reader.intField(*every, "offset_x", where, -(1 << 24), 1 << 24, rule.every.offsetX) ||
                !reader.intField(*every, "offset_y", where, -(1 << 24), 1 << 24, rule.every.offsetY))
                return false;
        }
        if (auto offset = j.find("offset"); offset != j.end()){
            const std::string where = TrReader::field(path, "offset");
            if (offset->is_object()){
                reader.unknownKeys(*offset, where, {"x", "y"});
                if (!reader.intField(*offset, "x", where, INT16_MIN, INT16_MAX, rule.offsetX) || !reader.intField(*offset, "y", where, INT16_MIN, INT16_MAX, rule.offsetY))
                    return false;
            }else if (!reader.pair(*offset, where, INT16_MIN, INT16_MAX, rule.offsetX, rule.offsetY)){
                return false;
            }
        }
        if (auto jitter = j.find("jitter"); jitter != j.end()){
            const std::string where = TrReader::field(path, "jitter");
            if (!reader.object(*jitter, where))
                return false;
            reader.unknownKeys(*jitter, where, {"x", "y"});
            if (auto x = jitter->find("x"); x != jitter->end() && !reader.pair(*x, where + ".x", INT16_MIN, INT16_MAX, rule.jitterMinX, rule.jitterMaxX))
                return false;
            if (auto y = jitter->find("y"); y != jitter->end() && !reader.pair(*y, where + ".y", INT16_MIN, INT16_MAX, rule.jitterMinY, rule.jitterMaxY))
                return false;
        }
        if (auto noise = j.find("noise"); noise != j.end()){
            const std::string where = TrReader::field(path, "noise");
            if (!reader.object(*noise, where))
                return false;
            reader.unknownKeys(*noise, where, {"scale", "octaves", "seed", "coverage"});
            rule.noise.enabled = true;
            int64_t seed = 0;
            if (auto s = noise->find("seed"); s != noise->end()){
                if (!reader.integer(*s, where + ".seed", 0, UINT32_MAX, seed))
                    return false;
            }
            rule.noise.seed = (uint32_t)seed;
            if (!reader.intField(*noise, "scale", where, 1, 1 << 16, rule.noise.scale) || !reader.intField(*noise, "octaves", where, 1, 4, rule.noise.octaves) ||
                !reader.floatField(*noise, "coverage", where, rule.noise.coverage))
                return false;
        }
        return true;
    }

    bool trParseLayer(TrReader& reader, const TileRulesData& data, const TrJson& j, const std::string& path, TileRuleLayer& layer,
                      std::vector<std::pair<TileRule*, bool>>& unnumbered, std::vector<std::pair<int, int>>& numbering){
        if (!reader.object(j, path))
            return false;
        reader.unknownKeys(j, path, {"name", "tileset", "outside", "groups"});
        std::string outside = "extend";
        if (!reader.stringField(j, "name", path, layer.name, true) || !reader.stringField(j, "outside", path, outside))
            return false;
        if (auto tileset = j.find("tileset"); tileset != j.end() && !reader.assetRef(*tileset, TrReader::field(path, "tileset"), layer.tileset))
            return false;
        if (!trParseOutside(reader, data, outside, TrReader::field(path, "outside"), layer.outside))
            return false;
        auto groups = j.find("groups");
        if (groups == j.end())
            return true;
        const std::string groupsPath = TrReader::field(path, "groups");
        if (!groups->is_array())
            return reader.fail(groupsPath, "expected an array of groups");
        // reserve so that the rule pointers kept for numbering stay valid
        layer.groups.reserve(groups->size());
        for (size_t g = 0; g < groups->size(); g++){
            const TrJson& gj = (*groups)[g];
            const std::string gpath = trIndexed(groupsPath, g);
            if (!reader.object(gj, gpath))
                return false;
            reader.unknownKeys(gj, gpath, {"name", "enabled", "optional", "color", "template", "rules"});
            TileRuleGroup group;
            if (!reader.stringField(gj, "name", gpath, group.name, true) || !reader.boolField(gj, "enabled", gpath, group.enabled) ||
                !reader.boolField(gj, "optional", gpath, group.optional) || !reader.stringField(gj, "color", gpath, group.color))
                return false;
            if (auto ref = gj.find("template"); ref != gj.end()){
                const std::string where = TrReader::field(gpath, "template");
                if (!reader.object(*ref, where))
                    return false;
                reader.unknownKeys(*ref, where, {"name", "origin", "value", "outer"});
                if (!reader.stringField(*ref, "name", where, group.templateRef.name, true) || !reader.stringField(*ref, "value", where, group.templateRef.value) ||
                    !reader.stringField(*ref, "outer", where, group.templateRef.outer))
                    return false;
                if (auto origin = ref->find("origin"); origin != ref->end() &&
                    !reader.pair(*origin, where + ".origin", 0, 1 << 24, group.templateRef.originX, group.templateRef.originY))
                    return false;
            }
            layer.groups.push_back(std::move(group));
            auto rules = gj.find("rules");
            if (rules == gj.end())
                continue;
            const std::string rulesPath = TrReader::field(gpath, "rules");
            if (!rules->is_array())
                return reader.fail(rulesPath, "expected an array of rules");
            std::vector<TileRule>& list = layer.groups.back().rules;
            list.reserve(rules->size());
            for (size_t r = 0; r < rules->size(); r++){
                TileRule rule;
                bool hasId = false, hasSalt = false;
                if (!trParseRule(reader, data, (*rules)[r], trIndexed(rulesPath, r), rule, hasId, hasSalt))
                    return false;
                list.push_back(std::move(rule));
                if (hasId)
                    numbering.emplace_back(list.back().id, 0);
                else
                    unnumbered.emplace_back(&list.back(), hasSalt);
                if (hasId && !hasSalt)
                    unnumbered.emplace_back(&list.back(), false);
            }
        }
        return true;
    }

    bool trColorValid(const std::string& text){
        if ((text.size() != 7 && text.size() != 9) || text[0] != '#')
            return false;
        for (size_t i = 1; i < text.size(); i++){
            if (!std::isxdigit((unsigned char)text[i]))
                return false;
        }
        return true;
    }

    template<class F>
    void trForEachRef(const TileRule& rule, F&& f){
        for (size_t t = 0; t < rule.tiles.size(); t++)
            f(rule.tiles[t].tile, "tiles[" + std::to_string(t) + "]");
        for (size_t s = 0; s < rule.stamps.size(); s++){
            for (size_t i = 0; i < rule.stamps[s].tiles.size(); i++)
                f(rule.stamps[s].tiles[i], "stamps[" + std::to_string(s) + "].tiles");
        }
    }

    template<class F>
    void trForEachRefMutable(TileRule& rule, F&& f){
        for (TileRuleTile& tile : rule.tiles)
            f(tile.tile);
        for (TileRuleStamp& stamp : rule.stamps){
            for (TileRef& ref : stamp.tiles)
                f(ref);
        }
    }

}

// ==================================================================== TilePattern, TileRule

void TilePattern::trim(){
    while (side > 1){
        bool ignoreRing = true;
        for (int i = 0; i < side && ignoreRing; i++){
            ignoreRing = at(0, i).kind == TilePatternKind::Ignore && at(side - 1, i).kind == TilePatternKind::Ignore &&
                         at(i, 0).kind == TilePatternKind::Ignore && at(i, side - 1).kind == TilePatternKind::Ignore;
        }
        if (!ignoreRing)
            return;
        std::vector<TilePatternCell> inner;
        inner.reserve((size_t)((side - 2) * (side - 2)));
        for (int row = 1; row < side - 1; row++){
            for (int column = 1; column < side - 1; column++)
                inner.push_back(at(row, column));
        }
        cells = std::move(inner);
        side -= 2;
    }
}

bool TileRule::operator==(const TileRule& o) const{
    return id == o.id && salt == o.salt && name == o.name && piece == o.piece && enabled == o.enabled && pattern == o.pattern && tiles == o.tiles &&
           stamps == o.stamps && stop == o.stop && mirror == o.mirror && rotate == o.rotate && chance == o.chance && noise == o.noise && every == o.every &&
           checker == o.checker && offsetX == o.offsetX && offsetY == o.offsetY && jitterMinX == o.jitterMinX && jitterMaxX == o.jitterMaxX &&
           jitterMinY == o.jitterMinY && jitterMaxY == o.jitterMaxY && alpha == o.alpha && outside == o.outside;
}

// ==================================================================== TileRulesData

const TileValueDef* TileRulesData::findValue(int value) const{
    for (const TileValueDef& def : values){
        if (def.value == value)
            return &def;
    }
    return nullptr;
}

int TileRulesData::findValueByName(std::string_view wanted) const{
    for (const TileValueDef& def : values){
        if (def.name == wanted)
            return def.value;
    }
    return 0;
}

bool TileRulesData::hasGroup(std::string_view group) const{
    for (const TileValueDef& def : values){
        if (!def.group.empty() && def.group == group)
            return true;
    }
    return false;
}

int TileRulesData::findLayer(std::string_view wanted) const{
    for (size_t i = 0; i < layers.size(); i++){
        if (layers[i].name == wanted)
            return (int)i;
    }
    return -1;
}

int TileRulesData::findGroup(int layer, std::string_view wanted) const{
    if (layer < 0 || (size_t)layer >= layers.size())
        return -1;
    const std::vector<TileRuleGroup>& groups = layers[(size_t)layer].groups;
    for (size_t i = 0; i < groups.size(); i++){
        if (groups[i].name == wanted)
            return (int)i;
    }
    return -1;
}

const TileRule* TileRulesData::findRule(int id, int* layer, int* group, int* index) const{
    for (size_t l = 0; l < layers.size(); l++){
        for (size_t g = 0; g < layers[l].groups.size(); g++){
            const std::vector<TileRule>& rules = layers[l].groups[g].rules;
            for (size_t r = 0; r < rules.size(); r++){
                if (rules[r].id != id)
                    continue;
                if (layer) *layer = (int)l;
                if (group) *group = (int)g;
                if (index) *index = (int)r;
                return &rules[r];
            }
        }
    }
    return nullptr;
}

TileRule* TileRulesData::findRule(int id, int* layer, int* group, int* index){
    return const_cast<TileRule*>(static_cast<const TileRulesData*>(this)->findRule(id, layer, group, index));
}

int TileRulesData::maxPatternSide(int layer, std::span<const std::string> enabledGroups, bool allOptional) const{
    if (layer < 0 || (size_t)layer >= layers.size())
        return 0;
    int side = 0;
    for (const TileRuleGroup& group : layers[(size_t)layer].groups){
        if (!group.enabled)
            continue;
        if (group.optional && !allOptional && std::find(enabledGroups.begin(), enabledGroups.end(), group.name) == enabledGroups.end())
            continue;
        for (const TileRule& rule : group.rules){
            if (rule.enabled)
                side = std::max(side, rule.pattern.side);
        }
    }
    return side;
}

TileValueDef* TileRulesData::addValue(const std::string& valueName){
    int number = std::max(nextValue, MIN_TILE_VALUE);
    for (const TileValueDef& def : values)
        number = std::max(number, def.value + 1);
    if (number > MAX_TILE_VALUE)
        return nullptr;
    TileValueDef def;
    def.value = number;
    def.name = valueName;
    values.push_back(std::move(def));
    nextValue = number + 1;
    return &values.back();
}

TileRule* TileRulesData::addRule(int layer, int group, uint32_t salt){
    if (layer < 0 || (size_t)layer >= layers.size() || group < 0 || (size_t)group >= layers[(size_t)layer].groups.size())
        return nullptr;
    TileRule rule;
    rule.id = nextId++;
    rule.salt = salt;
    std::vector<TileRule>& rules = layers[(size_t)layer].groups[(size_t)group].rules;
    rules.push_back(std::move(rule));
    return &rules.back();
}

TileRule* TileRulesData::duplicateRule(int id, uint32_t salt){
    int layer = 0, group = 0, index = 0;
    const TileRule* source = findRule(id, &layer, &group, &index);
    if (!source)
        return nullptr;
    TileRule copy = *source;
    copy.id = nextId++;
    copy.salt = salt;
    std::vector<TileRule>& rules = layers[(size_t)layer].groups[(size_t)group].rules;
    auto it = rules.insert(rules.begin() + index + 1, std::move(copy));
    return &*it;
}

bool TileRulesData::removeValue(int value){
    auto it = std::find_if(values.begin(), values.end(), [&](const TileValueDef& def){ return def.value == value; });
    if (it == values.end())
        return false;
    nextValue = std::max(nextValue, value + 1);
    values.erase(it);
    return true;
}

bool TileRulesData::removeRule(int id){
    int layer = 0, group = 0, index = 0;
    if (!findRule(id, &layer, &group, &index))
        return false;
    nextId = std::max(nextId, id + 1);
    std::vector<TileRule>& rules = layers[(size_t)layer].groups[(size_t)group].rules;
    rules.erase(rules.begin() + index);
    return true;
}

bool TileRulesData::operator==(const TileRulesData& o) const{
    return version == o.version && name == o.name && nextValue == o.nextValue && nextId == o.nextId && values == o.values && layers == o.layers;
}

// ==================================================================== names and tokens

const char* tilerules::collisionName(TileValueCollision collision){
    switch (collision){
        case TileValueCollision::None: return "none";
        case TileValueCollision::Solid: return "solid";
        case TileValueCollision::OneWay: return "one_way";
        case TileValueCollision::Sensor: return "sensor";
    }
    return "none";
}

const char* tilerules::mirrorName(TileRuleMirror mirror){
    switch (mirror){
        case TileRuleMirror::None: return "none";
        case TileRuleMirror::X: return "x";
        case TileRuleMirror::Y: return "y";
        case TileRuleMirror::XY: return "xy";
    }
    return "none";
}

const char* tilerules::checkerName(TileRuleChecker checker){
    switch (checker){
        case TileRuleChecker::None: return "none";
        case TileRuleChecker::Rows: return "rows";
        case TileRuleChecker::Columns: return "columns";
    }
    return "none";
}

std::string tilerules::patternToken(const TileRulesData& data, const TilePatternCell& cell){
    const auto valueName = [&](int value){
        const TileValueDef* def = data.findValue(value);
        // a value deleted under the pattern still writes something validate() names
        return def ? def->name : "?" + std::to_string(value);
    };
    switch (cell.kind){
        case TilePatternKind::Ignore: return ".";
        case TilePatternKind::Value: return valueName(cell.value);
        case TilePatternKind::NotValue: return "!" + valueName(cell.value);
        case TilePatternKind::Group: return "#" + cell.group;
        case TilePatternKind::NotGroup: return "!#" + cell.group;
        case TilePatternKind::Any: return "*";
        case TilePatternKind::Empty: return "_";
    }
    return ".";
}

std::string tilerules::outsideText(const TileRulesData& data, const TileOutside& outside){
    switch (outside.mode){
        case TileOutside::Mode::Inherit: return "";
        case TileOutside::Mode::Extend: return "extend";
        case TileOutside::Mode::Empty: return "empty";
        case TileOutside::Mode::Fail: return "fail";
        case TileOutside::Mode::Value:{
            const TileValueDef* def = data.findValue(outside.value);
            return def ? def->name : "?" + std::to_string(outside.value);
        }
    }
    return "";
}

bool tilerules::isIdentifier(std::string_view name){
    if (name.empty() || name == "extend" || name == "empty" || name == "fail")
        return false;
    if (!(std::isalpha((unsigned char)name[0]) || name[0] == '_'))
        return false;
    for (char c : name){
        if (!(std::isalnum((unsigned char)c) || c == '_'))
            return false;
    }
    return true;
}

// ==================================================================== parse

bool tilerules::parse(std::string_view text, TileRulesData& out, std::vector<TilesetProblem>& problems){
    TrReader reader(problems);
    TrJson root;
    TrSaxParser sax(root);
    TrJson::sax_parse(text.begin(), text.end(), &sax);
    if (sax.failed){
        const size_t end = std::min(sax.errorPosition > 0 ? sax.errorPosition - 1 : 0, text.size());
        const int64_t line = 1 + std::count(text.begin(), text.begin() + (std::ptrdiff_t)end, '\n');
        return reader.fail("line " + std::to_string(line), "not valid JSON: " + sax.message, "fix the JSON syntax");
    }
    if (!reader.object(root, ""))
        return false;
    reader.unknownKeys(root, "", {"version", "name", "next_value", "next_id", "values", "layers"});

    TileRulesData data;
    int version = 0;
    if (!reader.intField(root, "version", "", 0, INT32_MAX, version, true))
        return false;
    if (version != 1)
        return reader.fail("version", "unsupported version " + std::to_string(version), "this engine reads version 1");
    data.version = version;
    if (!reader.stringField(root, "name", "", data.name) || !reader.intField(root, "next_value", "", 0, MAX_TILE_VALUE + 1, data.nextValue) ||
        !reader.intField(root, "next_id", "", 0, INT32_MAX, data.nextId))
        return false;

    // the values first: patterns and `outside` name them
    std::vector<size_t> unnumberedValues;
    if (auto values = root.find("values"); values != root.end()){
        if (!values->is_array())
            return reader.fail("values", "expected an array");
        for (size_t i = 0; i < values->size(); i++){
            TileValueDef value;
            bool numbered = false;
            if (!trParseValue(reader, (*values)[i], trIndexed("values", i), value, numbered))
                return false;
            if (!numbered)
                unnumberedValues.push_back(data.values.size());
            data.values.push_back(std::move(value));
        }
    }
    int maxValue = 0;
    for (size_t i = 0; i < data.values.size(); i++){
        if (std::find(unnumberedValues.begin(), unnumberedValues.end(), i) == unnumberedValues.end())
            maxValue = std::max(maxValue, data.values[i].value);
    }
    // a hand-edited file may hold a value at or above next_value: it must still never be reissued
    if (data.nextValue <= maxValue){
        if (root.contains("next_value"))
            reader.warn("parse", "next_value", "at or below the largest value, raised to " + std::to_string(maxValue + 1), "set next_value above every value");
        data.nextValue = maxValue + 1;
    }
    data.nextValue = std::max(data.nextValue, MIN_TILE_VALUE);
    for (size_t index : unnumberedValues)
        data.values[index].value = data.nextValue++;

    std::vector<std::pair<TileRule*, bool>> unnumbered;
    std::vector<std::pair<int, int>> numbering;
    if (auto layers = root.find("layers"); layers != root.end()){
        if (!layers->is_array())
            return reader.fail("layers", "expected an array");
        // reserve so that the rule pointers kept for numbering stay valid
        data.layers.reserve(layers->size());
        for (size_t i = 0; i < layers->size(); i++){
            data.layers.emplace_back();
            if (!trParseLayer(reader, data, (*layers)[i], trIndexed("layers", i), data.layers.back(), unnumbered, numbering))
                return false;
        }
    }
    int maxId = -1;
    for (const auto& [id, unused] : numbering)
        maxId = std::max(maxId, id);
    if (data.nextId <= maxId){
        if (root.contains("next_id"))
            reader.warn("parse", "next_id", "at or below the largest rule id, raised to " + std::to_string(maxId + 1), "set next_id above every rule id");
        data.nextId = maxId + 1;
    }
    for (auto& [rule, hasSalt] : unnumbered){
        if (rule->id < 0)
            rule->id = data.nextId++;
        if (!hasSalt){
            rule->salt = derivedSalt(rule->id);
            reader.warn("parse", "rule " + std::to_string(rule->id) + ".salt", "missing; derived from the id once (it is written on the next save and kept from then on)",
                        "give each rule its own salt");
        }
    }
    out = std::move(data);
    return true;
}

// ==================================================================== write

std::string tilerules::write(const TileRulesData& data){
    std::string out = "{\n";
    out += "  \"version\": " + std::to_string(data.version) + ",\n";
    out += "  \"name\": " + trQuoted(data.name) + ",\n";
    out += "  \"next_value\": " + std::to_string(data.nextValue) + ",\n";
    out += "  \"next_id\": " + std::to_string(data.nextId) + ",\n";
    out += "  \"values\": [";
    if (!data.values.empty()){
        out += "\n";
        for (size_t i = 0; i < data.values.size(); i++)
            out += "    " + trValueText(data.values[i]) + (i + 1 < data.values.size() ? ",\n" : "\n");
        out += "  ";
    }
    out += "],\n";
    out += "  \"layers\": [";
    if (!data.layers.empty()){
        out += "\n";
        for (size_t l = 0; l < data.layers.size(); l++){
            const TileRuleLayer& layer = data.layers[l];
            out += "    {\"name\": " + trQuoted(layer.name);
            if (layer.tileset.isSet())
                out += ", \"tileset\": " + trAssetRefText(layer.tileset);
            const std::string outside = outsideText(data, layer.outside);
            out += ", \"outside\": " + trQuoted(outside.empty() ? std::string("extend") : outside);
            out += ", \"groups\": [";
            if (!layer.groups.empty()){
                out += "\n";
                for (size_t g = 0; g < layer.groups.size(); g++){
                    const TileRuleGroup& group = layer.groups[g];
                    out += "      " + trGroupHead(group);
                    if (!group.rules.empty()){
                        out += "\n";
                        for (size_t r = 0; r < group.rules.size(); r++)
                            out += "        " + trRuleText(data, group.rules[r]) + (r + 1 < group.rules.size() ? ",\n" : "\n");
                        out += "      ";
                    }
                    out += g + 1 < layer.groups.size() ? "]},\n" : "]}\n";
                }
                out += "    ";
            }
            out += l + 1 < data.layers.size() ? "]},\n" : "]}\n";
        }
        out += "  ";
    }
    out += "]\n";
    out += "}\n";
    return out;
}

// ==================================================================== validate

void tilerules::validate(const TileRulesData& data, std::vector<TilesetProblem>& problems, const std::vector<const TilesetData*>* tilesets){
    const auto add = [&](const char* kind, const std::string& field, const std::string& message, const std::string& fix){
        problems.push_back(TilesetProblem{kind, field, message, fix});
    };

    // ---- the value table
    std::set<int> numbers;
    std::set<std::string> names;
    int maxValue = 0;
    for (size_t i = 0; i < data.values.size(); i++){
        const TileValueDef& value = data.values[i];
        const std::string path = trIndexed("values", i);
        maxValue = std::max(maxValue, value.value);
        if (value.value < MIN_TILE_VALUE || value.value > MAX_TILE_VALUE)
            add("invalid_value", path + ".value", "the value " + std::to_string(value.value) + " is outside 1 to 254", "use a number from 1 to 254 (0 is the empty cell)");
        else if (!numbers.insert(value.value).second)
            add("duplicate_value", path + ".value", "the value " + std::to_string(value.value) + " is used twice", "give each value its own number (next_value is free)");
        if (!isIdentifier(value.name))
            add("invalid_name", path + ".name", "\"" + value.name + "\" is not an identifier (letters, digits and _, not starting with a digit; not extend, empty or fail)",
                "rename it, e.g. Solid or Water_Deep");
        else if (!names.insert(value.name).second)
            add("duplicate_name", path + ".name", "the value name \"" + value.name + "\" is used twice", "give each value its own name");
        if (!value.group.empty() && !isIdentifier(value.group))
            add("invalid_name", path + ".group", "the group \"" + value.group + "\" is not an identifier", "rename it, e.g. Ground");
        if (!trColorValid(value.color))
            add("invalid_value", path + ".color", "\"" + value.color + "\" is not a colour", "write #rrggbb");
        if (value.navArea < -1)
            add("invalid_value", path + ".nav_area", "nav_area " + std::to_string(value.navArea) + " is below -1", "use -1 (none) or an area index");
    }
    if (data.nextValue <= maxValue)
        add("invalid_next_value", "next_value", "next_value " + std::to_string(data.nextValue) + " is not above the largest value " + std::to_string(maxValue),
            "set next_value above every value: numbers are never reused");

    const auto checkOutside = [&](const TileOutside& outside, const std::string& path){
        if (outside.mode == TileOutside::Mode::Value && !data.findValue(outside.value))
            add("unknown_value", path, "outside names the value " + std::to_string(outside.value) + ", which the table lacks", "use extend, empty, fail or a value of the table");
    };

    // ---- rule layers
    std::set<std::string> layerNames;
    std::set<int> ids;
    int maxId = -1;
    for (size_t l = 0; l < data.layers.size(); l++){
        const TileRuleLayer& layer = data.layers[l];
        const std::string lpath = trIndexed("layers", l);
        const TilesetData* tileset = tilesets && l < tilesets->size() ? (*tilesets)[l] : nullptr;
        if (layer.name.empty())
            add("invalid_name", lpath + ".name", "a rule layer has no name", "name it (Rule layers select it by name)");
        else if (!layerNames.insert(layer.name).second)
            add("duplicate_name", lpath + ".name", "the rule layer name \"" + layer.name + "\" is used twice", "give each rule layer its own name");
        if (layer.outside.mode == TileOutside::Mode::Inherit)
            add("invalid_value", lpath + ".outside", "a rule layer's outside cannot inherit", "use extend, empty, fail or a value");
        checkOutside(layer.outside, lpath + ".outside");
        std::set<std::string> groupNames;
        for (size_t g = 0; g < layer.groups.size(); g++){
            const TileRuleGroup& group = layer.groups[g];
            const std::string gpath = trIndexed(lpath + ".groups", g);
            if (group.name.empty())
                add("invalid_name", gpath + ".name", "a group has no name", "name it (Rule layers enable optional groups by name)");
            else if (!groupNames.insert(group.name).second)
                add("duplicate_name", gpath + ".name", "the group name \"" + group.name + "\" is used twice in \"" + layer.name + "\"", "give each group of a rule layer its own name");
            if (!group.color.empty() && !trColorValid(group.color))
                add("invalid_value", gpath + ".color", "\"" + group.color + "\" is not a colour", "write #rrggbb");
            for (size_t r = 0; r < group.rules.size(); r++){
                const TileRule& rule = group.rules[r];
                const std::string rpath = trIndexed(gpath + ".rules", r);
                maxId = std::max(maxId, rule.id);
                if (rule.id < 0)
                    add("invalid_value", rpath + ".id", "rule id " + std::to_string(rule.id) + " is negative", "give the rule an id from next_id");
                else if (!ids.insert(rule.id).second)
                    add("duplicate_id", rpath + ".id", "rule id " + std::to_string(rule.id) + " is used twice", "give the copy a new id (next_id) and a new salt");
                const TilePattern& pattern = rule.pattern;
                if (pattern.side < 1 || pattern.side > MAX_TILE_PATTERN_SIDE || pattern.side % 2 == 0 || pattern.cells.size() != (size_t)(pattern.side * pattern.side)){
                    add("invalid_pattern", rpath + ".pattern", "the pattern is not an odd square of side 1, 3, 5, 7 or 9", "give an odd number of rows, at most 9, each with as many tokens");
                }else{
                    for (size_t c = 0; c < pattern.cells.size(); c++){
                        const TilePatternCell& cell = pattern.cells[c];
                        const std::string cpath = rpath + ".pattern[" + std::to_string(c / (size_t)pattern.side) + "]";
                        if ((cell.kind == TilePatternKind::Value || cell.kind == TilePatternKind::NotValue) && !data.findValue(cell.value))
                            add("unknown_value", cpath, "the pattern names the value " + std::to_string(cell.value) + ", which the table lacks", "use a value of the table: " + trValueNames(data));
                        if ((cell.kind == TilePatternKind::Group || cell.kind == TilePatternKind::NotGroup) && !data.hasGroup(cell.group))
                            add("unknown_group", cpath, "the pattern names the group \"" + cell.group + "\", which no value belongs to", "set the group on a value, or use a value");
                    }
                }
                bool anyTile = false;
                trForEachRef(rule, [&](const TileRef& ref, const std::string&){ anyTile = anyTile || ref.isSet(); });
                if (!anyTile)
                    add("no_tiles", rpath, "the rule has no tiles", "give tiles (ids or names) or stamps");
                if (!rule.tiles.empty() && !rule.stamps.empty())
                    add("invalid_value", rpath + ".stamps", "the rule has both tiles and stamps", "keep one of them");
                for (size_t t = 0; t < rule.tiles.size(); t++){
                    if (!rule.tiles[t].tile.isSet())
                        add("no_tiles", rpath + ".tiles[" + std::to_string(t) + "]", "an alternative names no tile", "give a tile id or name");
                    if (!(rule.tiles[t].weight > 0.0f) || !std::isfinite(rule.tiles[t].weight))
                        add("invalid_value", rpath + ".tiles[" + std::to_string(t) + "].weight", "a weight must be above 0", "use a positive weight (default 1)");
                }
                for (size_t s = 0; s < rule.stamps.size(); s++){
                    const TileRuleStamp& stamp = rule.stamps[s];
                    const std::string spath = rpath + ".stamps[" + std::to_string(s) + "]";
                    if (stamp.width < 1 || stamp.height < 1 || stamp.tiles.size() != (size_t)(stamp.width * stamp.height))
                        add("invalid_value", spath + ".tiles", "the stamp's rows are not a rectangle", "give rows of equal length");
                    if (stamp.anchorX < 0 || stamp.anchorX >= stamp.width || stamp.anchorY < 0 || stamp.anchorY >= stamp.height)
                        add("invalid_value", spath + ".anchor", "the anchor lies outside the stamp", "give [column, row] inside it, row 0 the bottom");
                    if (!(stamp.weight > 0.0f) || !std::isfinite(stamp.weight))
                        add("invalid_value", spath + ".weight", "a weight must be above 0", "use a positive weight (default 1)");
                }
                if (!(rule.chance >= 0.0f && rule.chance <= 1.0f))
                    add("invalid_value", rpath + ".chance", "chance " + trFloatText(rule.chance) + " is outside 0 to 1", "use a chance from 0 to 1");
                if (!(rule.alpha >= 0.0f && rule.alpha <= 1.0f))
                    add("invalid_value", rpath + ".alpha", "alpha " + trFloatText(rule.alpha) + " is outside 0 to 1", "use an alpha from 0 to 1");
                if (rule.noise.enabled){
                    if (rule.noise.octaves < 1 || rule.noise.octaves > 4)
                        add("invalid_value", rpath + ".noise.octaves", "octaves must be 1 to 4", "use 1 to 4 octaves");
                    if (rule.noise.scale < 1)
                        add("invalid_value", rpath + ".noise.scale", "scale must be at least 1 cell", "use a scale of 1 or more");
                    if (!(rule.noise.coverage >= 0.0f && rule.noise.coverage <= 1.0f))
                        add("invalid_value", rpath + ".noise.coverage", "coverage must be 0 to 1", "use a coverage from 0 to 1");
                }
                if (rule.every.x < 1 || rule.every.y < 1)
                    add("invalid_value", rpath + ".every", "every.x and every.y must be at least 1", "use 1 or more");
                if (rule.jitterMinX > rule.jitterMaxX || rule.jitterMinY > rule.jitterMaxY)
                    add("invalid_value", rpath + ".jitter", "a jitter range runs from its lower to its upper bound", "write [low, high] with low <= high");
                checkOutside(rule.outside, rpath + ".outside");

                // tiles: names never resolved, and with the layer's tileset every id and name
                trForEachRef(rule, [&](const TileRef& ref, const std::string& where){
                    if (!ref.isSet())
                        return;
                    if (tileset){
                        const bool found = ref.id >= 0 ? tileset->findTile(ref.id) != nullptr : tileset->findTileByName(ref.name) != NO_TILE;
                        if (!found)
                            add("missing_tile", rpath + "." + where, "tile " + (ref.id >= 0 ? std::to_string(ref.id) : "\"" + ref.name + "\"") + " is not in the rule layer's tileset",
                                "use a tile of " + (layer.tileset.path.empty() ? std::string("the tileset") : layer.tileset.path));
                    }else if (ref.id < 0){
                        add("missing_tile", rpath + "." + where, "the tile \"" + ref.name + "\" was never resolved to an id", "name a tile of the rule layer's tileset");
                    }
                });
            }
        }
    }
    if (data.nextId <= maxId)
        add("invalid_next_id", "next_id", "next_id " + std::to_string(data.nextId) + " is not above the largest rule id " + std::to_string(maxId),
            "set next_id above every rule id: ids are never reused");
}

// ==================================================================== tile names

size_t tilerules::resolveTileNames(TileRulesData& data, int layer, const TilesetData& tileset, std::vector<TilesetProblem>& problems){
    if (layer < 0 || (size_t)layer >= data.layers.size())
        return 0;
    size_t resolved = 0;
    TileRuleLayer& target = data.layers[(size_t)layer];
    for (TileRuleGroup& group : target.groups){
        for (TileRule& rule : group.rules){
            trForEachRefMutable(rule, [&](TileRef& ref){
                if (ref.id >= 0 || ref.name.empty())
                    return;
                const int32_t id = tileset.findTileByName(ref.name);
                if (id == NO_TILE){
                    problems.push_back(TilesetProblem{"missing_tile", target.name + "/" + group.name + "/rule " + std::to_string(rule.id),
                                                      "the tile \"" + ref.name + "\" is not in the tileset " + target.tileset.path, "name a tile of the tileset, or give its id"});
                    return;
                }
                ref.id = id;
                ref.name.clear();
                resolved++;
            });
        }
    }
    return resolved;
}

bool tilerules::hasTileNames(const TileRulesData& data, int layer){
    if (layer < 0 || (size_t)layer >= data.layers.size())
        return false;
    for (const TileRuleGroup& group : data.layers[(size_t)layer].groups){
        for (const TileRule& rule : group.rules){
            bool named = false;
            trForEachRef(rule, [&](const TileRef& ref, const std::string&){ named = named || (ref.id < 0 && !ref.name.empty()); });
            if (named)
                return true;
        }
    }
    return false;
}

// ==================================================================== salts and files

uint32_t tilerules::randomSalt(){
    static std::random_device device;
    return device();
}

uint32_t tilerules::derivedSalt(int id){
    return tileset::cellHash(0x74696c65u, (uint32_t)id, 0x5a17, 0);
}

bool tilerules::saveFile(const std::filesystem::path& path, const TileRulesData& data, std::string& error){
    const std::string bytes = write(data);
    const io::WriteResult written = io::writeFileAtomic(path, std::string_view(bytes));
    if (!written.ok()){
        error = written.message;
        return false;
    }
    return true;
}
