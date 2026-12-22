# Metulas

Made by **stormie** (`@s.edits.storm` on TikTok)

`Metulas.apk` brings back the classic Oculus Quest v40/v41/v44 home environment and interface as a standalone VR app that runs on top of your headset's current system software.

**Supported Headsets:** Quest 1, Quest 2, Quest Pro, Quest 3, Quest 3S  
**Package ID:** `com.stormwiwormpi.metulas`

## What's New in v9

- **Plugins APK Importer & True In-Game 3D Metulas Menu:**
  - Import any Android 2D, WebXR, or VR `.apk` directly into Metulas via **App Library › Plugins › Import APK**.
  - On-device OpenXR & legacy VrApi APK patcher (both 64-bit `arm64-v8a` and 32-bit `armeabi-v7a`) injects Metulas's compositor shim with 72 Hz delta-RLE streaming, full 3D Metulas controllers, translucent VrShell hands, haptics, window/dock dragging, and seamless 3-dot game-load curtain.
  - Press the **Left Menu (`☰`)** or **Meta** button inside patched games to open the real interactive Metulas 3D Menu right inside the game, while normal retail games continue to open Metulas cleanly in passthrough.
  - Patched games stay organized strictly inside the **Plugins** tab, with one-tap **Uninstall App** and **Remove from Plugins**, and include a Metulas-only runtime lock.
- **Store Upgrades (SideQuest + Direct itch.io Install & Search):**
  - Full-bleed **Store Product Pages** with hero artwork rendered behind the curved Store window, matching v41 Store colors and proportions, plus a shortcut to open the official Meta Store.
  - Built-in **itch.io** Store category with live search and direct APK resolution & background installation (automatically unpacking `.apk` files even from `.zip` uploads).
- **Custom Game Thumbnails & Revert:**
  - Open the `⋮` menu on any game in **App Library** or **Plugins** and select **Change thumbnail** to pick any custom image from your headset, or **Revert thumbnail** to restore the original Store artwork.
- **All 6 Classic & Modern Controllers + Volumetric Hand-Tracking Teardrops:**
  - Select from **Quest 2**, **Quest 1**, **Quest 3 / 3S**, **Quest Pro**, **Rift CV1**, and **Oculus Go** controllers in **Settings › Personalization** with accurate sizing and finger placement.
  - Upgraded hand tracking with true 3D volumetric pinch teardrops aimed along the pointer ray, translucent VrShell hands, and accurate Meta Quest depth-compensated laser pointer & cursor dot sizing.
- **Real Refresh Rate, Date & Time, Accessibility & Grey Passthrough:**
  - Real OpenXR hardware refresh rate selector (`72 / 80 / 90 / 120 Hz`).
  - Authentic v41 **Date & Time** calendar/clock pickers, **Accessibility** settings (color correction filters, mono audio, L/R balance, text size, controller remapping, screen reader), **Greyscale Passthrough** toggle in Boundary settings, and the updated classic startup sound.
- **Hardened Release Build & Stability Fixes:**
  - Full `M4X1` asset vault encryption across models, textures, shims, and browser assets, tightened R8 bytecode obfuscation, stripped hidden-visibility native libraries, and dual Java + native signing-certificate integrity verification.
  - Capped open windows to 2 with Resume always centered, fixed environment preview thumbnails, eliminated menu animation stutter and RAM leaks while playing games, and fixed passthrough edge seams.

## What It Can Do

- **Boot & Home Environments:** Classic Oculus boot screen and startup sound before loading into the v44 **Bubbles** environment or custom `.glb`/`.gltf` environments, with optional 3D Meta Avatar & planar-reflection Home Mirror.
- **Universal Menu (Dock):** Time, profile photo, battery, Wi-Fi, notifications, Explore, Store, People (with unread badge), Sharing, recent/pinned apps, live Party / Messenger call bar, and App Library.
- **Multi-Account & Profile:** Switch between up to 4 isolated local headset accounts, customize Display Name, `@username`, Bio, Profile Photo, and 3D Meta Avatar (32 presets with live mirror preview), and control per-account App Sharing.
- **Store (SideQuest + itch.io):** Browse Games, Apps, Entertainment, Homes, itch.io, and Wishlist with live search, voice search, filter sidebar, full hero backdrop product pages, and direct background APK installation.
- **App Library & Plugins:** v41/v44 app tiles with cached 16:9 banners, custom thumbnail replacement & revert, Recent/Name sorting, filtering (All, Oculus apps, Installed, Not installed, Unknown Sources, Plugins), on-device APK patching for in-game 3D Metulas Menu, and in-VR keyboard search.
- **People, Messenger & HD VR Calls:** Unique `@username` registry, global user discovery, synced profile photos, full v44 Messenger, persistent background **24 kHz HD** Party & Messenger calls (P2P + relay fallback), live Screen Sharing, and Invite to Game.
- **Quick Settings & Settings:** Real hardware brightness & volume sliders, system-wide red **Mute Microphone**, headset & controller battery, Switch View, Passthrough (color or greyscale), Night Display, Do Not Disturb, Photo/Video capture, Hand Tracking, **Adjust Height**, real `72–120 Hz` refresh rate, Date & Time, Accessibility, Storage breakdown, and classic v44 Settings.
- **Files, Browser (with 6DoF WebXR) & Sharing:** 1:1 v41 Files app with APK install & `⋮` menus, v41 Browser with spatial audio, Private Mode, real game thumbnails, and 6DoF WebXR support, plus photo/video capture saved to `Oculus/Screenshots` and `Oculus/VideoShots`.
- **Auto-Start (Optional):** Can launch automatically on headset boot (requires "Display over other apps").

## How to Install & Use

1. **Download** `Metulas.apk` from the [Releases](https://github.com/stormwiwormPI/Metulas/releases) page.
2. **Sideload the APK** onto your Quest using ADB (via PC, SideQuest, or an on-headset file manager):
   ```bash
   adb install -r Metulas.apk
   ```
3. *(Optional)* Grant hardware brightness and fast Meta-button log access via ADB (standard permissions can also be granted in-headset during setup):
   ```bash
   adb shell appops set com.stormwiwormpi.metulas WRITE_SETTINGS allow
   adb shell pm grant com.stormwiwormpi.metulas android.permission.READ_LOGS
   ```

## License

Copyright © 2026 **stormie**. All rights reserved. See [LICENSE](LICENSE) for full end-user license terms, third-party open-source attributions (OpenXR / Android), and trademark disclaimers.
