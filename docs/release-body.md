[Which file, and by hand](https://github.com/glintux/XSlate/blob/xslate/docs/install.md) · [earlier releases](https://github.com/glintux/XSlate/blob/xslate/docs/release-notes.md) · [differences](https://github.com/glintux/XSlate/blob/xslate/docs/xslate-differences.md)

### What is new in 1.2.0

- **XSlate Rebrand, Icon & OTA**: Rebranded firmware, Web UI, `xslate.local` mDNS, and docs to **XSlate** (keeping **Marginalia** for the AI Companion and `/.crosspoint` SD paths compatible across upgrades), adopted the **Diagonal Split Slate** 1-bit mark, and updated OTA checks for `glintux/XSlate` (`xslate-v` tags).
- **EinkBoy & Fast-Refresh SDK**: Added opt-in Game Boy / GBC emulator (`EinkBoy`, hidden by default until ticked in Games) with `STANDARD`/`FAST`/`TURBO`/`PULSE` refresh modes and merged `freeink-sdk` `upstream/main` (`57cd928e`).
- **Marginalia AI Companion & Audiobookshelf**: Added contextual follow-up buttons, tightened response formatting, reader-setting swipe paging on Companion replies, and collision-safe Audiobookshelf sync guards.
- **Reader, Typography & Upstream Sync**: Added **Darker Text** AA + `#4601` PSRAM full-text AA, EPUB `@font-face` (`#3934`), custom UI font (`#4563`), Focus Reading word-length prefix tuning, shrunk built-in font tables (`#4609`, freeing ~845 KB Flash), and CrossPlay `v1.16.1` + CrossPoint `develop` (`ced0c4466`) reliability/speed improvements.
