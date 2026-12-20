// Which /dev/videoN is the camera. The kernel numbers the nodes in the order its modules load, which changes from one
// boot to the next: the H3's video decoder (cedrus) sometimes takes video0. Pure: tests/test_camnode.cpp.
#pragma once
#include <cstdlib>
#include <string>
#include <vector>

namespace cam {

struct Node {
    std::string node; // entry of /sys/class/video4linux: "video0", "v4l-subdev1"
    std::string name; // its name file
};

// "/dev/videoN" of the CSI capture, otherwise of the lowest node that is not the video decoder; empty if there is none
inline std::string pickCapture(const std::vector<Node> &nodes)
{
    const Node *best = nullptr;
    bool bestCsi = false;
    int bestN = 0;
    for (const Node &v : nodes) {
        if (v.node.rfind("video", 0) != 0 || v.name.find("cedrus") != std::string::npos) continue;
        const bool csi = v.name.find("csi-capture") != std::string::npos;
        const int n = std::atoi(v.node.c_str() + 5);
        if (best && (csi != bestCsi ? bestCsi : n >= bestN)) continue;
        best = &v;
        bestCsi = csi;
        bestN = n;
    }
    return best ? "/dev/" + best->node : std::string();
}

} // namespace cam
