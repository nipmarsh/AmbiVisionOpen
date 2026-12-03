#!/bin/sh
# Hardware diagnostic of the AmbiVision Pro under mainline Armbian (run on the device, over SSH):
#   sudo ambi-hwcheck.sh            -> report /home/lufa/hwcheck-<date>.txt
#   sudo ambi-hwcheck.sh --no-ir    -> without the interactive IR test
# Checks: loaded overlays, camera (media-ctl, v4l2-ctl, capture of 30 pictures 640x480 + frame rate),
# IR (evtest/ir-keytable), microphone (arecord 3 s), front LEDs, Wi-Fi, Bluetooth.
# Changes nothing durable (media-ctl pipeline formats reset at the next boot; LEDs restored).
# Stop the firmware first for the camera test: sudo systemctl stop ambivision
set -u
NO_IR=0
[ "${1:-}" = "--no-ir" ] && NO_IR=1
[ "$(id -u)" = 0 ] || { echo "Run with sudo (register access, evtest, LEDs)"; exit 1; }
STAMP=$(date +%Y%m%d-%H%M%S)
OUT_DIR=/home/lufa
[ -d "$OUT_DIR" ] || OUT_DIR=/root
OUT="$OUT_DIR/hwcheck-$STAMP.txt"
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
log() { printf '%s\n' "$*" | tee -a "$OUT"; }
run() { # run <title> <command...>: runs and logs (exit code included)
    t="$1"; shift
    printf '\n===== %s\n$ %s\n' "$t" "$*" >> "$OUT"
    "$@" >> "$OUT" 2>&1
    rc=$?
    printf '[code %s]\n' "$rc" >> "$OUT"
    return $rc
}
have() { command -v "$1" >/dev/null 2>&1; }
: > "$OUT"
RESULT=""
verdict() { RESULT="$RESULT
$1"; log "-> $1"; }

log "AmbiVision — hardware diagnostic ($STAMP)"
run "System" uname -a
run "Armbian version" cat /etc/armbian-release
run "Kernel command line" cat /proc/cmdline
run "Model (device tree)" sh -c 'tr -d "\0" < /proc/device-tree/model; echo'
run "Declared overlays (armbianEnv.txt)" grep -E '^(overlays|user_overlays|overlay_prefix)=' /boot/armbianEnv.txt

# ---- Overlays actually applied: look for their nodes in the live device tree
log ""
log "## Overlays"
DT=/proc/device-tree
if [ -d "$DT/soc/i2c@1c2b400/camera@3c" ]; then verdict "OK   camera overlay (i2c2/camera@3c present)"
else verdict "FAIL camera overlay missing from the device tree (did U-Boot refuse the overlays? see the serial console)"; fi
[ -d "$DT/soc/serial@1c28400/bluetooth" ] && verdict "OK   Bluetooth overlay" || verdict "FAIL Bluetooth overlay missing"
[ "$(tr -d '\0' < "$DT/soc/ir@1f02000/status" 2>/dev/null)" = okay ] && verdict "OK   IR overlay" || verdict "FAIL IR overlay missing"
[ "$(tr -d '\0' < "$DT/soc/codec@1c22c00/status" 2>/dev/null)" = okay ] && verdict "OK   audio overlay" || verdict "FAIL audio overlay missing"

run "filtered dmesg" sh -c "dmesg | grep -iE 'ov5640|sun6i-csi|csi|i2c|cam-|regulator|sunxi-ir|sunxi-cir|rc rc|brcmf|bluetooth|hci|bcm|codec|snd|leds|overlay|deferred|probe|error|fail' | tail -n 300"
run "Deferred probes" sh -c 'cat /sys/kernel/debug/devices_deferred 2>/dev/null || (mount -t debugfs none /sys/kernel/debug 2>/dev/null; cat /sys/kernel/debug/devices_deferred)'
run "Loaded modules (media, IR, BT, sound)" sh -c "lsmod | grep -iE 'ov5640|sun6i|v4l2|videobuf|sunxi_cir|rc_|ir_|bluetooth|hci|btbcm|rfcomm|brcm|snd' || true"
run "Camera regulators" sh -c 'for r in /sys/class/regulator/regulator.*; do n=$(cat $r/name); case $n in cam-*) echo "$n: $(cat $r/state 2>/dev/null) $(cat $r/microvolts 2>/dev/null)µV users=$(cat $r/num_users)";; esac; done'
run "CSI clocks" sh -c 'grep -iE "csi" /sys/kernel/debug/clk/clk_summary 2>/dev/null || echo "debugfs clk unavailable"'
run "I2C buses" sh -c 'ls -l /sys/bus/i2c/devices/; i2cdetect -l 2>/dev/null'

# ---- Camera
log ""
log "## Camera"
MEDIA=""
for m in /dev/media*; do
    [ -e "$m" ] || continue
    if media-ctl -d "$m" -p 2>/dev/null | grep -qi 'sun6i-csi\|ov5640'; then MEDIA=$m; break; fi
done
if [ -z "$MEDIA" ]; then
    verdict "FAIL no sun6i-csi/ov5640 media graph (driver not probed: see dmesg, I2C 0x3c, MCLK, PD14 power)"
else
    run "media-ctl -p (before setup)" media-ctl -d "$MEDIA" -p
    SENSOR=$(media-ctl -d "$MEDIA" -p 2>/dev/null | sed -n 's/.*entity [0-9]*: \(ov5640 [0-9a-f-]*\).*/\1/p' | head -n1)
    BRIDGE=$(media-ctl -d "$MEDIA" -p 2>/dev/null | sed -n 's/.*entity [0-9]*: \(sun6i-csi-bridge\).*/\1/p' | head -n1)
    VIDEO=$(media-ctl -d "$MEDIA" -e sun6i-csi-capture 2>/dev/null || true)
    [ -n "$VIDEO" ] || VIDEO=$(media-ctl -d "$MEDIA" -p 2>/dev/null | sed -n 's/.*device node name \(\/dev\/video[0-9]*\).*/\1/p' | head -n1)
    log "graph: $MEDIA, sensor \"$SENSOR\", bridge \"$BRIDGE\", capture $VIDEO"
    if [ -n "$SENSOR" ]; then
        verdict "OK   ov5640 sensor probed ($SENSOR)"
        # Pipeline: sensor (pad 0) -> CSI bridge (pad 0 input, pad 1 output) -> video. 8-bit parallel format.
        run "Active links" media-ctl -d "$MEDIA" -l "'$SENSOR':0 -> '$BRIDGE':0[1]"
        run "Sensor format" media-ctl -d "$MEDIA" --set-v4l2 "'$SENSOR':0[fmt:YUYV8_2X8/640x480@1/30 field:none]"
        [ -n "$BRIDGE" ] && run "CSI bridge format" media-ctl -d "$MEDIA" --set-v4l2 "'$BRIDGE':0[fmt:YUYV8_2X8/640x480 field:none]"
        run "media-ctl -p (after setup)" media-ctl -d "$MEDIA" -p
        SUBDEV=$(media-ctl -d "$MEDIA" -e "$SENSOR" 2>/dev/null)
        [ -n "$SUBDEV" ] && run "Sensor controls ($SUBDEV)" v4l2-ctl -d "$SUBDEV" --list-ctrls-menus
    else
        verdict "FAIL ov5640 sensor missing from the graph"
    fi
    if [ -n "$VIDEO" ]; then
        run "V4L2 devices" v4l2-ctl --list-devices
        run "Formats ($VIDEO)" v4l2-ctl -d "$VIDEO" --list-formats-ext
        run "Controls ($VIDEO)" v4l2-ctl -d "$VIDEO" --list-ctrls-menus
        run "Stream parameters" v4l2-ctl -d "$VIDEO" --get-parm
        # Capture: YU12 (planar YUV420, what the firmware uses), 640x480, 30 pictures
        F="$TMP/cap.yuv"
        T0=$(date +%s%N)
        if run "Capture of 30 YU12 640x480 pictures" v4l2-ctl -d "$VIDEO" --set-fmt-video=width=640,height=480,pixelformat=YU12 \
               --stream-mmap=4 --stream-skip=5 --stream-count=30 --stream-to="$F" --verbose; then
            T1=$(date +%s%N)
            SZ=$(stat -c %s "$F" 2>/dev/null || echo 0)
            N=$((SZ / (640 * 480 * 3 / 2)))
            MS=$(((T1 - T0) / 1000000))
            log "pictures received: $N (file $SZ bytes), duration $MS ms (including 5 skipped pictures and the open)"
            # Real frame rate: interval of the driver timestamps ("ts:" lines of --verbose)
            FPS=$(grep -o 'ts: [0-9.]*' "$OUT" | tail -n 30 | awk '{t[NR]=$2} END{if(NR>1) printf "%.2f", (NR-1)/(t[NR]-t[1]); else print "?"}')
            log "measured frame rate (driver timestamps): $FPS fps"
            # Plausibility check: mean luminance and standard deviation of the 1st picture (Y)
            head -c $((640 * 480)) "$F" | od -An -v -tu1 -w640 2>/dev/null | awk '{for(i=1;i<=NF;i++){s+=$i;q+=$i*$i;n++}} END{m=s/n; printf "Y luminance: mean %.1f, standard deviation %.1f (constant 0/255 = no signal)\n", m, sqrt(q/n-m*m)}' | tee -a "$OUT"
            cp "$F" "$OUT_DIR/hwcheck-$STAMP-640x480.yu12" 2>/dev/null && log "raw pictures: $OUT_DIR/hwcheck-$STAMP-640x480.yu12 (ffmpeg -f rawvideo -pix_fmt yuv420p -s 640x480 -i ... img%02d.png)"
            [ "$N" -ge 30 ] && verdict "OK   capture of 30 pictures ($FPS fps)" || verdict "FAIL incomplete capture ($N pictures)"
        else
            verdict "FAIL capture (if \"Broken pipe\"/timeout: vsync/hsync/pclk polarities of the overlay; if EPIPE at STREAMON: media-ctl formats)"
        fi
        # Register access (CONFIG_VIDEO_ADV_DEBUG): read the id 0x300A/0x300B = 0x56 0x40
        [ -n "${SUBDEV:-}" ] && run "Register read 0x300A (ADV_DEBUG, often missing)" v4l2-dbg -d "$SUBDEV" -g 0x300a
    else
        verdict "FAIL no sun6i-csi video node"
    fi
fi
# Register access fallback without ADV_DEBUG: forced raw I2C (i2c-dev, address 0x3c on i2c-2), id read
I2CBUS=$(ls -d /sys/bus/i2c/devices/i2c-*/ 2>/dev/null | while read d; do [ -e "$d/of_node" ] && [ "$(basename "$(readlink -f "$d/of_node")")" = "i2c@1c2b400" ] && basename "$d"; done | head -n1)
if [ -n "$I2CBUS" ] && have i2ctransfer; then
    B=${I2CBUS#i2c-}
    run "Sensor id over raw I2C (expected 0x56 0x40; sensor powered only while streaming)" i2ctransfer -f -y "$B" w2@0x3c 0x30 0x0a r2
fi

# ---- IR
log ""
log "## Infrared"
IRDEV=""
for e in /sys/class/input/event*; do
    [ "$(cat "$e/device/name" 2>/dev/null)" = "sunxi-ir" ] && IRDEV=/dev/input/$(basename "$e")
done
if [ -z "$IRDEV" ]; then
    verdict "FAIL \"sunxi-ir\" input not found"
else
    verdict "OK   IR receiver $IRDEV (name \"sunxi-ir\": compatible with the firmware)"
    run "ir-keytable" ir-keytable
    if [ "$NO_IR" = 0 ] && [ -t 0 ]; then
        log ">>> Press a few keys of the IR remote for 8 s..."
        run "evtest 8 s" timeout 8 evtest "$IRDEV"
        grep -q 'Event: time.*\(EV_MSC\|EV_KEY\)' "$OUT" && verdict "OK   IR codes received" || verdict "?    no IR code (protocol? ir-keytable -p all -t)"
    else
        log "(interactive IR test skipped)"
    fi
fi

# ---- Microphone
log ""
log "## Microphone (H3 codec)"
run "Sound cards" sh -c 'cat /proc/asound/cards; arecord -l'
CARD=$(awk '/H3 Audio Codec|sun4i-codec|Codec/ {print $1; exit}' /proc/asound/cards)
if [ -n "$CARD" ]; then
    run "Mixer" amixer -c "$CARD" contents
    # Microphone path: MIC1 -> ADC (control names of the sun8i-codec-analog driver)
    amixer -c "$CARD" -q sset 'Mic1' cap 2>/dev/null
    amixer -c "$CARD" -q sset 'Mic1 Boost' 50% 2>/dev/null
    amixer -c "$CARD" -q sset 'ADC Gain' 80% 2>/dev/null
    amixer -c "$CARD" -q sset 'ADC' 80% 2>/dev/null
    W="$TMP/mic.wav"
    if run "arecord 3 s" arecord -D "plughw:$CARD,0" -f S16_LE -r 44100 -c 1 -d 3 "$W"; then
        # Level: RMS and peak of the samples (44-byte WAV header skipped)
        tail -c +45 "$W" | od -An -v -td2 -w2 | awk '{v=$1; s+=v*v; if(v<0)v=-v; if(v>p)p=v; n++} END{if(n) printf "samples %d, RMS %.1f, peak %d / 32767\n", n, sqrt(s/n), p}' | tee -a "$OUT"
        cp "$W" "$OUT_DIR/hwcheck-$STAMP-micro.wav" 2>/dev/null
        verdict "OK   microphone recording (check RMS > a few tens while talking)"
    else
        verdict "FAIL arecord"
    fi
else
    verdict "FAIL audio codec missing"
fi

# ---- Front LEDs
log ""
log "## Front LEDs"
for l in green_led red_led; do
    if [ -d /sys/class/leds/$l ]; then
        b=$(cat /sys/class/leds/$l/brightness)
        echo 1 > /sys/class/leds/$l/brightness; sleep 1; echo 0 > /sys/class/leds/$l/brightness; sleep 0.5
        echo "$b" > /sys/class/leds/$l/brightness
        verdict "OK   /sys/class/leds/$l (state $b; lit for 1 s: check by eye)"
    else
        verdict "FAIL /sys/class/leds/$l missing"
    fi
done
run "LEDs present" ls /sys/class/leds

# ---- Wi-Fi / Bluetooth
log ""
log "## Wi-Fi / Bluetooth"
run "Interfaces" ip -br addr
run "Wi-Fi (iw)" iw dev
have nmcli && run "NetworkManager" nmcli -f DEVICE,TYPE,STATE,CONNECTION dev
ip link show wlan0 >/dev/null 2>&1 && verdict "OK   wlan0 (brcmfmac)" || verdict "FAIL wlan0 missing"
run "rfkill" rfkill list
run "Bluetooth" sh -c 'hciconfig -a 2>/dev/null || btmgmt info'
if [ -d /sys/class/bluetooth/hci0 ]; then
    verdict "OK   hci0 (BCM43430A1 via UART1)"
    run "Bluetooth scan 10 s (the MagicLink must appear)" timeout 12 bluetoothctl --timeout 10 scan on
    have rfcomm && verdict "OK   rfcomm tool present" || verdict "FAIL rfcomm tool missing (the firmware needs it)"
else
    verdict "FAIL hci0 missing (BT overlay, brcm/BCM43430A1.hcd firmware, pins PA10/PA20/PL2)"
fi
run "SoC temperature" sh -c 'for z in /sys/class/thermal/thermal_zone*/temp; do echo "$z: $(( $(cat $z) / 1000 )) °C"; done'

log ""
log "===== SUMMARY$RESULT"
chown 1000:1000 "$OUT" "$OUT_DIR"/hwcheck-"$STAMP"* 2>/dev/null
echo ""
echo "Report: $OUT"
