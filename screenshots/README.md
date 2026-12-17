# Native GUI screenshots

Generated daily at 05:00 UTC by the nightly build and GUI screenshots workflow from the running application using a synthetic ZIP fixture. PNG files are committed only after successful capture.

The `tabs.png` capture exercises creation, switching and closing of a second tab while retaining the original archive listing.

The PNGs and the single latest portable package in `night/` are published together from the same source revision.

`shell-integration.png` shows the optional Windows association dialog; the capture does not register file types.

The nightly captures each of the 20 embedded UI locales and localized appearance dialogs, driven by `src/i18n/locales.inc`. Arabic, Hebrew and Persian captures verify mirrored main, tab, list and dialog windows. English captures retain a fixed locale for deterministic tests.
