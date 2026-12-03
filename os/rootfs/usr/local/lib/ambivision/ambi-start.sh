#!/bin/sh
# Starts the most recent firmware of /home/lufa/runtime: numeric sort on the field after "_"
# (ambivision_101 wins over ambivision_100). Restarts are handled by systemd: see ambivision.service.
# "check": exit code 0 if there is a binary to start (ExecCondition), 1 otherwise (service skipped, no error).
set -eu
DIR=/home/lufa/runtime
BIN=$(ls "$DIR"/ambivision* 2>/dev/null | while read -r f; do [ -f "$f" ] && [ -x "$f" ] && echo "$f"; done \
      | sort -n -t _ -k 2 | tail -n 1)
if [ "${1:-}" = check ]; then
    [ -n "$BIN" ] && exit 0
    echo "no executable $DIR/ambivision*: nothing to start"
    exit 1
fi
[ -n "$BIN" ] || exit 1
mkdir -p "$DIR/Logs"

# Mainline kernel: the camera goes through a media graph (ov5640 -> sun6i-csi-bridge -> capture). Without
# consistent formats on the pads, VIDIOC_STREAMON fails (EINVAL). They are set here to a default the firmware
# can start from (640x480, 30 fps; the bridge outputs YU12); the firmware then sets the mode it wants.
pipeline() {
    command -v media-ctl >/dev/null 2>&1 || return 0
    for m in /dev/media*; do
        [ -e "$m" ] || continue
        media-ctl -d "$m" -p 2>/dev/null | grep -q sun6i-csi-bridge || continue
        s=$(media-ctl -d "$m" -p 2>/dev/null | sed -n 's/.*entity [0-9]*: \(ov5640 [0-9a-f-]*\).*/\1/p' | head -n 1)
        [ -n "$s" ] || { echo "graph $m without an ov5640 sensor"; return 0; }
        media-ctl -d "$m" -l "\"$s\":0 -> \"sun6i-csi-bridge\":0[1]" &&
        media-ctl -d "$m" --set-v4l2 "\"$s\":0[fmt:YUYV8_2X8/640x480@1/30 field:none]" &&
        media-ctl -d "$m" --set-v4l2 "\"sun6i-csi-bridge\":0[fmt:YUYV8_2X8/640x480 field:none]" &&
        echo "camera pipeline configured ($m, $s -> $(media-ctl -d "$m" -e sun6i-csi-capture))"
        # Sensor mounted at 180°: the mainline pipeline does not compensate, the picture comes out upside
        # down. hflip+vflip = 180° rotation.
        sub=$(media-ctl -d "$m" -e "$s")   # /dev/v4l-subdevN node of the sensor
        [ -n "$sub" ] && command -v v4l2-ctl >/dev/null 2>&1 &&
            v4l2-ctl -d "$sub" --set-ctrl horizontal_flip=1,vertical_flip=1 2>/dev/null &&
            echo "camera orientation: h+v flip (sensor at 180°)"
        return 0
    done
}
pipeline || echo "camera pipeline: setup failed (the firmware will retry)"
echo "starting $BIN"
cd "$DIR"
exec "$BIN"
