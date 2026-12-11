# `dwck` — dock for dwl

`dwck` is a suckless-inspired dock, though it is not maintained by the core suckless team.
---

## Full dwl support.

## Build & Install (Fedora)

```sh
sudo dnf install wayland-devel wayland-protocols-devel wlr-protocols-devel cairo-devel fontconfig-devel libpng-devel librsvg2-devel
make
make test
sudo make PREFIX=/usr install
```

Toggle visibility anytime via `SIGUSR1` (bound to `Super + b` in `dwl`):

```sh
pkill -USR1 -x dwck
```

---

## License

Licensed under the **ISC License** ([LICENSE](./LICENSE)); no code is copied or derived from `dwl` or other copyleft projects. Wayland protocol bindings are generated from the installed XML specifications and retain their generated upstream permissive copyright and license notices.
