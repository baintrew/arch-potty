#!/usr/bin/env bash
# Runs a headless Wayland desktop with arch-potty in it, viewable from a web
# browser:
#
#   sway         a Wayland compositor with no real screen ("headless")
#                and software rendering; arch-potty is its only client
#   wayvnc       shares sway's screen as a VNC server on 127.0.0.1:5900
#   websockify   serves the noVNC web client on port 6080 and bridges its
#                WebSocket connection to the VNC server
#
# Codespaces forwards port 6080, so the desktop shows up in your browser.
# Logs go to /tmp/arch-potty-desktop/.
set -u
cd "$(dirname "$0")/.."

export XDG_RUNTIME_DIR="/tmp/xdg-runtime-$(id -u)"
mkdir -p "$XDG_RUNTIME_DIR" && chmod 700 "$XDG_RUNTIME_DIR"
rm -f "$XDG_RUNTIME_DIR"/wayland-* # stale sockets from a previous run
LOGS=/tmp/arch-potty-desktop
mkdir -p "$LOGS"

# 1. the compositor
WLR_BACKENDS=headless WLR_LIBINPUT_NO_DEVICES=1 WLR_RENDERER=pixman \
	sway --config .devcontainer/sway.conf >"$LOGS/sway.log" 2>&1 &
socket=""
for _ in $(seq 100); do
	socket=$(find "$XDG_RUNTIME_DIR" -maxdepth 1 -type s -name 'wayland-*' -printf '%f\n' | head -n 1)
	[ -n "$socket" ] && break
	sleep 0.1
done
if [ -z "$socket" ]; then
	echo "sway didn't start, see $LOGS/sway.log" >&2
	exit 1
fi
export WAYLAND_DISPLAY="$socket"

# 2. VNC server + browser client
wayvnc --output=HEADLESS-1 127.0.0.1 5900 >"$LOGS/wayvnc.log" 2>&1 &
web=/tmp/arch-potty-novnc
rm -rf "$web" && mkdir -p "$web"
cp -rs /usr/share/novnc/. "$web/"
rm -f "$web/index.html" "$web/package.json"
echo '{ "version": "packaged" }' >"$web/package.json" # noVNC asks for it
cat >"$web/index.html" <<'EOF'
<!DOCTYPE html>
<meta charset="utf-8">
<title>arch-potty</title>
<meta http-equiv="refresh" content="0; url=vnc.html?autoconnect=1&amp;resize=scale&amp;reconnect=1&amp;show_dot=1">
EOF
websockify --web "$web" 6080 127.0.0.1:5900 >"$LOGS/novnc.log" 2>&1 &

# 3. arch-potty itself. Quit it with Q and it is rebuilt and restarted, so
#    you can edit the code and see the result without leaving the browser.
while true; do
	if make -s >>"$LOGS/build.log" 2>&1; then
		./arch-potty >>"$LOGS/arch-potty.log" 2>&1
	fi
	sleep 1
done
