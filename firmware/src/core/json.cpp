#include "json.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace core {

static const Json kNull;
static const std::string kEmpty;
static const std::vector<Json> kNoItems;
static const std::map<std::string, Json> kNoMembers;

long long Json::toInt(long long def) const
{
    if (type_ != Type::Number || !std::isfinite(n_) || std::fabs(n_) > 9.2e18) return def;
    return (long long)std::llround(n_);
}
const std::string &Json::toString() const { return type_ == Type::String ? s_ : kEmpty; }
const std::vector<Json> &Json::items() const { return type_ == Type::Array ? arr_ : kNoItems; }
const std::map<std::string, Json> &Json::members() const { return type_ == Type::Object ? obj_ : kNoMembers; }
const Json &Json::operator[](const std::string &k) const
{
    if (type_ != Type::Object) return kNull;
    const auto it = obj_.find(k);
    return it == obj_.end() ? kNull : it->second;
}
const Json &Json::operator[](size_t i) const { return type_ == Type::Array && i < arr_.size() ? arr_[i] : kNull; }

Json &Json::set(const std::string &k, Json v)
{
    if (type_ != Type::Object) { *this = object(); }
    obj_[k] = std::move(v);
    return *this;
}

Json &Json::push(Json v)
{
    if (type_ != Type::Array) { *this = array(); }
    arr_.push_back(std::move(v));
    return *this;
}

struct JsonParser {
    const char *p, *end;
    std::string err;
    int depth = 0;

    void ws() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p; }
    bool fail(const char *m) { if (err.empty()) err = m; return false; }

    static void utf8(std::string &o, unsigned cp)
    {
        if (cp < 0x80) o += char(cp);
        else if (cp < 0x800) { o += char(0xC0 | (cp >> 6)); o += char(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { o += char(0xE0 | (cp >> 12)); o += char(0x80 | ((cp >> 6) & 0x3F)); o += char(0x80 | (cp & 0x3F)); }
        else { o += char(0xF0 | (cp >> 18)); o += char(0x80 | ((cp >> 12) & 0x3F)); o += char(0x80 | ((cp >> 6) & 0x3F)); o += char(0x80 | (cp & 0x3F)); }
    }

    bool hex4(unsigned &v)
    {
        if (end - p < 4) return fail("incomplete \\u");
        v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = *p++;
            v <<= 4;
            if (c >= '0' && c <= '9') v |= unsigned(c - '0');
            else if (c >= 'a' && c <= 'f') v |= unsigned(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= unsigned(c - 'A' + 10);
            else return fail("invalid \\u");
        }
        return true;
    }

    bool str(std::string &o)
    {
        ++p; // "
        while (p < end) {
            const unsigned char c = static_cast<unsigned char>(*p++);
            if (c == '"') return true;
            if (c < 0x20) return fail("control character in a string");
            if (c != '\\') { o += char(c); continue; }
            if (p >= end) break;
            const char e = *p++;
            switch (e) {
            case '"': o += '"'; break;
            case '\\': o += '\\'; break;
            case '/': o += '/'; break;
            case 'b': o += '\b'; break;
            case 'f': o += '\f'; break;
            case 'n': o += '\n'; break;
            case 'r': o += '\r'; break;
            case 't': o += '\t'; break;
            case 'u': {
                unsigned cp;
                if (!hex4(cp)) return false;
                if (cp >= 0xD800 && cp < 0xDC00 && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                    const char *save = p;
                    p += 2;
                    unsigned lo;
                    if (hex4(lo) && lo >= 0xDC00 && lo < 0xE000) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    else { p = save; cp = 0xFFFD; err.clear(); }
                } else if (cp >= 0xD800 && cp < 0xE000) {
                    cp = 0xFFFD;
                }
                utf8(o, cp);
                break;
            }
            default: return fail("invalid escape");
            }
        }
        return fail("unterminated string");
    }

    bool value(Json &v)
    {
        ws();
        if (p >= end) return fail("unexpected end");
        if (++depth > 64) return fail("nested too deeply");
        bool ok = true;
        const char c = *p;
        if (c == '{') {
            v = Json::object();
            ++p;
            ws();
            if (p < end && *p == '}') ++p;
            else {
                for (;;) {
                    ws();
                    if (p >= end || *p != '"') { ok = fail("key expected"); break; }
                    std::string k;
                    if (!str(k)) { ok = false; break; }
                    ws();
                    if (p >= end || *p != ':') { ok = fail("\":\" expected"); break; }
                    ++p;
                    Json x;
                    if (!value(x)) { ok = false; break; }
                    v.obj_[k] = std::move(x);
                    ws();
                    if (p < end && *p == ',') { ++p; continue; }
                    if (p < end && *p == '}') { ++p; break; }
                    ok = fail("\",\" or \"}\" expected");
                    break;
                }
            }
        } else if (c == '[') {
            v = Json::array();
            ++p;
            ws();
            if (p < end && *p == ']') ++p;
            else {
                for (;;) {
                    Json x;
                    if (!value(x)) { ok = false; break; }
                    v.arr_.push_back(std::move(x));
                    ws();
                    if (p < end && *p == ',') { ++p; continue; }
                    if (p < end && *p == ']') { ++p; break; }
                    ok = fail("\",\" or \"]\" expected");
                    break;
                }
            }
        } else if (c == '"') {
            std::string s;
            ok = str(s);
            v = Json(std::move(s));
        } else if (end - p >= 4 && !std::strncmp(p, "true", 4)) { p += 4; v = Json(true); }
        else if (end - p >= 5 && !std::strncmp(p, "false", 5)) { p += 5; v = Json(false); }
        else if (end - p >= 4 && !std::strncmp(p, "null", 4)) { p += 4; v = Json(); }
        else if (c == '-' || (c >= '0' && c <= '9')) {
            const char *s = p;
            if (*p == '-') ++p;
            if (p < end && *p == '0') ++p;
            else if (p < end && *p >= '1' && *p <= '9') while (p < end && *p >= '0' && *p <= '9') ++p;
            else ok = fail("invalid number");
            if (ok && p < end && *p == '.') {
                ++p;
                if (p >= end || *p < '0' || *p > '9') ok = fail("invalid number");
                while (p < end && *p >= '0' && *p <= '9') ++p;
            }
            if (ok && p < end && (*p == 'e' || *p == 'E')) {
                ++p;
                if (p < end && (*p == '+' || *p == '-')) ++p;
                if (p >= end || *p < '0' || *p > '9') ok = fail("invalid number");
                while (p < end && *p >= '0' && *p <= '9') ++p;
            }
            if (ok) v = Json(std::strtod(std::string(s, p).c_str(), nullptr));
        } else {
            ok = fail("invalid value");
        }
        --depth;
        return ok;
    }
};

bool Json::parse(const std::string &text, Json &out, std::string *error)
{
    JsonParser ps{text.data(), text.data() + text.size(), {}};
    Json v;
    bool ok = ps.value(v);
    if (ok) {
        ps.ws();
        if (ps.p != ps.end) ok = ps.fail("text after the value");
    }
    if (!ok) {
        if (error) *error = ps.err;
        return false;
    }
    out = std::move(v);
    return true;
}

void Json::dumpTo(std::string &o) const
{
    switch (type_) {
    case Type::Null: o += "null"; break;
    case Type::Bool: o += b_ ? "true" : "false"; break;
    case Type::Number: {
        char b[32];
        if (!std::isfinite(n_)) { o += "null"; break; }
        if (n_ == std::floor(n_) && std::fabs(n_) < 1e15) std::snprintf(b, sizeof b, "%lld", (long long)n_);
        else std::snprintf(b, sizeof b, "%.17g", n_);
        o += b;
        break;
    }
    case Type::String:
        o += '"';
        for (unsigned char c : s_) {
            switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\b': o += "\\b"; break;
            case '\f': o += "\\f"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    std::snprintf(b, sizeof b, "\\u%04x", c);
                    o += b;
                } else {
                    o += char(c);
                }
            }
        }
        o += '"';
        break;
    case Type::Array:
        o += '[';
        for (size_t i = 0; i < arr_.size(); ++i) {
            if (i) o += ',';
            arr_[i].dumpTo(o);
        }
        o += ']';
        break;
    case Type::Object: {
        o += '{';
        bool first = true;
        for (const auto &kv : obj_) {
            if (!first) o += ',';
            first = false;
            Json(kv.first).dumpTo(o);
            o += ':';
            kv.second.dumpTo(o);
        }
        o += '}';
        break;
    }
    }
}

std::string Json::dump() const
{
    std::string o;
    dumpTo(o);
    return o;
}

} // namespace core
