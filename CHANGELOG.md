<!-- SPDX-License-Identifier: MIT -->
# Changelog

## 0.1.0-alpha.2 — unreleased

- Classify external SDK include paths as system headers for strict Clang C17
  builds, without disabling diagnostics for first-party source or changing GLib.

- Make CLI presentation deterministic en_US regardless of session locale, with
  conflicting-locale and invalid-input regressions. Image and Wayland behavior
  are unchanged; no live provider replacement is performed.
- Migrate reviewed first-party source to MIT. Preserve upstream protocol XML
  bytes and notices, install those notices, and add source-distribution checks.

## 0.1.0-alpha.1 — unreleased

- Add a bounded C17 static wallpaper provider using Wayland SHM.
- Preserve crop semantics and exact fractional-output buffer sizing.
- Add locale-neutral v1 JSON diagnostics and Italian/English text.
- Add deterministic geometry, decoder and CLI tests.
- Add a bounded optional output-name selector for isolated per-output qualification.
- Add event-driven, fail-closed reloads from the typed Synapse theme-state authority.
