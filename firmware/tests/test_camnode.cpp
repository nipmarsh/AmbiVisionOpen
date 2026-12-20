// Choice of the camera's video node (camnode.h): the kernel numbers them in the order its modules load
#include "check.h"
#include "../src/camnode.h"

using Nodes = std::vector<cam::Node>;

int main()
{
    // both orders seen on the same box, from one boot to the next
    CHECK(cam::pickCapture(Nodes{{"video0", "sun6i-csi-capture"}, {"video1", "cedrus"}}) == "/dev/video0");
    CHECK(cam::pickCapture(Nodes{{"video0", "cedrus"}, {"video1", "sun6i-csi-capture"}}) == "/dev/video1");
    // whatever the order of the directory, sub-devices left out
    CHECK(cam::pickCapture(Nodes{{"v4l-subdev0", "sun6i-csi-bridge"}, {"video1", "sun6i-csi-capture"}, {"video0", "cedrus"}}) == "/dev/video1");
    // camera not there yet: never the video decoder
    CHECK(cam::pickCapture(Nodes{{"video0", "cedrus"}}) == "");
    CHECK(cam::pickCapture(Nodes{{"v4l-subdev0", "sun6i-csi-bridge"}}) == "");
    CHECK(cam::pickCapture(Nodes{}) == "");
    // another capture driver: the lowest number
    CHECK(cam::pickCapture(Nodes{{"video10", "other"}, {"video2", "other"}, {"video0", "cedrus"}}) == "/dev/video2");
    return report("camnode");
}
