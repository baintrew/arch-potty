# Everything needed to build arch-potty, plus a headless Wayland desktop that
# can be watched from a web browser: sway (compositor), wayvnc (VNC server
# for wlroots compositors) and noVNC + websockify (VNC client in a web page).
FROM mcr.microsoft.com/devcontainers/base:ubuntu-24.04

RUN apt-get update \
	&& DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
		build-essential pkg-config \
		libwayland-dev wayland-protocols libxkbcommon-dev \
		sway wayvnc novnc websockify \
	&& apt-get clean \
	&& rm -rf /var/lib/apt/lists/*
