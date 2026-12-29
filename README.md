<!-- SPDX-License-Identifier: MIT -->
# Synapse Background

[![License: MIT](https://img.shields.io/badge/license-MIT-blue)](LICENSE)
[![Status: Experimental](https://img.shields.io/badge/status-experimental-orange)](docs/arc42/src/11_technical_risks.adoc)

`synapse-background` (`0.1.0-alpha.2`, unreleased) is an experimental, zero-GPU
C17 static-wallpaper daemon candidate for Wayland. It renders one bounded
`wl_shm` `XRGB8888` buffer per active output—without client-side EGL, OpenGL,
Vulkan, or dmabuf—to evaluate moving static full-screen wallpapers out of the
Qt Quick scene graph and reducing i915 GEM memory usage while Quickshell
continues to own the bar, panels, and overlays.

> **Experimental & One-Wallpaper-Owner Policy:** This repository is **not**
> installed or enabled in the live Synapse session or ISO. Only isolated builds
> and nested-compositor tests are currently authorized. Never run
> `synapse-background` concurrently with Quickshell's wallpaper surface on the
> same output; replacing the live wallpaper owner requires a separately
> authorized guarded transition with automatic rollback.

## Key Features

- **Zero-GPU `wl_shm` rendering** — one output-sized `XRGB8888` buffer per
  active output backed by `memfd_create`, `mprotect(..., PROT_READ)`, and
  immediate client `munmap` after `wl_buffer` creation.
- **Exact fractional scaling** — requires `zwlr_layer_shell_v1`,
  `wp_viewporter`, and `wp_fractional_scale_manager_v1` (plus
  `zxdg_output_manager_v1` when `--output NAME` is set) and fails closed if
  exact physical sizing is unavailable.
- **Bounded decode & crop** — centered `PreserveAspectCrop` scaling via
  `gdk-pixbuf` inside a forked child process (10 s timeout), flattening alpha
  onto `#RRGGBB`, enforced by hard caps: 16 outputs, 16,384 px per side, 32 MP,
  64 MiB compressed input, and 3 outstanding resize buffers per output.
- **Passive theme following (`--follow-theme`)** — watches
  `$XDG_STATE_HOME/synapse/current/background` via `inotify` and reloads
  atomically across outputs only after both the canonical regular image and
  `$XDG_CONFIG_HOME/synapse/theme.conf` (`background=#RRGGBB`) validate.
- **Deterministic CLI & JSON v1** — human CLI output is deterministic `en_US`
  regardless of session locale; `--format json` emits locale-neutral v1 schemas
  (`synapse.background.check/v1`, `synapse.background.surface/v1`,
  `synapse.background.reload/v1`). No shell is invoked.

## Quick Start

### Prerequisites

- C17 compiler (`cc`), GNU Make, `pkg-config`, `wayland-scanner`
- Released `libsynapse-core` (`pkg-config synapse-core` or `CORE_ROOT=...`)
- `wayland-client` and `gdk-pixbuf-2.0` development headers and runtime libraries

### Build & Test

```console
make
make test
```

### Run (Isolated / Nested Compositor)

```console
# Offline geometry & decode validation (default 2304x1440)
synapse-background --check wallpaper.webp --width 2304 --height 1440 --format json

# Render a fixed wallpaper on all outputs or one named output
synapse-background --wallpaper wallpaper.webp --background '#10151f' --format json
synapse-background --wallpaper wallpaper.webp --output eDP-1 --format json

# Follow typed theme state passively (requires single wallpaper owner)
synapse-background --follow-theme --format json
```

## Documentation

- **[User Manual](docs/usermanual/index.adoc)** — operator guide for static
  wallpapers, `--follow-theme` integration, fractional scaling, single-owner
  safety with Quickshell, and troubleshooting.
- **[Architecture (arc42)](docs/arc42/arc42-template.adoc)** — system design,
  C4 diagrams (`docs/c4/`), Architecture Decision Records (`docs/adr/`),
  ISO/IEC 25010 quality requirements, risks, glossary, and appendices.

Supporting provenance, changelog, protocol inventory, and repository agent rules
are indexed from **arc42 → Appendices**
([`13_appendices.adoc`](docs/arc42/src/13_appendices.adoc)).

## Contributing

Follow the repository engineering contract in [AGENTS.md](AGENTS.md) and the
Synapse workspace Git Flow, MIT licensing, and localization rules. All changes
must keep `make test` (including `tests/test_distribution.py` and
`tests/test_cli_locale.py`) green.

## License

First-party source, tests, build definitions, and documentation are licensed
under the [MIT License](LICENSE). Five upstream Wayland protocol XML files in
`protocols/` retain their original upstream notices (`MIT` and
`HPND-sell-variant`); see [docs/LICENSE-AUTHORITY.md](docs/LICENSE-AUTHORITY.md)
and [protocols/README.md](protocols/README.md).
