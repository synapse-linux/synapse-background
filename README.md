<!-- SPDX-License-Identifier: MIT -->
# Synapse Background

First-party source is MIT; imported protocol notices remain separate. See
[license authority](docs/LICENSE-AUTHORITY.md).

`Synapse Background` is an isolated C17 static-wallpaper provider candidate. It
uses one bounded `wl_shm` XRGB8888 buffer per output and no client-side GPU API.
Its purpose is to test whether moving the static full-screen wallpaper out of
the Qt Quick scene graph can reduce i915 GEM while Quickshell continues to own
the bar, panels and overlays.

This branch is experimental and is not installed or integrated into the live
session.

## Usage

CLI presentation is deterministic `en_US` regardless of session locale. JSON
identifiers, numeric values and machine contracts remain locale-neutral.

```console
synapse-background --check wallpaper.webp --width 2304 --height 1440 --format json
synapse-background --wallpaper wallpaper.webp --background '#10151f' --format json
synapse-background --wallpaper wallpaper.webp --output eDP-1 --format json
synapse-background --follow-theme --format json
```

The provider requires `zwlr_layer_shell_v1`, `wp_viewporter` and
`wp_fractional_scale_manager_v1`; selecting an output by name additionally uses
`zxdg_output_manager_v1`. `--follow-theme` watches the bounded
`$XDG_STATE_HOME/synapse/current/background` authority and reloads only after a
canonical regular image and typed palette color both validate. The configured
logical surface is backed by a
buffer sized to the compositor’s fractional scale. Images retain centered
`PreserveAspectCrop` semantics and alpha is flattened over the bounded fallback
color.

Limits include 16 outputs, 16,384 pixels per dimension, 32 megapixels per image
or output, 64 MiB compressed input and three outstanding resize buffers per
output. The optional output selector accepts one bounded Wayland output name;
when omitted, all outputs are owned. Paths are canonicalized and must resolve to
regular files. No shell is used.

## Status

Only isolated builds and nested-compositor measurements are authorized.
Production integration still requires longer reconnect and multi-output
qualification, visual screenshot comparison, package reproducibility and a
guarded physical Quickshell-only transition.
