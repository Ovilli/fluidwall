# Shared by the session tests. Everything runs on private displays, buses and settings.
set -u
SRC=$(cd "$(dirname "$0")/.." && pwd); BIN=$(realpath "${1:?usage: $0 path/to/fluidwall}")
T=$(mktemp -d); cd "$T"
export FLUIDWALL_SOFTWARE=1 LIBGL_ALWAYS_SOFTWARE=1 FLUIDWALL_DATA=$SRC/data HOME=$T XDG_CONFIG_HOME=$T/cfg XDG_CACHE_HOME=$T/cache
export GSETTINGS_BACKEND=keyfile XDG_RUNTIME_DIR=$T/run; mkdir -p cfg/fluidwall cache; mkdir -m700 run
export LANG=C.UTF-8 LC_ALL=C.UTF-8
unset XDG_SESSION_ID WAYLAND_DISPLAY DISPLAY SWAYSOCK
CONF=$T/cfg/fluidwall/config.ini FAILED=0 PIDS=()
trap 'kill "${PIDS[@]}" 2>/dev/null; cd /; rm -rf "$T"' EXIT
bg() { "$@" <&0 & PIDS+=($!); LAST=$!; }
ok() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1   [$2] last difference: $(cat diff 2>/dev/null)"; FAILED=1; fi; }
alive() { kill -0 "$P" 2>/dev/null; }
until_true() { for _ in $(seq "$1"); do eval "$2" && return 0; sleep .1; done; return 1; }   # tenths of a second
ticks() { awk '{print $14+$15}' "/proc/$P/stat"; }
switches() { awk '/^voluntary/{print $2}' "/proc/$P/status"; }
resting() { local a=$(ticks) b=$(switches); sleep .7; [ $(($(ticks)-a)) = 0 ] && [ $(($(switches)-b)) -le 2 ]; }
# mean difference per byte of two pictures, times 100
differ() { python3 -c "
import subprocess,sys
r=lambda f:subprocess.run(['ffmpeg','-v','error','-i',f,'-f','rawvideo','-pix_fmt','rgb24','-vf','scale=320:-1','-'],capture_output=True).stdout
a,b=r('$1'),r('$2')
print(int(100*sum(abs(x-y) for x,y in zip(a,b))/max(len(a),1)) if len(a)==len(b)>0 else 99999)" | tee diff; }
picture() { ffmpeg -v error -y -f lavfi -i "$2" -frames:v 1 "$1"; }
start() { DBUS_SYSTEM_BUS_ADDRESS=${FAKE_BUS:-unix:path=/nonexistent} "$BIN" "$@" 2>>log & P=$!; PIDS+=($P); }
finish() { [ $FAILED = 0 ] && echo PASSED || { echo "--- log"; cat log; echo FAILED; }; exit $FAILED; }
