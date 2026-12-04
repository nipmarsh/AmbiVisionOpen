#include "hue_state.h"
#include "core/json.h"
#include <sstream>

namespace hue {

bool parseLightState(const std::string &json, int id, SavedLight &out)
{
    core::Json j;
    if (!core::Json::parse(json, j) || !j.isObject()) return false;
    const core::Json &st = j["state"];
    if (!st.isObject()) return false;
    out = SavedLight{};
    out.id = id;
    out.reachable = st["reachable"].toBool(false);
    out.on = st["on"].toBool(false);
    out.bri = int(st["bri"].toInt(0));
    const std::string &cm = st["colormode"].toString();
    out.colormode = cm == "ct" ? SavedLight::CT : cm == "hs" ? SavedLight::HS : SavedLight::XY;
    const core::Json &xy = st["xy"];
    if (xy.isArray() && xy.size() >= 2) {
        out.x = float(xy[0].toDouble());
        out.y = float(xy[1].toDouble());
    }
    out.ct = int(st["ct"].toInt(0));
    out.huev = int(st["hue"].toInt(0));
    out.sat = int(st["sat"].toInt(0));
    out.colorloop = st["effect"].toString() == "colorloop";
    return true;
}

static void colour(std::ostringstream &o, const SavedLight &s)
{
    if (s.colormode == SavedLight::CT)
        o << ",\"ct\":" << s.ct;
    else if (s.colormode == SavedLight::HS)
        o << ",\"hue\":" << s.huev << ",\"sat\":" << s.sat;
    else
        o << ",\"xy\":[" << s.x << "," << s.y << "]";
}

std::vector<std::string> restoreBodies(const SavedLight &s, int tt)
{
    if (!s.reachable) return {}; // unreachable at snapshot time: force nothing
    std::ostringstream o;
    if (!s.on) {
        o << "{\"bri\":" << s.bri << ",\"transitiontime\":0";
        colour(o, s);
        o << "}";
        return {o.str(), "{\"on\":false,\"transitiontime\":0}"};
    }
    o << "{\"on\":true,\"bri\":" << s.bri << ",\"transitiontime\":" << tt;
    colour(o, s);
    if (s.colorloop) o << ",\"effect\":\"colorloop\"";
    o << "}";
    return {o.str()};
}

} // namespace hue
