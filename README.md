# arch-potty

> *"Have Claude generate a porta potty but the door has arch Linux emblem on the
> door. Have perspective converge right to left. Station point slightly off
> center to the right. Try a 50mm lens. lol I'm curious"*

So Claude did. This is a **native Wayland client written in plain C** that draws
exactly that: a porta potty with the Arch Linux emblem on its door, in true
two-point perspective, through a 50 mm lens.

There's no GPU, no GUI toolkit and no image files. Every pixel comes from a small
software 3D renderer, and the window is driven directly by the Wayland protocol.

**Try it without installing anything:**
[**play with it in your browser**](https://baintrew.github.io/arch-potty/)
(the same renderer compiled to WebAssembly), or run the real Wayland client
in a cloud dev environment:

[![Open in GitHub Codespaces](https://github.com/codespaces/badge.svg)](https://codespaces.new/baintrew/arch-potty?quickstart=1)

![The Arch Linux porta potty](docs/arch-potty.png)

## The prompt, in code

| The prompt said | What the program does |
| --- | --- |
| a porta potty | A 3D model of a standard unit (1.12 × 1.20 × 2.3 m): a moulded base, ribbed side walls, an overhanging white roof dome, a vent stack, louvres, hinges, a handle, and an *occupied* indicator. Someone is in there compiling a kernel. |
| Arch Linux emblem on the door | The emblem's outline (Bézier curves) is mapped onto the door's plane in 3D. That way it is in perspective too, instead of being a flat sticker on the screen. |
| perspective converges right to left | The potty is turned 30°. The door's top and bottom edges converge on a vanishing point to the left, 86.6 mm left of center on the sensor (far outside the frame). The side wall recedes towards a second vanishing point on the right. |
| station point slightly off center to the right | The station point (the viewer's eye) is 0.45 m right of the potty's center, 8.5 m back, at an eye level of 1.5 m. The center of vision therefore lands just right of the potty. |
| a 50 mm lens | A pinhole camera with a 50 mm focal length on a 36 × 24 mm full-frame sensor: 39.6° × 27.0° field of view. The camera is level, so verticals stay vertical, which is what makes it *two*-point perspective. |

Press **G** to see the construction: the horizon line at eye level, the center of
vision, the edges converging on their vanishing points, and a plan view of the
classic two-point setup. In the plan, lines from the station point parallel to
the potty's walls hit the picture plane at the vanishing points.

![Perspective guides](docs/arch-potty-guides.png)

Press **V** for a dolly zoom (the "Vertigo effect"). The lens goes from 24 mm to
135 mm while the station point moves to keep the potty the same size. It shows
that perspective comes from *where you stand*, not from the lens:

![Dolly zoom](docs/dolly-zoom.webp)

## Building and running

You need a C compiler, `make`, `pkg-config`, and the Wayland and xkbcommon
development files:

```sh
# Arch (btw)
sudo pacman -S --needed base-devel wayland wayland-protocols libxkbcommon
# Debian / Ubuntu
sudo apt install build-essential pkg-config libwayland-dev wayland-protocols libxkbcommon-dev
# Fedora
sudo dnf install gcc make pkgconf-pkg-config wayland-devel wayland-protocols-devel libxkbcommon-devel
```

```sh
make
./arch-potty            # or ./arch-potty --guides
```

It runs on any Wayland compositor (GNOME, KDE Plasma, Sway, Hyprland, Weston...).
It has been tested headless under Sway and Weston, and builds on Arch,
Debian 12 and Ubuntu 24.04 with GCC and Clang.

**No Wayland handy?** The snapshot tool renders the same scene straight to an
image and needs nothing but libc:

```sh
make snapshot
./arch-potty-snapshot -o potty.png --guides --focal 24 --dist 4.1
./arch-potty-snapshot --help
```

### In a browser

**The WebAssembly version** lives at <https://baintrew.github.io/arch-potty/>.
It's the same renderer with [`web/web.c`](web/web.c) standing in for the
Wayland code: a `<canvas>` plays the part of the `wl_surface`, and
`requestAnimationFrame` plays the part of `wl_surface.frame`. It's rebuilt and
republished by GitHub Pages on every push (`make web` builds it locally if you
have [Emscripten](https://emscripten.org)).

**The real Wayland client** runs in GitHub Codespaces. Click the
*Open in GitHub Codespaces* button above. The dev container in
[`.devcontainer/`](.devcontainer) builds the app and starts a headless Sway
compositor with arch-potty in it. It streams that desktop to your browser
through wayvnc and noVNC on port 6080, which opens in a preview tab. Click
into the desktop once so it gets your keyboard. To try your own changes, edit
the code and press `Q` in the app: it gets rebuilt and restarted.

Things to know about Codespaces:

- **You pay for running time, not for visitors.** It counts against your
  monthly free quota the whole time it runs, whether or not anyone looks at it.
  A personal account gets 120 core-hours a month, and this uses the smallest
  2-core machine, so that's 2 core-hours per hour, or about 60 hours a month.
- **It doesn't stay up.** A codespace stops after 30 minutes without anyone
  typing in it (you can raise that to 4 hours). It also stops after 12 hours no
  matter what. So it's for trying things, not for hosting. The browser version
  above is the one that stays up.
- To show someone else the desktop, make port 6080 *Public* in the Ports tab.
  Anyone with the link can then watch and press keys, but the Sway config has
  no key bindings, so all they can control is the potty. Stop the codespace
  when you're done, and it stops counting.

### Controls

| Key | Action |
| --- | --- |
| `G` | toggle the perspective guides |
| `←` `→` (hold) | move the station point left / right |
| `↑` `↓` (hold) | raise / lower the eye level |
| `[` `]` (hold) | turn the potty (try 0° for one-point perspective) |
| `+` `-` / mouse wheel | change lens: 14, 20, 24, 28, 35, 50, 85, 105, 135, 200 mm |
| `V` | dolly zoom |
| `F` | fullscreen |
| `S` | save a PNG screenshot |
| `R` | reset to the prompt's settings |
| `Q` / `Esc` | quit |
| drag with the mouse | move the window |

## A tour of the Wayland parts

*What is Wayland?* It's the protocol that Linux desktops use to put windows on
the screen, the successor to X11. A program (the **client**) talks to the
**compositor** (GNOME Shell, KWin, Sway, ...) over a Unix socket. The client
renders its own pixels into a buffer and hands it over; the compositor combines
everyone's buffers into the final image. There is no shared drawing API like
X11 had. "Draw a line" isn't a Wayland request. You bring your own pixels.

All the protocol code lives in [`src/main.c`](src/main.c), and it's commented
as a walkthrough. The objects it uses:

| Object | What it's for here |
| --- | --- |
| `wl_display`, `wl_registry` | connect, then learn which global interfaces the compositor offers and bind the ones we need |
| `wl_compositor` → `wl_surface` | a rectangle of pixels. It means nothing until it gets a *role* |
| `xdg_wm_base` → `xdg_surface` → `xdg_toplevel` | the "desktop window" role: title, app id, fullscreen, close, interactive move |
| `configure` / `ack_configure` | the compositor proposes a size and state, and we acknowledge before drawing a matching buffer |
| `wl_shm` → `wl_shm_pool` → `wl_buffer` | shared memory: we `mmap` a `memfd` and pass its file descriptor over the socket, so pixels are never copied |
| `attach` / `damage_buffer` / `commit` | surface state is double-buffered and applied atomically on commit |
| `wl_buffer.release` | when the compositor is done reading a buffer. We keep two and draw into whichever is free |
| `wl_surface.frame` | "now is a good time for the next frame": all animation is paced by these, and an idle window uses zero CPU |
| `wl_seat` → `wl_keyboard`, `wl_pointer` | input. Key codes are turned into symbols with **xkbcommon** using the compositor's keymap |
| `wl_surface.preferred_buffer_scale` | HiDPI: render 2× (or more) pixels when asked |
| `zxdg_decoration_manager_v1` | asks the compositor to draw a title bar. GNOME and Weston say no, so the window stays borderless and you drag it to move it |
| `wayland-cursor` | clients set their own cursor image, loaded from the XCursor theme |

Run it with `WAYLAND_DEBUG=1 ./arch-potty` to watch every message go by. This
is the start of a real session (lightly trimmed):

```
 -> wl_compositor#5.create_surface(new id wl_surface#3)
 -> xdg_wm_base#6.get_xdg_surface(new id xdg_surface#9, wl_surface#3)
 -> xdg_surface#9.get_toplevel(new id xdg_toplevel#10)
 -> xdg_toplevel#10.set_title("Arch Linux porta potty (I use Arch btw)")
 -> zxdg_decoration_manager_v1#7.get_toplevel_decoration(new id zxdg_toplevel_decoration_v1#11, xdg_toplevel#10)
 -> zxdg_toplevel_decoration_v1#11.set_mode(2)
 -> wl_surface#3.commit()                                  # empty commit: "please configure me"
xdg_toplevel#10.configure(0, 0, array[0])                  # 0x0 = "pick your own size"
zxdg_toplevel_decoration_v1#11.configure(2)                # server-side decorations: yes
xdg_surface#9.configure(3)
 -> xdg_surface#9.ack_configure(3)
 -> wl_shm#4.create_pool(new id wl_shm_pool#12, fd 5, 3840000)
 -> wl_shm_pool#12.create_buffer(new id wl_buffer#13, 0, 1200, 800, 4800, 1)
 -> wl_surface#3.attach(wl_buffer#13, 0, 0)
 -> wl_surface#3.damage_buffer(0, 0, 2147483647, 2147483647)
 -> wl_surface#3.frame(new id wl_callback#14)
 -> wl_surface#3.commit()                                  # the potty appears
wl_callback#14.done(89560236)                              # ready for the next frame
```

Note that `wayland-scanner` generates the xdg-shell and xdg-decoration code at
build time from the XML protocol descriptions shipped in `wayland-protocols`
(see the [`Makefile`](Makefile)). Every Wayland protocol works this way.

**Ideas for things to add:** fractional scaling (`wp_fractional_scale_v1` +
`wp_viewporter`), client-side decorations with libdecor, the
`wp_cursor_shape_v1` protocol instead of `wayland-cursor`, a poll-based event
loop with timers, or swapping the software renderer for EGL + OpenGL ES.

## How the picture is made

- [`src/scene.c`](src/scene.c) is a tiny 3D scene: the potty model, a pinhole
  camera (`x = cx + f·X/Z`), a sun with soft ground shadows, per-pixel shading
  for the ribbed walls, and the guides overlay. It uses the painter's algorithm:
  the sky, trees and grass are shaded per pixel (on all CPU cores), then the
  potty's back-face-culled polygons are drawn back to front. A gentle cos⁴
  vignette is applied at the end, as a real 50 mm lens would show.
- [`src/canvas.c`](src/canvas.c) is the rasteriser. It fills polygons with exact
  horizontal coverage and 16 sub-scanlines for smooth anti-aliasing, blends in
  linear light, and dithers down to 8-bit sRGB.
- [`src/font.c`](src/font.c) is a 4×6-grid stroke font for the labels, and
  [`src/arch_logo.c`](src/arch_logo.c) holds the emblem's Bézier outline.
- [`src/shm.c`](src/shm.c) creates the shared memory and [`src/png.c`](src/png.c)
  writes screenshots (a valid PNG without zlib, thanks to "stored" deflate
  blocks).
- [`web/`](web) is the browser front end: [`web/web.c`](web/web.c) is the
  WebAssembly counterpart of `main.c`, and [`web/index.html`](web/index.html)
  draws its frames into a `<canvas>` and forwards keys and drags.

## Credits

Written by Claude (via GitHub Copilot) from the prompt above.

The Arch Linux emblem outline is adapted from [Simple Icons](https://simpleicons.org)
(CC0). "Arch Linux" and the Arch Linux logo are trademarks of their respective
owners. This is an unofficial, non-commercial fan project and isn't affiliated
with Arch Linux. The code is under the [MIT license](LICENSE).
