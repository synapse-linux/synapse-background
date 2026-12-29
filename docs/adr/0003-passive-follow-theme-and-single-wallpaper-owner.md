<!-- SPDX-License-Identifier: MIT -->
# ADR-0003: Passive `--follow-theme` Observation and Single-Wallpaper-Owner Invariant

- **Status:** Accepted
- **Date:** 2026-08-28
- **Baseline:** `0.1.0-alpha.2` (`e9c27cb`)

## Context

In Synapse, theme switching updates the active wallpaper symlink and palette
configuration (`synapse-theme`). If the wallpaper provider executed shell
hooks, polled aggressively, or committed partial reloads while another client
(such as Quickshell) also rendered a background layer surface, sessions would
suffer duplicate GPU/SHM memory usage, race conditions, or half-updated
multi-monitor desktops.

## Decision

1. **Passive filesystem observation (`--follow-theme`):**
   - Resolve `$XDG_STATE_HOME/synapse/current` and
     `$XDG_CONFIG_HOME/synapse/theme.conf` via `libsynapse-core`
     (`synapse_xdg_state_home`, `synapse_xdg_config_home`, `synapse_read_file`).
   - Watch `$XDG_STATE_HOME/synapse/current` with `inotify`
     (`IN_MOVED_TO | IN_CREATE | IN_DELETE | IN_ATTRIB`) inside the same
     `poll(2)` loop as Wayland events and `signalfd` (`SIGINT`, `SIGTERM`),
     filtering for entry name `"background"` (or `IN_Q_OVERFLOW`).
   - Never invoke a shell, D-Bus daemon, or IPC writeback.
2. **Fail-closed atomic staged reload (`reload_theme_state`):**
   - Reload only when **both** the canonicalized regular target of
     `current/background` (<= 64 MiB) and a single valid `background=#RRGGBB`
     entry in `theme.conf` (<= 64 KiB) validate.
   - Stage newly decoded `wl_shm` buffers for every active selected output
     before committing any of them. If any output fails, unlink and destroy all
     staged buffers, restore the previous canonical wallpaper and fallback
     color, and keep the previous wallpaper visible.
3. **Optional bounded output selector (`--output NAME`):**
   - Allow targeting a single named output (`[A-Za-z0-9._:-]`, 1–63 chars)
     resolved via `zxdg_output_manager_v1` (`zxdg_output_v1.name`) or
     `wl_output.name` for isolated per-output qualification.
4. **Single-wallpaper-owner invariant:**
   - Exactly one component may own the `BACKGROUND` layer wallpaper on a given
     output at any time.
   - `synapse-background` must not replace Quickshell's live wallpaper without
     an independently authorized guarded deployment with automatic rollback.

## Consequences

- **Positive:** Zero polling overhead while idle; malformed or mid-update theme
  writes cannot blank or tear multi-monitor wallpapers; supports isolated
  single-output A/B testing via `--output NAME`.
- **Negative:** Requires the theme writer to update `theme.conf` before (or
  atomically with) replacing the `current/background` symlink so the `inotify`
  trigger observes a consistent pair; directory deletion (`IN_IGNORED`)
  terminates the loop fail-closed rather than retrying indefinitely.
- **Operational requirement:** Session managers and operators must ensure
  Quickshell's wallpaper surface is disabled on any output owned by
  `synapse-background`.
