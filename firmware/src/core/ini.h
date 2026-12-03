// Settings file in the QSettings INI format (Qt 5.5, QSettings::IniFormat, no codec), so that the settings
// file of the device stays readable and byte-for-byte identical to what Qt would write:
//  - reading: lines, sections ([General], [%General]), escaped keys (%XX, %UXXXX, \ -> /), values (quotes,
//    \x.. \0.. \n \t..., comma-separated lists, ";" comments), UTF-8 BOM -> UTF-8 codec (otherwise Latin-1
//    and \\x..), types @Point(x y), @Size(w h), @Rect(x y w h), @ByteArray(...), @Variant(...), @Invalid(), @@;
//  - writing: sections sorted by name, keys sorted (UTF-16 code unit order), values re-escaped (any
//    character ≥ 0x7F as \x..), lists "a, b", empty list = @Invalid();
//  - unknown keys are kept (read then rewritten, hence normalised the way Qt would).
// API strings are UTF-8; UTF-16 internally.
#pragma once
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace core {

struct IniValue {
    enum class Type { Invalid, String, List, ByteArray, Point, Size, Rect, Variant };
    Type type = Type::Invalid;
    std::u16string str;          // String; Latin-1 data of @ByteArray / @Variant (without the wrapper)
    std::vector<IniValue> list;  // List (items read back as full values)
    int v[4] = {0, 0, 0, 0};     // Point (x y), Size (w h), Rect (x y w h)
    char variantType = 0;        // String decoded from a @Variant: 'i' int, 'u' uint, 'q'/'Q' (u)longlong, 'b' bool;
                                 // List read back with an "@..." item: 'L' (variant list, otherwise string list)
};

class IniFile {
public:
    // Reads the file. False if missing/unreadable; formatOk() tells whether the syntax was correct (a file with
    // a format error is never overwritten).
    bool load(const std::string &path);
    void parse(const std::string &bytes);
    bool formatOk() const { return formatOk_ && badSections_.empty(); } // whole file (writing)
    bool formatOkForKey(const std::string &section, const std::string &key) const; // structure + section of the key

    // Content as QSettings would write it
    std::string serialize() const;
    bool save(const std::string &path) const; // plain write (atomicity is up to the caller)

    // Access: section "" = [General]. Missing values -> default value; QVariant-like conversions.
    bool contains(const std::string &section, const std::string &key) const;
    const IniValue *raw(const std::string &section, const std::string &key) const;
    long long getInt(const std::string &section, const std::string &key, long long def = 0) const;
    bool getBool(const std::string &section, const std::string &key, bool def = false) const;
    std::string getString(const std::string &section, const std::string &key, const std::string &def = {}) const;
    std::vector<std::string> getStringList(const std::string &section, const std::string &key) const;
    bool getPoint(const std::string &section, const std::string &key, int &x, int &y) const; // false if missing

    void set(const std::string &section, const std::string &key, const IniValue &v);
    void setInt(const std::string &section, const std::string &key, long long v);
    void setBool(const std::string &section, const std::string &key, bool v);
    void setString(const std::string &section, const std::string &key, const std::string &v);
    void setStringList(const std::string &section, const std::string &key, const std::vector<std::string> &v);
    void setPoint(const std::string &section, const std::string &key, int x, int y);
    void remove(const std::string &section, const std::string &key);
    void clear() { map_.clear(); badSections_.clear(); original_.clear(); added_.clear(); removed_.clear(); formatOk_ = true; utf8Codec_ = false; }
    // Pending changes (the file is only written in that case)
    bool dirty() const { return !added_.empty() || !removed_.empty(); }
    std::vector<std::string> keys() const; // full keys "Section/key" (QSettings::allKeys)

    // Value conversions (QVariant::toInt, toBool, toString)
    static long long toInt(const IniValue &v);
    static bool toBool(const IniValue &v);
    static std::string toString(const IniValue &v);

    // Helpers exposed for tests
    static std::string escapeString(const std::u16string &s);
    static IniValue stringToValue(const std::u16string &s);

private:
    struct Entry { IniValue value; int position = -1; };
    std::map<std::u16string, Entry> map_; // full key "Section/key" ("key" for [General])
    bool formatOk_ = true;
    bool utf8Codec_ = false; // file read with a UTF-8 BOM
    std::set<std::u16string> badSections_; // sections with an invalid line (name + "/")
    std::set<std::u16string> original_, added_, removed_; // keys read; pending changes
    static std::u16string fullKey(const std::string &section, const std::string &key);
};

// UTF-8 <-> UTF-16 (invalid sequences -> U+FFFD, like QString::fromUtf8 / toUtf8)
std::u16string utf8To16(const std::string &s);
std::string utf16To8(const std::u16string &s);

} // namespace core
