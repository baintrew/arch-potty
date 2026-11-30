#!/usr/bin/env bash
# postStartCommand: launch the browser desktop (desktop.sh) in the background,
# detached from this short-lived lifecycle command, and say where to find it.
set -u
cd "$(dirname "$0")/.."

if ! pgrep -u "$(id -u)" -f '[.]devcontainer/desktop.sh' >/dev/null; then
	mkdir -p /tmp/arch-potty-desktop
	setsid -f bash .devcontainer/desktop.sh >/tmp/arch-potty-desktop/desktop.log 2>&1 </dev/null
fi

# wait for the noVNC web server to come up
for _ in $(seq 60); do
	if (exec 3<>/dev/tcp/127.0.0.1/6080) 2>/dev/null; then
		break
	fi
	sleep 0.5
done

if [ -n "${CODESPACE_NAME:-}" ]; then
	url="https://${CODESPACE_NAME}-6080.${GITHUB_CODESPACES_PORT_FORWARDING_DOMAIN:-app.github.dev}/"
else
	url="http://localhost:6080/"
fi
echo "arch-potty is running in a headless Wayland desktop: $url"
