# Native GUI screenshots

Generated daily at 05:00 UTC by the nightly build and GUI screenshots workflow from the running application using a synthetic ZIP fixture. PNG files are committed only after successful capture.

The `tabs.png` capture exercises creation, switching and closing of a second tab while retaining the original archive listing.

The PNGs and the single latest portable package in `night/` are published together from the same source revision.

`shell-integration.png` shows the optional Windows association dialog; the capture does not register file types.

The nightly also captures `main-zh-Hans.png`, `main-zh-Hant.png`, and the corresponding localized appearance dialogs. Existing screenshots use a fixed English locale for deterministic tests.
