# `dwck` — Suckless 60/120Hz Physics-Animated Wayland Dock

`dwck` is a zero-bloat, clean-room **ISC-licensed** Wayland dock written in strict C99 for `dwl` v0.9 (`wlroots-0.20`) and any compositor supporting `wlr-layer-shell-unstable-v1` + `wlr-foreign-toplevel-management-unstable-v1`.

---

## Features

- **Pure Suckless Compile-Time Config:** All visual styling lives in `theme.def.h` -> `theme.h`; all behavior, pinned apps, and physics parameters live in `config.def.h` -> `config.h`. Zero external config files or runtime bloat.
- **60/120Hz Vsync Physics & 0% Idle CPU:**
  - Smooth Gaussian magnification (`s = 1 + (max_scale - 1) * exp(-d^2 / (2 * sigma^2))`) expanding dock width and shifting neighbors dynamically.
  - Damped spring/sine launch & urgent bounce (`y = -A * exp(-lambda * t) * |sin(omega * t)|`) stopping early when the launched `foreign-toplevel` window maps.
  - Driven strictly by `wl_surface_frame` callbacks; requests zero frame callbacks and blocks indefinitely in `poll()` when idle (`0.0%` idle CPU).
- **Dynamic Click-Through Headroom:** Generous `ARGB8888` `wl_shm` double-buffered layer surface (`OVERLAY` layer) with dynamic `wl_region` pointer input masking so transparent pixels outside the dock box (and active right-click menu) pass clicks straight through to `dwl` windows.
- **Three Dock Sections:** Pinned apps | Separator | Running unpinned `foreign-toplevel` apps | Separator | Minimized windows & `rofi-hub appgrid` launcher button.
- **Native Cairo Context Menu & Tooltips:** Tokyo Night+ hover tooltips, `INDICATOR_NONE` / `INDICATOR_DOT` / `INDICATOR_PILL` / `INDICATOR_LINE` running indicators, right-click popup (`New Window`, `Focus / Minimize`, `Close Window`), and `SIGUSR1` visibility toggle.
- **SVG + PNG FreeDesktop Icon Engine:** Resolves `.desktop` entries and icon themes (`Papirus-Dark`, `Adwaita`, `hicolor`) across both SVG (`librsvg-2.0`) and PNG (`libpng`) with cached Cairo `ARGB32` surfaces.

---

## Build & Install (Fedora)

```sh
# Optional (if building against compile-time librsvg headers instead of runtime librsvg-2.so.2):
sudo dnf install wayland-devel wayland-protocols-devel wlr-protocols-devel cairo-devel fontconfig-devel libpng-devel librsvg2-devel

# Build release binary
make

# Build & run ASan + UBSan + LSan sanitizer test suite
make test

# Install (use PREFIX=/usr on Fedora GDM or default /usr/local)
sudo make PREFIX=/usr install
```

Toggle visibility anytime via `SIGUSR1` (bound to `Super + b` in `dwl`):

```sh
pkill -USR1 -x dwck
```

---

## License

The clean-room C99 implementation is licensed under the **ISC License** ([LICENSE](./LICENSE)); no code is copied or derived from `dwl` or other copyleft projects. Wayland protocol bindings are generated from the installed XML specifications and retain their generated upstream permissive copyright and license notices.
