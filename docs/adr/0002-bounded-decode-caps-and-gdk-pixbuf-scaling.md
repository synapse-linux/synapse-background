<!-- SPDX-License-Identifier: MIT -->
# ADR-0002: Hard Decode/Output Caps and Forked `gdk-pixbuf` Scaling

- **Status:** Accepted
- **Date:** 2026-08-28
- **Baseline:** `0.1.0-alpha.2` (`e9c27cb`)

## Context

Desktop wallpapers arrive in varied formats (WebP, PNG, JPEG, PPM, etc.) and
arbitrary user-supplied dimensions. Parsing untrusted or oversized compressed
images directly in a long-lived Wayland daemon exposes the process to
decompression bombs, unbounded heap growth, codec hangs, and allocator
fragmentation inside GLib/GDK-Pixbuf.

## Decision

Enforce strict compile-time resource budgets in `src/image.h` and `src/main.c`
and run `gdk-pixbuf` decoding inside a short-lived forked child process:

1. **Filesystem & input caps (`sb_canonicalize_image`, `sb_inspect_image`):**
   - Canonicalize via `realpath(3)` (`< PATH_MAX`) and verify `S_ISREG`.
   - Reject compressed input files larger than **64 MiB** (`SB_MAX_IMAGE_BYTES`).
   - Inspect image headers via `gdk_pixbuf_get_file_info` before decoding and
     reject images exceeding **16,384 px** per side (`SB_MAX_DIMENSION`) or
     **32 megapixels** (`SB_MAX_SOURCE_PIXELS = 33,554,432`).
2. **Output & runtime caps (`src/main.c`):**
   - Cap tracked Wayland outputs at **16** (`SB_MAX_OUTPUTS`).
   - Cap physical output dimensions at **16,384 px/side** and **32 MP**.
   - Bound fractional scales to `[60, 960]` in 120ths (`0.5x`–`8.0x`).
   - Cap outstanding resize buffers per output at **3** (`SB_MAX_BUFFERS_PER_OUTPUT`).
   - Cap `theme.conf` reads at **64 KiB** (`SB_THEME_FILE_LIMIT`).
3. **Deterministic crop & pixel conversion (`sb_plan_crop`, `sb_render_image`):**
   - Compute centered `PreserveAspectCrop` geometry using integer `uint64_t`
     ceiling math with overflow checks.
   - Decode directly at planned scaled dimensions via
     `gdk_pixbuf_new_from_file_at_scale`, verify 8-bit 3- or 4-channel output,
     flatten alpha over the validated `#RRGGBB` fallback color (default
     `#10151f`), and write packed `XRGB8888`.
4. **Process isolation (`decode_in_child`):**
   - Fork a child per buffer render, write decoded pixels into the shared
     `memfd` mapping, and return `sb_decode_result` over an `O_CLOEXEC` pipe.
   - Wait at most **10 seconds** via `poll(2)`; send `SIGKILL` and reap with
     `waitpid(2)` on timeout or read failure.

## Consequences

- **Positive:** Prevents decompression-bomb OOMs and codec hangs from stalling
  or corrupting the long-lived Wayland event loop; all GLib/GDK-Pixbuf heap
  allocations are reclaimed by the kernel when the child calls `_exit()`.
- **Negative:** Retains `gdk-pixbuf-2.0` and its system loaders in the decode
  attack surface (though isolated per render in a non-persistent child);
  very large (> 32 MP or > 64 MiB) wallpapers are intentionally rejected.
- **Verification:** Geometry math, overflow rejection, and `#RRGGBB` parsing
  are verified by `tests/test_image.c`; CLI rejection cases are verified by
  `tests/run.sh`.
