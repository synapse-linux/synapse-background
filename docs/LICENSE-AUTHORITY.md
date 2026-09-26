<!-- SPDX-License-Identifier: MIT -->
# License authority and provenance

The Synapse workspace owner's explicit first-party MIT policy authorizes this
source migration. The repository history through
`3afdc0ccbd409a40b2efc0f2be7d7d89d3f00d88` records Mario Giustiniani as its sole
author. Review separated the project-authored C, tests, build definitions and
documentation from the imported Wayland protocol XML. The first-party files now
use the standard MIT `LICENSE` and source markers.

The five XML inputs listed in `protocols/README.md` are **not relicensed**. Their
exact upstream bytes and copyright notices are retained and checked by
`tests/test_distribution.py`. Generated protocol code inherits those notices,
not a first-party blanket label. The layer-shell notice is
`HPND-sell-variant`; the other four protocol notices are MIT. Installation carries
all five original XML notices alongside the first-party license. The aggregate
package therefore declares both MIT and HPND-sell-variant.

External Wayland, GDK-Pixbuf and other shared dependencies retain their own
licenses and package ownership. No external implementation is copied into the
first-party source. Historical GPL-labelled source/package archives remain
unchanged; this document does not relabel them or approve redistribution of a
previous artifact under different terms.

This source change is not a signed release, package admission, graphical plugin
qualification or permission to replace the live wallpaper provider. Immutable
publication, signing, image integration and guarded native acceptance remain
separate transitions.
