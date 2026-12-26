<!-- SPDX-License-Identifier: MIT -->
# ADR-0001: Zero-GPU Static `wl_shm` Per-Output Buffer Design

- **Status:** Accepted
- **Date:** 2026-08-28
- **Baseline:** `0.1.0-alpha.2` (`e9c27cb`)

## Context

Rendering a static full-screen desktop wallpaper inside the Qt Quick / Quickshell
scene graph allocates client-side GPU textures, EGL/OpenGL context state, and
compositor-side GPU buffers (i915 GEM objects on Intel integrated graphics) even
though a static wallpaper never animates between theme changes or output
resizes.

We need an isolated, minimal Wayland client to test whether moving static
wallpaper rendering out of Qt Quick reduces i915 GEM / GPU memory overhead
while Quickshell retains ownership of bars, panels, and overlays.

## Decision

Implement `synapse-background` as a bounded C17 Wayland client that uses
**zero client-side GPU APIs** (no EGL, OpenGL, Vulkan, or dmabuf) and retains
**one output-sized `WL_SHM_FORMAT_XRGB8888` `wl_shm` buffer per active output**:

1. Require `wl_compositor`, `wl_shm`, `zwlr_layer_shell_v1`, `wp_viewporter`,
   and `wp_fractional_scale_manager_v1` at startup and fail closed if any
   required protocol is unavailable.
2. Create one `ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND` layer surface per owned
   output (namespace `"synapse-background"`, all four edges anchored,
   `exclusive_zone = -1`, `keyboard_interactivity = NONE`).
3. Compute exact physical buffer dimensions from logical configure dimensions
   and `wp_fractional_scale_v1` (`ceil(logical * scale120 / 120)`), and bind
   the logical destination rectangle via `wp_viewport_set_destination`.
4. Back each buffer with `memfd_create("synapse-background", MFD_CLOEXEC | MFD_ALLOW_SEALING)`,
   render pixels in a forked child, call `mprotect(..., PROT_READ)`, hand the
   descriptor to `wl_shm_create_pool` / `wl_shm_pool_create_buffer`, close the
   descriptor, destroy the pool, and immediately `munmap` the client mapping so
   the steady-state parent process retains zero mapped pixel pages.
5. Destroy superseded buffers immediately when non-busy or upon
   `wl_buffer.release`.

## Consequences

- **Positive:** Eliminates client-side GPU driver, shader, and EGL/Qt Quick
  memory overhead in the wallpaper process; parent steady-state RSS remains
  minimal because decoded buffers are unmapped after submission and decoder
  heaps exit with the child worker.
- **Negative:** Requires compositor support for `wlr-layer-shell-unstable-v1`,
  `viewporter`, and `fractional-scale-v1`; does not support animated
  wallpapers, video backgrounds, or GPU shader transitions.
- **Guardrail:** Adding any EGL, OpenGL, Vulkan, or dmabuf client path is
  explicitly prohibited without separate measurement evidence and review
  (`AGENTS.md`). Live ISO replacement remains gated on physical i915 A/B
  GEM/VRAM qualification.
