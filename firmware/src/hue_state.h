// (De)serialisation of a Hue light state (API v1) for the snapshot/restore around sync.
// PURE module (JSON parsing goes through core/json), tested on the host.
#pragma once
#include <string>
#include <vector>

namespace hue {

// Light state kept by the snapshot (response of GET /lights/<id>, "state" object).
struct SavedLight {
    int id = 0;
    bool reachable = false; // unreachable at snapshot time -> nothing is forced on restore
    bool on = false;
    int bri = 0;
    enum ColorMode { XY, CT, HS } colormode = XY;
    float x = 0, y = 0; // xy
    int ct = 0;         // colour temperature (mired)
    int huev = 0, sat = 0;
    bool colorloop = false;
};

// Reads the "state" object of a GET /lights/<id> response. false if the JSON is invalid or "state" is missing.
bool parseLightState(const std::string &json, int id, SavedLight &out);

// JSON bodies of the PUT /lights/<id>/state that restore the state, to send IN THIS ORDER (each after the
// previous answer):
//  - unreachable -> none (force nothing);
//  - on -> {"on":true,"bri",transitiontime} + colour according to colormode + effect:"colorloop";
//  - off -> {"bri",colour,"transitiontime":0} WITHOUT "on", then {"on":false,"transitiontime":0}. The light is
//    never switched on by the restore: still on from the sync, it takes its colour back just before going
//    off; already off, the bridge keeps the values for its next switch-on (lights updated while off). With
//    {"on":false} alone, it came back in the last sync colour (often dark, before standby).
std::vector<std::string> restoreBodies(const SavedLight &s, int tt = 4);

} // namespace hue
