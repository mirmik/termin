# Termin application icon

The selected icon is the T in a cube, source `assets/branding/icons/17-portal-t.png`
(relative to the repository root). The master and design history live in
`assets/branding/`; only application exports are packaged here.

Rebuild from the repository root with `task branding:icon` (Python 3 + FFmpeg),
then `task build` to install into the SDK.

- Linux desktop entries use the 256 × 256 RGBA PNG.
- SDL loads the 256 × 256 32-bit BMP for editor and launcher windows.
- The ICO contains RGBA PNGs at 16, 20, 24, 32, 40, 48, 64, 96, 128 and 256 pixels.

All exports preserve transparency. The exporter premultiplies colours during
resizing to keep the edges clean on light and dark panels.

On Linux, `task install:sdk -- --user-desktop` registers the checkout SDK
in the current user's menu. Both hosts identify themselves as `termin` so
Wayland can resolve the icon from `termin.desktop`.
