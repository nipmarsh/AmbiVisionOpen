// (De)serialisation of the Hue light state (pure hue:: module).
#include "../src/hue_state.h"
#include "check.h"
#include <string>

using namespace hue;

int main()
{
    // parse of the "state" object + PUT body (xy colour)
    {
        SavedLight s;
        const char *j = R"({"state":{"on":true,"bri":144,"xy":[0.4,0.41],"colormode":"xy","reachable":true,"effect":"none"}})";
        CHECK(parseLightState(j, 7, s));
        CHECK_EQ(s.id, 7);
        CHECK(s.on);
        CHECK(s.reachable);
        CHECK_EQ(s.bri, 144);
        CHECK(s.colormode == SavedLight::XY);
        CHECK(!s.colorloop);
        const std::vector<std::string> v = restoreBodies(s);
        CHECK_EQ(int(v.size()), 1);
        const std::string &b = v[0];
        CHECK(b.find("\"on\":true") != std::string::npos);
        CHECK(b.find("\"xy\"") != std::string::npos);
        CHECK(b.find("transitiontime") != std::string::npos);
    }

    // colour temperature (ct) + additive colorloop
    {
        SavedLight s;
        const char *j = R"({"state":{"on":true,"bri":60,"ct":370,"colormode":"ct","reachable":true,"effect":"colorloop"}})";
        CHECK(parseLightState(j, 3, s));
        CHECK(s.colormode == SavedLight::CT);
        CHECK_EQ(s.ct, 370);
        CHECK(s.colorloop);
        const std::string b = restoreBodies(s).at(0);
        CHECK(b.find("\"ct\":370") != std::string::npos);
        CHECK(b.find("\"effect\":\"colorloop\"") != std::string::npos);
    }

    // teinte/saturation (hs)
    {
        SavedLight s;
        const char *j = R"({"state":{"on":true,"bri":200,"hue":10000,"sat":200,"colormode":"hs","reachable":true}})";
        CHECK(parseLightState(j, 1, s));
        CHECK(s.colormode == SavedLight::HS);
        const std::string b = restoreBodies(s).at(0);
        CHECK(b.find("\"hue\":10000") != std::string::npos);
        CHECK(b.find("\"sat\":200") != std::string::npos);
    }

    // off: its colour and brightness are put back first, WITHOUT "on" (the light is never switched on
    // by the restore; a light still on from the sync takes them, an off one keeps them for its next
    // switch-on), then it is switched off. Otherwise it came back in the last sync colour.
    {
        SavedLight off;
        const char *j = R"({"state":{"on":false,"bri":180,"xy":[0.45,0.41],"colormode":"xy","reachable":true,"effect":"colorloop"}})";
        CHECK(parseLightState(j, 4, off));
        const std::vector<std::string> v = restoreBodies(off);
        CHECK_EQ(int(v.size()), 2);
        CHECK(v[0].find("\"on\"") == std::string::npos);
        CHECK(v[0].find("\"bri\":180") != std::string::npos);
        CHECK(v[0].find("\"xy\":[0.45,0.41]") != std::string::npos);
        CHECK(v[0].find("colorloop") == std::string::npos); // no effect started on an off light
        CHECK(v[1] == "{\"on\":false,\"transitiontime\":0}");
        // ct of an off light
        SavedLight ct;
        CHECK(parseLightState(R"({"state":{"on":false,"bri":90,"ct":400,"colormode":"ct","reachable":true}})", 5, ct));
        const std::vector<std::string> w = restoreBodies(ct);
        CHECK_EQ(int(w.size()), 2);
        CHECK(w[0].find("\"ct\":400") != std::string::npos && w[0].find("\"on\"") == std::string::npos);
    }

    // unreachable -> "{}" (force nothing)
    {
        SavedLight un;
        un.reachable = false;
        CHECK(restoreBodies(un).empty());
    }

    // invalid JSON / missing "state" -> false
    {
        SavedLight s;
        CHECK(!parseLightState("not json", 1, s));
        CHECK(!parseLightState(R"({"name":"x"})", 1, s));
    }

    return report("hue_state");
}
