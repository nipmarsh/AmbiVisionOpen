// Faithful port of the QSettings INI routines (qsettings.cpp, Qt 5.5): readIniFile, readIniLine,
// readIniSection, iniUnescapedKey, iniUnescapedStringList, stringToVariant, variantToString,
// iniEscapedKey, iniEscapedString, iniEscapedStringList, writeIniFile. INI codec: none (default).
#include "ini.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <strings.h>

namespace core {

using u16 = std::u16string;
static const char hexDigits[] = "0123456789ABCDEF";

// ---------- UTF-8 / UTF-16 ----------
std::u16string utf8To16(const std::string &s)
{
    u16 r;
    r.reserve(s.size());
    const auto *p = reinterpret_cast<const unsigned char *>(s.data());
    const size_t n = s.size();
    for (size_t i = 0; i < n;) {
        unsigned c = p[i];
        if (c < 0x80) { r += char16_t(c); ++i; continue; }
        int len = c >= 0xF0 && c < 0xF5 ? 4 : c >= 0xE0 ? 3 : c >= 0xC2 && c < 0xE0 ? 2 : 0;
        if (len == 0 || i + len > n) { r += u'�'; ++i; continue; }
        unsigned cp = c & (0xFF >> (len + 1));
        bool ok = true;
        for (int k = 1; k < len; ++k) {
            if ((p[i + k] & 0xC0) != 0x80) { ok = false; break; }
            cp = (cp << 6) | (p[i + k] & 0x3F);
        }
        if (ok && ((len == 3 && (cp < 0x800 || (cp >= 0xD800 && cp < 0xE000))) || (len == 4 && (cp < 0x10000 || cp > 0x10FFFF))))
            ok = false;
        if (!ok) { r += u'�'; ++i; continue; }
        if (cp >= 0x10000) {
            cp -= 0x10000;
            r += char16_t(0xD800 + (cp >> 10));
            r += char16_t(0xDC00 + (cp & 0x3FF));
        } else {
            r += char16_t(cp);
        }
        i += len;
    }
    return r;
}

std::string utf16To8(const std::u16string &s)
{
    std::string r;
    r.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned cp = s[i];
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] < 0xE000) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (s[i + 1] - 0xDC00);
            ++i;
        } else if (cp >= 0xD800 && cp < 0xE000) {
            cp = 0xFFFD;
        }
        if (cp < 0x80) r += char(cp);
        else if (cp < 0x800) { r += char(0xC0 | (cp >> 6)); r += char(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { r += char(0xE0 | (cp >> 12)); r += char(0x80 | ((cp >> 6) & 0x3F)); r += char(0x80 | (cp & 0x3F)); }
        else { r += char(0xF0 | (cp >> 18)); r += char(0x80 | ((cp >> 12) & 0x3F)); r += char(0x80 | ((cp >> 6) & 0x3F)); r += char(0x80 | (cp & 0x3F)); }
    }
    return r;
}

static u16 latin1(const char *p, size_t n)
{
    u16 r(n, u'\0');
    for (size_t i = 0; i < n; ++i) r[i] = char16_t(static_cast<unsigned char>(p[i]));
    return r;
}
static u16 latin1(const char *p) { return latin1(p, std::strlen(p)); }
static bool startsWith(const u16 &s, const char *p)
{
    const size_t n = std::strlen(p);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; ++i)
        if (s[i] != char16_t(static_cast<unsigned char>(p[i]))) return false;
    return true;
}
static std::string toLatin1(const u16 &s)
{
    std::string r(s.size(), '\0');
    for (size_t i = 0; i < s.size(); ++i) r[i] = s[i] > 0xFF ? '?' : char(s[i]);
    return r;
}
static u16 number(long long v) { return latin1(std::to_string(v).c_str()); }

// QString::toLongLong (base 10): leading and trailing whitespace ignored, 0 if invalid
static bool parseInt(const u16 &s, long long &out)
{
    size_t b = 0, e = s.size();
    auto sp = [](char16_t c) { return c == ' ' || (c >= '\t' && c <= '\r'); };
    while (b < e && sp(s[b])) ++b;
    while (e > b && sp(s[e - 1])) --e;
    if (b == e) return false;
    bool neg = false;
    if (s[b] == '+' || s[b] == '-') { neg = s[b] == '-'; ++b; }
    if (b == e) return false;
    unsigned long long v = 0;
    for (size_t i = b; i < e; ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        const unsigned d = s[i] - '0';
        if (v > (0x8000000000000000ULL - d) / 10) return false;
        v = v * 10 + d;
    }
    if (!neg && v > 0x7FFFFFFFFFFFFFFFULL) return false;
    out = neg ? (long long)(0 - v) : (long long)v;
    return true;
}

// ---------- Reading ----------
enum : unsigned char { Space = 0x1, Special = 0x2 };
static unsigned char charTraits(unsigned char c)
{
    switch (c) {
    case '\t': case '\v': case '\f': case ' ': return Space;
    case '\n': case '\r': return Space | Special;
    case '"': case ';': case '=': case '\\': return Special;
    default: return 0;
    }
}

// readIniLine: one logical line (quotes, "\" + end-of-line continuations, comments)
static bool readIniLine(const std::string &data, int &dataPos, int &lineStart, int &lineLen, int &equalsPos)
{
    const int dataLen = int(data.size());
    bool inQuotes = false;
    equalsPos = -1;
    lineStart = dataPos;
    while (lineStart < dataLen && (charTraits(data[lineStart]) & Space)) ++lineStart;
    int i = lineStart;
    while (i < dataLen) {
        while (!(charTraits(data[i]) & Special)) {
            if (++i == dataLen) goto out;
        }
        {
            const char ch = data[i++];
            if (ch == '=') {
                if (!inQuotes && equalsPos == -1) equalsPos = i - 1;
            } else if (ch == '\n' || ch == '\r') {
                if (i == lineStart + 1) {
                    ++lineStart;
                } else if (!inQuotes) {
                    --i;
                    goto out;
                }
            } else if (ch == '\\') {
                if (i < dataLen) {
                    const char c = data[i++];
                    if (i < dataLen) {
                        const char c2 = data[i];
                        if ((c == '\n' && c2 == '\r') || (c == '\r' && c2 == '\n')) ++i;
                    }
                }
            } else if (ch == '"') {
                inQuotes = !inQuotes;
            } else { // ';'
                if (i == lineStart + 1) {
                    while (i < dataLen && data[i] != '\n' && data[i] != '\r') ++i;
                    lineStart = i;
                } else if (!inQuotes) {
                    --i;
                    goto out;
                }
            }
        }
    }
out:
    dataPos = i;
    lineLen = i - lineStart;
    return lineLen > 0;
}

static void iniUnescapedKey(const std::string &key, int from, int to, u16 &result)
{
    int i = from;
    while (i < to) {
        int ch = static_cast<unsigned char>(key[i]);
        if (ch == '\\') { result += u'/'; ++i; continue; }
        if (ch != '%' || i == to - 1) { result += char16_t(ch); ++i; continue; }
        int numDigits = 2;
        int firstDigitPos = i + 1;
        if (key[i + 1] == 'U') { ++firstDigitPos; numDigits = 4; }
        if (firstDigitPos + numDigits > to) { result += u'%'; ++i; continue; }
        // QByteArray::toInt(&ok, 16): hexadecimal digits only (no sign expected here)
        unsigned v = 0;
        bool ok = true;
        for (int k = 0; k < numDigits; ++k) {
            const char c = key[firstDigitPos + k];
            int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) { ok = false; break; }
            v = v * 16 + unsigned(d);
        }
        if (!ok) { result += u'%'; ++i; continue; }
        result += char16_t(v);
        i = firstDigitPos + numDigits;
    }
}

static void chopTrailingSpaces(u16 &s, size_t limit)
{
    while (s.size() > limit && (s.back() == u' ' || s.back() == u'\t')) s.pop_back();
}

// iniUnescapedStringList: true if the value is a list (comma outside quotes)
static bool iniUnescapedStringList(const std::string &str, int from, int to, u16 &stringResult, std::vector<u16> &listResult, bool codec)
{
    static const char escapeCodes[][2] = {{'a', '\a'}, {'b', '\b'}, {'f', '\f'}, {'n', '\n'}, {'r', '\r'}, {'t', '\t'},
                                          {'v', '\v'}, {'"', '"'}, {'?', '?'}, {'\'', '\''}, {'\\', '\\'}};
    bool isStringList = false, inQuotedString = false, currentValueIsQuoted = false;
    uint32_t escapeVal = 0;
    int i = from;
    char ch;
    size_t chopLimit;

StSkipSpaces:
    while (i < to && ((ch = str[i]) == ' ' || ch == '\t')) ++i;
StNormal:
    chopLimit = stringResult.size();
    while (i < to) {
        switch (str[i]) {
        case '\\': {
            ++i;
            if (i >= to) goto end;
            ch = str[i++];
            for (const auto &e : escapeCodes)
                if (ch == e[0]) { stringResult += char16_t(static_cast<unsigned char>(e[1])); goto StNormal; }
            if (ch == 'x') {
                escapeVal = 0;
                if (i >= to) goto end;
                ch = str[i];
                if ((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'F') || (ch >= 'a' && ch <= 'f')) goto StHexEscape;
            } else if (ch >= '0' && ch <= '7') {
                escapeVal = uint32_t(ch - '0');
                goto StOctEscape;
            } else if (ch == '\n' || ch == '\r') {
                if (i < to) {
                    const char ch2 = str[i];
                    if ((ch2 == '\n' || ch2 == '\r') && ch2 != ch) ++i;
                }
            } // other character: ignored
            chopLimit = stringResult.size();
            break;
        }
        case '"':
            ++i;
            currentValueIsQuoted = true;
            inQuotedString = !inQuotedString;
            if (!inQuotedString) goto StSkipSpaces;
            break;
        case ',':
            if (!inQuotedString) {
                if (!currentValueIsQuoted) chopTrailingSpaces(stringResult, chopLimit);
                if (!isStringList) { isStringList = true; listResult.clear(); }
                listResult.push_back(stringResult);
                stringResult.clear();
                currentValueIsQuoted = false;
                ++i;
                goto StSkipSpaces;
            }
            [[fallthrough]];
        default: {
            int j = i + 1;
            while (j < to) {
                ch = str[j];
                if (ch == '\\' || ch == '"' || ch == ',') break;
                ++j;
            }
            if (codec) stringResult += utf8To16(str.substr(size_t(i), size_t(j - i)));
            else stringResult += latin1(str.data() + i, size_t(j - i));
            i = j;
        }
        }
    }
    if (!currentValueIsQuoted) chopTrailingSpaces(stringResult, chopLimit);
    goto end;

StHexEscape:
    if (i >= to) { stringResult += char16_t(escapeVal); goto end; }
    ch = str[i];
    if (ch >= 'a') ch = char(ch - ('a' - 'A'));
    if ((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'F')) {
        escapeVal = (escapeVal << 4) + uint32_t(std::strchr(hexDigits, ch) - hexDigits);
        ++i;
        goto StHexEscape;
    }
    stringResult += char16_t(escapeVal);
    goto StNormal;

StOctEscape:
    if (i >= to) { stringResult += char16_t(escapeVal); goto end; }
    ch = str[i];
    if (ch >= '0' && ch <= '7') {
        escapeVal = (escapeVal << 3) + uint32_t(ch - '0');
        ++i;
        goto StOctEscape;
    }
    stringResult += char16_t(escapeVal);
    goto StNormal;

end:
    if (isStringList) listResult.push_back(stringResult);
    return isStringList;
}

// QSettingsPrivate::splitArgs (including its behaviour on ")" in the middle)
static std::vector<u16> splitArgs(const u16 &s, size_t idx)
{
    std::vector<u16> result;
    u16 item;
    for (++idx; idx < s.size(); ++idx) {
        const char16_t c = s[idx];
        if (c == u')') result.push_back(item);
        else if (c == u' ') { result.push_back(item); item.clear(); }
        else item += c;
    }
    return result;
}

static int argInt(const u16 &s)
{
    long long v = 0;
    if (!parseInt(s, v) || v < INT32_MIN || v > INT32_MAX) return 0;
    return int(v);
}

// @Variant(...): QVariant serialised by QDataStream (Qt 4.0 version, big-endian). Simple types are
// decoded the way Qt does (then rewritten in clear: "@Variant(\0\0\0\x2...5)" -> "5");
// the others stay as they are.
static void decodeVariant(IniValue &r)
{
    const std::string b = toLatin1(r.str);
    auto u32 = [&](size_t o) { return (uint32_t(uint8_t(b[o])) << 24) | (uint32_t(uint8_t(b[o + 1])) << 16) | (uint32_t(uint8_t(b[o + 2])) << 8) | uint8_t(b[o + 3]); };
    if (b.size() < 4) return;
    const uint32_t type = u32(0);
    const size_t d = 4; // type (4); no "null" flag in version Qt_4_0
    IniValue v;
    v.type = IniValue::Type::String;
    if ((type == 2 || type == 3) && b.size() >= d + 4) {                // int, uint
        v.str = type == 2 ? number(int32_t(u32(d))) : number(u32(d));
        v.variantType = type == 2 ? 'i' : 'u';
    } else if ((type == 4 || type == 5) && b.size() >= d + 8) {         // qlonglong, qulonglong
        const uint64_t x = (uint64_t(u32(d)) << 32) | u32(d + 4);
        if (type == 5 && x > uint64_t(INT64_MAX)) return;
        v.str = number((long long)x);
        v.variantType = type == 4 ? 'q' : 'Q';
    } else if (type == 1 && b.size() >= d + 1) {                        // bool
        v.str = b[d] ? u"true" : u"false";
        v.variantType = 'b';
    } else {
        return;
    }
    r = v;
}

IniValue IniFile::stringToValue(const u16 &s)
{
    IniValue r;
    if (!s.empty() && s[0] == u'@') {
        if (s.back() == u')') {
            if (startsWith(s, "@ByteArray(")) {
                r.type = IniValue::Type::ByteArray;
                r.str = latin1(toLatin1(s).substr(11, s.size() - 12).c_str(), s.size() - 12);
                return r;
            }
            if (startsWith(s, "@Variant(")) {
                r.type = IniValue::Type::Variant;
                r.str = s.substr(9, s.size() - 10);
                decodeVariant(r);
                return r;
            }
            if (startsWith(s, "@Rect(")) {
                const auto a = splitArgs(s, 5);
                if (a.size() == 4) {
                    r.type = IniValue::Type::Rect;
                    for (int k = 0; k < 4; ++k) r.v[k] = argInt(a[size_t(k)]);
                    return r;
                }
            } else if (startsWith(s, "@Size(")) {
                const auto a = splitArgs(s, 5);
                if (a.size() == 2) {
                    r.type = IniValue::Type::Size;
                    r.v[0] = argInt(a[0]); r.v[1] = argInt(a[1]);
                    return r;
                }
            } else if (startsWith(s, "@Point(")) {
                const auto a = splitArgs(s, 6);
                if (a.size() == 2) {
                    r.type = IniValue::Type::Point;
                    r.v[0] = argInt(a[0]); r.v[1] = argInt(a[1]);
                    return r;
                }
            } else if (s == latin1("@Invalid()")) {
                return r;
            }
        }
        if (startsWith(s, "@@")) {
            r.type = IniValue::Type::String;
            r.str = s.substr(1);
            return r;
        }
    }
    r.type = IniValue::Type::String;
    r.str = s;
    return r;
}

void IniFile::parse(const std::string &data)
{
    map_.clear();
    formatOk_ = true;
    utf8Codec_ = false;
    original_.clear();
    badSections_.clear();
    added_.clear();
    removed_.clear();
    // readIniFile: split into sections (positions = logical line number), then readIniSection
    struct Section { u16 name; int position; std::string data; };
    std::vector<Section> sections; // in order; repeated sections merged (first position)
    auto flush = [&](const u16 &name, int position, int start, int end) {
        auto it = std::find_if(sections.begin(), sections.end(), [&](const Section &s) { return s.name == name; });
        if (it == sections.end()) { sections.push_back({name, position, {}}); it = sections.end() - 1; }
        if (!it->data.empty()) it->data += '\n';
        it->data.append(data, size_t(start), size_t(end - start));
    };
    u16 currentSection;
    int currentSectionStart = 0, dataPos = 0, lineStart = 0, lineLen = 0, equalsPos = 0, position = 0, sectionPosition = 0;
    if (data.size() >= 3 && (unsigned char)data[0] == 0xEF && (unsigned char)data[1] == 0xBB && (unsigned char)data[2] == 0xBF)
    {
        dataPos = 3;
        utf8Codec_ = true; // QSettings then adopts the UTF-8 codec (reading and writing)
    }
    while (readIniLine(data, dataPos, lineStart, lineLen, equalsPos)) {
        if (data[size_t(lineStart)] == '[') {
            flush(currentSection, sectionPosition, currentSectionStart, lineStart);
            sectionPosition = ++position;
            std::string iniSection;
            const size_t idx = data.find(']', size_t(lineStart));
            if (idx == std::string::npos || idx >= size_t(lineStart + lineLen)) {
                formatOk_ = false;
                iniSection = data.substr(size_t(lineStart + 1), size_t(lineLen - 1));
            } else {
                iniSection = data.substr(size_t(lineStart + 1), idx - size_t(lineStart) - 1);
            }
            // QByteArray::trimmed
            const char *ws = " \t\n\v\f\r";
            const size_t b = iniSection.find_first_not_of(ws);
            iniSection = b == std::string::npos ? std::string() : iniSection.substr(b, iniSection.find_last_not_of(ws) - b + 1);
            auto ieq = [](const std::string &a, const char *b2) { return strcasecmp(a.c_str(), b2) == 0; };
            if (ieq(iniSection, "general")) {
                currentSection.clear();
            } else {
                if (ieq(iniSection, "%general")) currentSection = latin1(iniSection.c_str() + 1);
                else { currentSection.clear(); iniUnescapedKey(iniSection, 0, int(iniSection.size()), currentSection); }
                currentSection += u'/';
            }
            currentSectionStart = dataPos;
        }
        ++position;
    }
    flush(currentSection, sectionPosition, currentSectionStart, lineStart);

    for (const Section &sec : sections) {
        int pos = sec.position, dp = 0, ls = 0, ll = 0, eq = 0;
        const std::string &d = sec.data;
        while (readIniLine(d, dp, ls, ll, eq)) {
            if (eq == -1) {
                if (d[size_t(ls)] != ';') badSections_.insert(sec.name);
                continue;
            }
            int keyEnd = eq;
            while (keyEnd > ls && (d[size_t(keyEnd - 1)] == ' ' || d[size_t(keyEnd - 1)] == '\t')) --keyEnd;
            u16 key = sec.name;
            iniUnescapedKey(d, ls, keyEnd, key);
            u16 strValue;
            std::vector<u16> list;
            Entry e;
            if (iniUnescapedStringList(d, eq + 1, ls + ll, strValue, list, utf8Codec_)) {
                e.value.type = IniValue::Type::List;
                for (const u16 &s : list) {
                    e.value.list.push_back(stringToValue(s));
                    // stringListToVariantList: an "@..." item (not "@@") -> QVariantList
                    if (!s.empty() && s[0] == u'@' && !(s.size() >= 2 && s[1] == u'@')) e.value.variantType = 'L';
                }
            } else {
                e.value = stringToValue(strValue);
            }
            // QMap::insert: existing key -> value replaced, original position kept
            auto it = map_.find(key);
            if (it != map_.end()) it->second.value = e.value;
            else { e.position = pos; original_.insert(key); map_.emplace(key, std::move(e)); }
            ++pos;
        }
    }
}

bool IniFile::load(const std::string &path)
{
    // fopen "e" (O_CLOEXEC): std::ifstream cannot enforce it
    FILE *f = std::fopen(path.c_str(), "rbe");
    if (!f) { clear(); return false; }
    std::string data;
    char buf[16384];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) data.append(buf, n);
    const bool ok = !std::ferror(f);
    std::fclose(f);
    if (!ok) { clear(); return false; }
    parse(data);
    return true;
}

// ---------- Writing ----------
static void iniEscapedKey(const u16 &key, std::string &result)
{
    for (char16_t c : key) {
        const unsigned ch = c;
        if (ch == '/') {
            result += '\\';
        } else if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-' || ch == '.') {
            result += char(ch);
        } else if (ch <= 0xFF) {
            result += '%';
            result += hexDigits[ch / 16];
            result += hexDigits[ch % 16];
        } else {
            result += "%U";
            char h[5];
            unsigned v = ch;
            for (int i = 3; i >= 0; --i) { h[i] = hexDigits[v % 16]; v >>= 4; }
            result.append(h, 4);
        }
    }
}

static void hexNumber(std::string &out, unsigned v) // QByteArray::number(v, 16): lowercase
{
    char b[16];
    std::snprintf(b, sizeof b, "%x", v);
    out += b;
}

static void iniEscapedString(const u16 &str, std::string &result, bool codec)
{
    // UTF-8 codec (file read with a BOM): non-ASCII written as is, UTF-16 unit by unit
    const bool useCodec = codec && !startsWith(str, "@ByteArray(") && !startsWith(str, "@Variant(");
    bool needsQuotes = false, escapeNextIfDigit = false;
    const size_t startPos = result.size();
    for (char16_t c : str) {
        const unsigned ch = c;
        if (ch == ';' || ch == ',' || ch == '=') needsQuotes = true;
        if (escapeNextIfDigit && ((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F'))) {
            result += "\\x";
            hexNumber(result, ch);
            continue;
        }
        escapeNextIfDigit = false;
        switch (ch) {
        case '\0': result += "\\0"; escapeNextIfDigit = true; break;
        case '\a': result += "\\a"; break;
        case '\b': result += "\\b"; break;
        case '\f': result += "\\f"; break;
        case '\n': result += "\\n"; break;
        case '\r': result += "\\r"; break;
        case '\t': result += "\\t"; break;
        case '\v': result += "\\v"; break;
        case '"':
        case '\\': result += '\\'; result += char(ch); break;
        default:
            if (ch <= 0x1F || (ch >= 0x7F && !useCodec)) { // without a codec: all non-ASCII as \x
                result += "\\x";
                hexNumber(result, ch);
                escapeNextIfDigit = true;
            } else if (useCodec && ch >= 0x80) {
                // QTextCodec::fromUnicode of a single unit: an isolated half of a surrogate pair
                // produces nothing (Qt 5.5: emojis disappear from a file with a BOM)
                if (ch < 0xD800 || ch >= 0xE000) result += utf16To8(u16(1, c));
            } else {
                result += char(ch);
            }
        }
    }
    if (needsQuotes || (startPos < result.size() && (result[startPos] == ' ' || result.back() == ' '))) {
        result.insert(startPos, 1, '"');
        result += '"';
    }
}

std::string IniFile::escapeString(const u16 &s)
{
    std::string r;
    iniEscapedString(s, r, false);
    return r;
}

// QSettingsPrivate::variantToString
static u16 valueToString(const IniValue &v)
{
    using T = IniValue::Type;
    switch (v.type) {
    case T::Invalid: return latin1("@Invalid()");
    case T::ByteArray: return latin1("@ByteArray(") + v.str + u')';
    case T::Variant: return latin1("@Variant(") + v.str + u')';
    case T::String: return !v.str.empty() && v.str[0] == u'@' ? u'@' + v.str : v.str;
    case T::Point: return latin1("@Point(") + number(v.v[0]) + u' ' + number(v.v[1]) + u')';
    case T::Size: return latin1("@Size(") + number(v.v[0]) + u' ' + number(v.v[1]) + u')';
    case T::Rect:
        return latin1("@Rect(") + number(v.v[0]) + u' ' + number(v.v[1]) + u' ' + number(v.v[2]) + u' ' + number(v.v[3]) + u')';
    case T::List: break; // never alone (one-item list: see serialize)
    }
    return {};
}

std::string IniFile::serialize() const
{
    // writeIniFile (Qt 5.5): grouped by section, sections sorted by name (the file order
    // is not kept), keys sorted within each section
    std::map<u16, std::map<u16, const IniValue *>> secs;
    for (const auto &kv : map_) {
        u16 section, key = kv.first;
        const size_t slash = key.find(u'/');
        if (slash != u16::npos) { section = key.substr(0, slash); key.erase(0, slash + 1); }
        secs[section][key] = &kv.second.value;
    }
    std::string out;
    bool first = true;
    for (const auto &sec : secs) {
        std::string real;
        iniEscapedKey(sec.first, real);
        if (real.empty()) real = "[General]";
        else if (strcasecmp(real.c_str(), "general") == 0) real = "[%General]";
        else real = '[' + real + ']';
        if (!first) out += '\n';
        first = false;
        out += real;
        out += '\n';
        for (const auto &k : sec.second) {
            iniEscapedKey(k.first, out);
            out += '=';
            const IniValue &v = *k.second;
            if (v.type == IniValue::Type::List) {
                if (v.list.empty()) {
                    out += "@Invalid()";
                } else {
                    for (size_t i = 0; i < v.list.size(); ++i) {
                        if (i) out += ", ";
                        iniEscapedString(valueToString(v.list[i]), out, utf8Codec_);
                    }
                }
            } else {
                iniEscapedString(valueToString(v), out, utf8Codec_);
            }
            out += '\n';
        }
    }
    return out;
}

bool IniFile::save(const std::string &path) const
{
    const std::string data = serialize();
    FILE *f = std::fopen(path.c_str(), "wbe"); // "e": O_CLOEXEC
    if (!f) return false;
    const bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
    return std::fclose(f) == 0 && ok;
}

// ---------- Access ----------
std::u16string IniFile::fullKey(const std::string &section, const std::string &key)
{
    // QSettingsPrivate::normalizedKey: multiple, leading and trailing slashes removed
    auto norm = [](const std::string &k) {
        std::string r;
        for (char c : k) {
            if (c == '/' && (r.empty() || r.back() == '/')) continue;
            r += c;
        }
        while (!r.empty() && r.back() == '/') r.pop_back();
        return r;
    };
    const std::string s = norm(section), k = norm(key);
    return utf8To16(s.empty() ? k : s + '/' + k);
}

const IniValue *IniFile::raw(const std::string &section, const std::string &key) const
{
    const auto it = map_.find(fullKey(section, key));
    return it == map_.end() ? nullptr : &it->second.value;
}

bool IniFile::formatOkForKey(const std::string &section, const std::string &key) const
{
    // QSettings only parses a section on first access: only the key's section counts (with the
    // structural errors of the file)
    if (!formatOk_) return false;
    const u16 fk = fullKey(section, key);
    for (const u16 &b : badSections_) {
        if (b.empty() ? fk.find(u'/') == u16::npos : fk.compare(0, b.size(), b) == 0) return false;
    }
    return true;
}

std::vector<std::string> IniFile::keys() const
{
    std::vector<std::string> r;
    for (const auto &kv : map_) r.push_back(utf16To8(kv.first));
    return r;
}

bool IniFile::contains(const std::string &section, const std::string &key) const { return raw(section, key) != nullptr; }

long long IniFile::toInt(const IniValue &v)
{
    if (v.variantType == 'b') return v.str == u"true";
    long long r = 0;
    if ((v.type == IniValue::Type::String || v.type == IniValue::Type::ByteArray) && parseInt(v.str, r)) return r;
    return 0;
}

bool IniFile::toBool(const IniValue &v)
{
    if (v.type != IniValue::Type::String && v.type != IniValue::Type::ByteArray) return false;
    u16 l = v.str;
    for (char16_t &c : l)
        if (c >= 'A' && c <= 'Z') c = char16_t(c + 32);
    return !(l.empty() || l == u"0" || l == u"false");
}

std::string IniFile::toString(const IniValue &v)
{
    if (v.type == IniValue::Type::String) return utf16To8(v.str);
    if (v.type == IniValue::Type::ByteArray) return toLatin1(v.str); // raw bytes (QString::fromUtf8 on the Qt side)
    return {};
}

long long IniFile::getInt(const std::string &s, const std::string &k, long long def) const
{
    const IniValue *v = raw(s, k);
    return v ? toInt(*v) : def;
}

bool IniFile::getBool(const std::string &s, const std::string &k, bool def) const
{
    const IniValue *v = raw(s, k);
    return v ? toBool(*v) : def;
}

std::string IniFile::getString(const std::string &s, const std::string &k, const std::string &def) const
{
    const IniValue *v = raw(s, k);
    return v ? toString(*v) : def;
}

std::vector<std::string> IniFile::getStringList(const std::string &s, const std::string &k) const
{
    std::vector<std::string> r;
    const IniValue *v = raw(s, k);
    if (!v) return r;
    if (v->type == IniValue::Type::List)
        for (const IniValue &e : v->list) r.push_back(toString(e));
    else if (v->type == IniValue::Type::String && !v->variantType)
        r.push_back(utf16To8(v->str));
    return r;
}

bool IniFile::getPoint(const std::string &s, const std::string &k, int &x, int &y) const
{
    const IniValue *v = raw(s, k);
    if (!v) return false;
    if (v->type == IniValue::Type::Point) { x = v->v[0]; y = v->v[1]; }
    else { x = 0; y = 0; } // QVariant::toPoint of another value: QPoint()
    return true;
}

void IniFile::set(const std::string &s, const std::string &k, const IniValue &v)
{
    const u16 fk = fullKey(s, k);
    map_[fk].value = v;
    // QSettings::setValue: always a change to write, even for an identical value
    removed_.erase(fk);
    added_.insert(fk);
}

void IniFile::setInt(const std::string &s, const std::string &k, long long v)
{
    IniValue x;
    x.type = IniValue::Type::String;
    x.str = number(v);
    set(s, k, x);
}

void IniFile::setBool(const std::string &s, const std::string &k, bool v)
{
    IniValue x;
    x.type = IniValue::Type::String;
    x.str = v ? u"true" : u"false";
    set(s, k, x);
}

void IniFile::setString(const std::string &s, const std::string &k, const std::string &v)
{
    IniValue x;
    x.type = IniValue::Type::String;
    x.str = utf8To16(v);
    set(s, k, x);
}

void IniFile::setStringList(const std::string &s, const std::string &k, const std::vector<std::string> &v)
{
    IniValue x;
    x.type = IniValue::Type::List; // QStringList: always written as a list (one item: "a")
    for (const std::string &e : v) {
        IniValue y;
        y.type = IniValue::Type::String;
        y.str = utf8To16(e);
        x.list.push_back(std::move(y));
    }
    set(s, k, x);
}

void IniFile::setPoint(const std::string &s, const std::string &k, int x, int y)
{
    IniValue v;
    v.type = IniValue::Type::Point;
    v.v[0] = x; v.v[1] = y;
    set(s, k, v);
}

void IniFile::remove(const std::string &s, const std::string &k)
{
    // QSettings::remove: the key and all its sub-keys
    // Like QSettings: pending changes cancelled; only keys read from the file
    // produce a removal to write (removing a missing or just-added key writes nothing)
    const u16 fk = fullKey(s, k);
    auto match = [&](const u16 &key) {
        return key == fk || (key.size() > fk.size() && key.compare(0, fk.size(), fk) == 0 && key[fk.size()] == u'/');
    };
    for (auto it = map_.begin(); it != map_.end();) {
        if (match(it->first)) {
            if (original_.count(it->first)) removed_.insert(it->first);
            added_.erase(it->first);
            it = map_.erase(it);
        } else {
            ++it;
        }
    }
}

} // namespace core
