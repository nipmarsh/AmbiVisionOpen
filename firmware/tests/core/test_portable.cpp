// Portable core tests (host and target): INI (precise cases), JSON, SHA-256.
#include "../../src/core/ini.h"
#include "../../src/core/json.h"
#include "../../src/core/sha256.h"
#include "../check.h"
#include <string>

using namespace core;

static void testIni()
{
    IniFile f;
    f.parse("[DeviceSettings]\nscreenTrackA=@Point(78 322)\ncurrentMode=2\nhueEnabled=false\nhueUser=\n"
            "hueArrayBeta=@ByteArray()\nhueLightNamesBeta=@Invalid()\nlist=a, b ,\"c,d\"\nweird=\"x;y\" ; commentaire\n"
            "esc=tab\\there\\x41\\0\n");
    CHECK(f.formatOk());
    int x = -1, y = -1;
    CHECK(f.getPoint("DeviceSettings", "screenTrackA", x, y));
    CHECK_EQ(x, 78);
    CHECK_EQ(y, 322);
    CHECK_EQ(f.getInt("DeviceSettings", "currentMode", 9), 2LL);
    CHECK_EQ(f.getInt("DeviceSettings", "absent", 9), 9LL);
    CHECK_EQ(f.getBool("DeviceSettings", "hueEnabled", true), false);
    CHECK(f.getString("DeviceSettings", "hueUser", "x").empty());
    const auto l = f.getStringList("DeviceSettings", "list");
    CHECK(l.size() == 3 && l[0] == "a" && l[1] == "b" && l[2] == "c,d");
    CHECK(f.getString("DeviceSettings", "weird") == "x;y");
    CHECK(f.getString("DeviceSettings", "esc") == std::string("tab\there\x41", 9) + std::string(1, '\0'));
    // Rewrite: normalised Qt form
    f.setString("DeviceSettings", "name", "Living room é ☺");
    f.setStringList("DeviceSettings", "one", {"alone"});
    f.setStringList("DeviceSettings", "none", {});
    f.setBool("DeviceSettings", "b", true);
    f.setInt("", "top", -3);
    CHECK(f.dirty());
    const std::string out = f.serialize();
    CHECK(out.find("[General]\ntop=-3\n\n[DeviceSettings]\n") == 0);
    CHECK(out.find("name=Living room \\xe9 \\x263a\n") != std::string::npos);
    CHECK(out.find("one=alone\n") != std::string::npos);
    CHECK(out.find("none=@Invalid()\n") != std::string::npos);
    CHECK(out.find("list=a, b, \"c,d\"\n") != std::string::npos);
    CHECK(out.find("esc=tab\\there\\0\n") == std::string::npos); // \0 followed by nothing: "A\0"
    CHECK(out.find("esc=tab\\thereA\\0\n") != std::string::npos);
    CHECK(out.find("weird=\"x;y\"\n") != std::string::npos);
    // Read back: same values
    IniFile g;
    g.parse(out);
    CHECK(g.getString("DeviceSettings", "name") == "Living room é ☺");
    CHECK(g.getStringList("DeviceSettings", "one").size() == 1);
    CHECK(g.getStringList("DeviceSettings", "none").empty());
    CHECK(!g.dirty());
    g.remove("DeviceSettings", "absente");
    CHECK(!g.dirty()); // removing a missing key writes nothing (QSettings)
    // Basic escaping
    CHECK(IniFile::escapeString(u"a\"b\\c") == "a\\\"b\\\\c");
    CHECK(IniFile::escapeString(u" x") == "\" x\"");
    CHECK(IniFile::escapeString(u"@x").empty() == false);
    CHECK(IniFile::escapeString(std::u16string(u"\0" u"1", 2)) == "\\0\\x31");
}

static void testJson()
{
    Json j;
    CHECK(Json::parse(R"({"a":[1,2.5,-3e2,true,false,null],"s":"é\u00e9\ud83d\ude00\n","o":{}})", j));
    CHECK(j["a"].size() == 6);
    CHECK_EQ(j["a"][0].toInt(), 1LL);
    CHECK(j["a"][1].toDouble() == 2.5);
    CHECK_EQ(j["a"][2].toInt(), -300LL);
    CHECK(j["a"][3].toBool() && !j["a"][4].toBool(true) && j["a"][5].isNull());
    CHECK(j["s"].toString() == "éé😀\n");
    CHECK(j["o"].isObject() && j["absent"].isNull() && j["a"][99].isNull());
    std::string err;
    CHECK(!Json::parse("{\"a\":1,}", j, &err) && !err.empty());
    CHECK(!Json::parse("[1] x", j));
    CHECK(!Json::parse(std::string(100, '['), j));
    CHECK(!Json::parse("\"\x01\"", j));
    Json o = Json::object();
    o.set("on", true).set("bri", 254).set("xy", Json::array().push(0.25).push(0.5)).set("t", "a\"b");
    CHECK(o.dump() == R"({"bri":254,"on":true,"t":"a\"b","xy":[0.25,0.5]})");
    Json back;
    CHECK(Json::parse(o.dump(), back) && back.dump() == o.dump());
    // Typical Hue bridge answer
    CHECK(Json::parse(R"([{"success":{"username":"abc"}}])", j) && j[0]["success"]["username"].toString() == "abc");
}

static void testSha()
{
    Sha256 s;
    CHECK(s.hexDigest() == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    s.update("abc");
    CHECK(s.hexDigest() == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    s.update("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq");
    CHECK(s.hexDigest() == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    std::string m(1000000, 'a');
    for (size_t i = 0; i < m.size(); i += 777) s.update(m.data() + i, std::min<size_t>(777, m.size() - i));
    CHECK(s.hexDigest() == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

int main()
{
    testIni();
    testJson();
    testSha();
    return report("core (portable)");
}
