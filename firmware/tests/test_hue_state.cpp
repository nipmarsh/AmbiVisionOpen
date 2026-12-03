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
        const std::string b = restoreBody(s);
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
        const std::string b = restoreBody(s);
        CHECK(b.find("\"ct\":370") != std::string::npos);
        CHECK(b.find("\"effect\":\"colorloop\"") != std::string::npos);
    }

    // teinte/saturation (hs)
    {
        SavedLight s;
        const char *j = R"({"state":{"on":true,"bri":200,"hue":10000,"sat":200,"colormode":"hs","reachable":true}})";
        CHECK(parseLightState(j, 1, s));
        CHECK(s.colormode == SavedLight::HS);
        const std::string b = restoreBody(s);
        CHECK(b.find("\"hue\":10000") != std::string::npos);
        CHECK(b.find("\"sat\":200") != std::string::npos);
    }

    // off -> {"on":false}
    {
        SavedLight off;
        off.reachable = true;
        off.on = false;
        CHECK(restoreBody(off).find("\"on\":false") != std::string::npos);
    }

    // unreachable -> "{}" (force nothing)
    {
        SavedLight un;
        un.reachable = false;
        CHECK(restoreBody(un) == "{}");
    }

    // invalid JSON / missing "state" -> false
    {
        SavedLight s;
        CHECK(!parseLightState("not json", 1, s));
        CHECK(!parseLightState(R"({"name":"x"})", 1, s));
    }

    return report("hue_state");
}
