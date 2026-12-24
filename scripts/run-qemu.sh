#!/bin/bash
# Boot the EwokOS Desk Protocol desktop in QEMU (aarch64, HVF on macOS).
# Uses only ewokos-desktop artefacts: build/deploy/root_aarch64-desk.img =
# original EwokOS rootfs + our overlay (/etc/init0.rd, /etc/display.json,
# /etc/desk.json, /drivers/deskd, /drivers/xdeskd, /bin/nsh, /bin/taskmgr,
# /bin/deskhold, /apps/*). No EwokOS source is changed.
#
#   ./scripts/run-qemu.sh              # resizable Cocoa window + LAN port forwards (2222->22, 8080->8080)
#   sudo ./scripts/run-qemu.sh --lan-bridge  # true independent LAN IP via macOS vmnet-bridged (en0)
#   ./scripts/run-qemu.sh --fullscreen # fit the guest to the display
#   ./scripts/run-qemu.sh --headless   # no window (screendump via monitor only)
#   SKIP_BUILD=1 ./scripts/run-qemu.sh # reuse existing image
#
# Health watchdog: within BOOT_TIMEOUT (45 s) the serial log must show
# "deskd: mounted /dev/desk" and must NOT show startx / read_fs failed /
# rescue shell. A boot that fails the check is killed and retried with a
# fresh QEMU process (-snapshot again), at most MAX_ATTEMPTS (3) times.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
EWOKOS_DIR="${EWOKOS_DIR:-${EWOKOS:-$ROOT/../ewokos}}"
IMG="${IMG:-$ROOT/build/deploy/root_aarch64-desk.img}"
KERNEL="${KERNEL:-$EWOKOS_DIR/porting.qemu/kernel/kernel8.img}"

if [ ! -f "$KERNEL" ]; then
  echo "error: EwokOS kernel not found at $KERNEL" >&2
  echo "Set EWOKOS_DIR=/path/to/your/ewokos (or KERNEL=/path/to/kernel8.img) and retry." >&2
  exit 1
fi

BOOT_TIMEOUT="${BOOT_TIMEOUT:-45}"
MAX_ATTEMPTS="${MAX_ATTEMPTS:-3}"

# Always keep zoom-to-fit=on (NSWindowStyleMaskResizable) enabled so clicking
# the macOS green fullscreen button or pressing Ctrl+Cmd+F NEVER hits QEMU's
# non-resizable fullscreen bug (which retains a 32 pt titlebar inset and causes
# a frozen duplicate EwokOS top menubar). On macOS, libqemu_cocoa_fix.dylib
# restores automatic 1:1 Retina windowed sizing on boot and resolution switches
# while preserving NSWindowStyleMaskResizable at all times.
COCOA="cocoa,show-cursor=on,zoom-to-fit=on"
DISPLAY_OPT="$COCOA"
AUDIO_OPT="-audiodev coreaudio,id=snd0 -device virtio-sound-device,audiodev=snd0"
NET_MODE="${NET_MODE:-user}"
HEADLESS=0
for a in "$@"; do
  case "$a" in
    --headless)
      HEADLESS=1
      DISPLAY_OPT=none
      AUDIO_OPT="-audiodev none,id=snd0 -device virtio-sound-device,audiodev=snd0"
      ;;
    --fullscreen)
      DISPLAY_OPT="$COCOA,full-screen=on"
      ;;
    --lan-bridge|--bridged)
      NET_MODE="bridged"
      ;;
  esac
done

# Configure QEMU networking for LAN accessibility:
# - Default (user mode, no sudo): binds hostfwd on 0.0.0.0 so any device on the
#   LAN can reach EwokOS via host LAN IP (SSH :2222 -> :22, HTTP :8080 -> :8080),
#   and EwokOS can reach all LAN/internet hosts outbound.
# - Bridged mode (--lan-bridge / NET_MODE=bridged, requires sudo on macOS):
#   attaches directly to the host's LAN interface via vmnet-bridged so EwokOS
#   obtains its own router DHCP IP on the LAN (true L2 peer).
SSH_FWD_PORT="${SSH_FWD_PORT:-2222}"
HTTP_FWD_PORT="${HTTP_FWD_PORT:-18080}"
pick_free_port() {
  local p="$1"
  local tries=0
  while [ "$tries" -lt 20 ]; do
    if ! lsof -nP -iTCP:"$p" -sTCP:LISTEN >/dev/null 2>&1; then
      echo "$p"
      return 0
    fi
    p=$((p + 1))
    tries=$((tries + 1))
  done
  echo ""
}
if [ "$NET_MODE" = "bridged" ]; then
  if [ "$(uname -s)" = "Darwin" ]; then
    if [ "$(id -u)" -ne 0 ]; then
      echo "error: macOS vmnet-bridged requires root privileges." >&2
      echo "Run: sudo ./scripts/run-qemu.sh --lan-bridge" >&2
      exit 1
    fi
    LAN_IFACE="${LAN_IFACE:-$(route -n get default 2>/dev/null | awk '/interface:/{print $2; exit}')}"
    LAN_IFACE="${LAN_IFACE:-en0}"
    NET_OPT="-netdev vmnet-bridged,id=net0,ifname=$LAN_IFACE -device virtio-net-device,netdev=net0"
    echo "run-qemu: LAN bridged mode on $LAN_IFACE (EwokOS will obtain an independent LAN IP via DHCP)"
  else
    NET_OPT="-netdev bridge,id=net0,br=${LAN_BRIDGE_BR:-br0} -device virtio-net-device,netdev=net0"
  fi
elif [ "$HEADLESS" = "1" ] && [ "${ENABLE_HOSTFWD:-0}" != "1" ]; then
  NET_OPT="-netdev user,id=net0 -device virtio-net-device,netdev=net0"
else
  HOST_LAN_IP="$(ipconfig getifaddr en0 2>/dev/null || ipconfig getifaddr en1 2>/dev/null || echo '127.0.0.1')"
  SSH_FWD_PORT="$(pick_free_port "$SSH_FWD_PORT")"
  HTTP_FWD_PORT="$(pick_free_port "$HTTP_FWD_PORT")"
  FWD_ARGS=""
  [ -n "$SSH_FWD_PORT" ] && FWD_ARGS="${FWD_ARGS},hostfwd=tcp:0.0.0.0:${SSH_FWD_PORT}-:22"
  [ -n "$HTTP_FWD_PORT" ] && FWD_ARGS="${FWD_ARGS},hostfwd=tcp:0.0.0.0:${HTTP_FWD_PORT}-:8080"
  NET_OPT="-netdev user,id=net0${FWD_ARGS} -device virtio-net-device,netdev=net0"
  echo "run-qemu: LAN port-forward active — ssh -p ${SSH_FWD_PORT:-none} root@${HOST_LAN_IP} (HTTP :${HTTP_FWD_PORT:-none} -> :8080)"
fi

COCOA_FIX_DYLIB=""
if [ "$DISPLAY_OPT" != "none" ] && [ "$(uname -s)" = "Darwin" ] && [ -f "$ROOT/scripts/qemu_cocoa_fix.m" ]; then
  _fix_out="$ROOT/build/host/libqemu_cocoa_fix.dylib"
  if [ ! -f "$_fix_out" ] || [ "$ROOT/scripts/qemu_cocoa_fix.m" -nt "$_fix_out" ]; then
    mkdir -p "$ROOT/build/host"
    if clang -shared -fobjc-arc -Wall -Wextra -Werror -framework Cocoa \
        "$ROOT/scripts/qemu_cocoa_fix.m" -o "$_fix_out" 2>/dev/null; then
      :
    else
      rm -f "$_fix_out"
    fi
  fi
  if [ -f "$_fix_out" ]; then
    COCOA_FIX_DYLIB="$_fix_out"
  fi
fi

if [ ! -f "$IMG" ]; then
  echo "missing $IMG — building it (make deploy-image)" >&2
  make -C "$ROOT" deploy-image
fi

# Separate sockets/log for an optional second (e.g. test) instance.
RUN_DIR="${DESK_RUN_DIR:-/tmp}"
SER="$RUN_DIR/desk_ser.sock"; MON="$RUN_DIR/desk_mon.sock"; QMP="$RUN_DIR/desk_qmp.sock"
SERIAL_LOG="$RUN_DIR/desk_serial.log"
QEMU_PID=""

cleanup() {
  if [ -n "$QEMU_PID" ] && kill -0 "$QEMU_PID" 2>/dev/null; then
    kill "$QEMU_PID" 2>/dev/null
    wait "$QEMU_PID" 2>/dev/null
  fi
  rm -f "$SER" "$MON" "$QMP"
}
trap 'cleanup; exit 130' INT TERM

spawn_qemu() {
  rm -f "$SER" "$MON" "$QMP" "$SERIAL_LOG"
  (
    if [ -n "$COCOA_FIX_DYLIB" ]; then
      export DYLD_INSERT_LIBRARIES="$COCOA_FIX_DYLIB"
    fi
    exec qemu-system-aarch64 \
     -M virt,highmem=on,gic-version=3,accel=hvf -cpu host -m 8192 -smp 4 \
     -chardev "socket,id=ser0,path=$SER,server=on,wait=off,logfile=$SERIAL_LOG" \
     -serial chardev:ser0 -monitor "unix:$MON,server=on,wait=off" \
     -qmp "unix:$QMP,server=on,wait=off" \
     -display "$DISPLAY_OPT" \
     -device ramfb \
     -kernel "$KERNEL" -snapshot \
     -drive file="$IMG",format=raw,id=blk0,if=none -device virtio-blk-device,drive=blk0 \
     $NET_OPT \
     -device virtio-tablet-device -device virtio-keyboard-device \
     $AUDIO_OPT
  ) 2> >(grep -v 'IMKCFRunLoopWakeUpReliable' >&2) &
  QEMU_PID=$!
}

# wait_boot_healthy <pid>: 0 = deskd mounted and no failure markers in 45 s.
wait_boot_healthy() {
  local pid="$1" deadline=$(( $(date +%s) + BOOT_TIMEOUT ))
  while [ "$(date +%s)" -lt "$deadline" ]; do
    if ! kill -0 "$pid" 2>/dev/null; then
      echo "watchdog: qemu exited during boot" >&2
      return 1
    fi
    if [ -f "$SERIAL_LOG" ]; then
      if grep -qE 'startx|read_fs failed|rescue shell' "$SERIAL_LOG"; then
        echo "watchdog: legacy X/startx or failure marker on serial:" >&2
        grep -nE 'startx|read_fs failed|rescue shell' "$SERIAL_LOG" | tail -3 >&2
        return 1
      fi
      if grep -q 'deskd: mounted /dev/desk' "$SERIAL_LOG"; then
        # settle a moment: make sure nothing failed right after mount
        sleep 2
        if grep -qE 'startx|read_fs failed|rescue shell' "$SERIAL_LOG"; then
          echo "watchdog: failure marker appeared after mount" >&2
          return 1
        fi
        return 0
      fi
    fi
    sleep 0.5
  done
  echo "watchdog: no 'deskd: mounted /dev/desk' on serial within ${BOOT_TIMEOUT}s" >&2
  return 1
}

attempt=1
while :; do
  echo "run-qemu: boot attempt $attempt/$MAX_ATTEMPTS (timeout ${BOOT_TIMEOUT}s)"
  spawn_qemu
  if wait_boot_healthy "$QEMU_PID"; then
    echo "run-qemu: healthy — deskd mounted /dev/desk, no startx/failure markers"
    break
  fi
  echo "run-qemu: boot attempt $attempt FAILED — killing qemu pid $QEMU_PID and retrying" >&2
  kill "$QEMU_PID" 2>/dev/null
  wait "$QEMU_PID" 2>/dev/null
  QEMU_PID=""
  if [ "$attempt" -ge "$MAX_ATTEMPTS" ]; then
    echo "run-qemu: giving up after $MAX_ATTEMPTS failed boot attempts; serial log: $SERIAL_LOG" >&2
    cleanup
    exit 1
  fi
  attempt=$((attempt + 1))
done

# Healthy boot: stay in the foreground for the lifetime of the desktop.
wait "$QEMU_PID"
rc=$?
QEMU_PID=""
rm -f "$SER" "$MON" "$QMP"
exit "$rc"
