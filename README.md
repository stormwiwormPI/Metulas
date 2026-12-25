# Metulas

Made by **stormie** (`@s.edits.storm` on TikTok)

`Metulas.apk` brings back classic VR home environments and system interfaces — from **Oculus Home 1.0**, **Oculus Rift Core 2.0 (Dash)**, **Quest v1**, **Quest v17**, **Quest v44 Classic**, and **Meta Quest v57** to **SteamVR 2.17** — as a standalone VR app running on top of your headset's current system software (plus Phone & VR Box support).

**Supported Headsets:** Quest 1, Quest 2, Quest Pro, Quest 3, Quest 3S (plus Android Phone / VR Box)  
**Package ID:** `com.stormwiwormpi.metulas`

## What's New in v12

- **7 Switchable VR Menu Versions (with Live Preview Screenshots):**
  - Choose directly inside **Settings → Menu Version** across **Oculus Home 1.0 (2016)**, **Oculus Rift Core 2.0 (Dash)**, **Quest v1 (2019)**, **Quest v17 (2020)**, **Quest v44 Classic (2022)**, **Meta Quest v57 (2023)**, and **SteamVR 2.17**.
- **SteamVR 2.17 Interface & Environment:**
  - Full SteamVR 2.17 curved dashboard with matte satin sheen, left-rail navigation, SteamVR controller model, glowing blue hand-tracking hands, SteamOS loading logo animation on launch/switch, and the **Twilight Aurora** home environment.
  - Complete **Store** (live search, top-bar **itch.io** tab, SideQuest catalog, and Community/Workshop views), **Downloads** page with smooth Mbps & disk-usage curves, **Notifications** card, **Messaging**, centered **Cogwheel Manage** modal (Uninstall, Hide, Properties), full 5-row **PC Keyboard + Emoji Picker**, **Desktop Mode**, **Exit Metulas** in System settings, and an authentic **SteamVR in-game overlay** for patched apps.
- **Oculus Rift Core 2.0 (Dash) & Oculus Home 1.0:**
  - Authentic **Rift Core 2.0** curved Dash belt with CV1 Touch controllers, glowing blue Rift hands, classic Rift home environments, working **Quick Settings**, **Desktop Mode**, **Messaging**, and a dedicated **Rift Dash in-game pause overlay** for patched apps.
  - Authentic **Oculus Home 1.0** tile interface, official Home 1.0 environment, and original firmware audio.
- **Classic Quest v1 & Quest v17:**
  - **Quest v1 (2019)** curved bottom-bar menu with automatic in-game backdrop capture when pausing patched apps into the home environment.
  - **Quest v17 (2020)** recreated menu, firmware Browser & Keyboard, working **Photo & Video viewer**, and authentic firmware sounds.
- **v57 Polish, Avatars & Patched In-Game Menu Updates:**
  - Updated **v57** window sizing, thin bottom bar matched to Quick Settings, thinner hollow cursor ring & laser, improved Direct Touch (no early clicks or slip), fixed 3rd window opening, and firmware-accurate **Software Update** menu.
  - Updated **OpenXR & VrApi in-game overlay shims** so patched apps render the matching overlay style for v1, v17, v44, v57, Rift Core 2.0, and SteamVR 2.17.
  - Fixed 3D profile avatars (accurate skin/hair/outfit colors and natural pose without clipping) and multi-player party invites (2+ people).
- **Hand Tracking, Controllers & Performance Fixes:**
  - Fixed left/right hand-tracking separation, rebuilt **Mobile / VR Box** 3DoF/6DoF hand tracking & screen drag controls, and fixed anatomical thumbstick gimbal pivots and deeper trigger pull travel on Quest 3, Quest Pro, Rift CV1, Quest 1/Go, and SteamVR controllers.
  - Fixed Quest 3S launch crashes, smoothed menu scrolling performance, eliminated slider drag sound spam, and added a glowing blue ring around the currently running game in the App Library.

## What It Can Do

- **Boot & Home Environments:** Authentic boot screens and home environments across Oculus Home 1.0, Rift Core 2.0, Quest v1–v57, SteamVR Twilight Aurora, and custom `.glb`/`.gltf` environments, with real mesh-based free-form teleportation and optional 3D Meta Avatar & planar-reflection Home Mirror.
- **Universal Menu & Multi-Era Shells:** Switch seamlessly between 7 VR OS eras with era-accurate sounds, cursors, notifications, keyboards, controllers, and in-game overlays.
- **Multi-Account & Profile:** Up to 4 isolated local headset accounts with Display Name, `@username`, Bio, Profile Photo, customizable 3D Meta Avatar (32 presets with live mirror preview), and per-account App Sharing.
- **Store (SideQuest + itch.io):** Browse Games, Apps, Entertainment, Homes, itch.io, and Wishlist with live search, voice search, filter sidebar, full hero backdrop product pages, and direct background APK installation.
- **App Library & Experimental Patching:** App tiles with cached 16:9 banners, active-game blue ring highlight, custom thumbnail replacement & revert, sorting & filtering, **Patch for in-game menu (Buggy)** with one-tap **Unpatch**, and in-VR keyboard & voice search.
- **People, Messaging & HD VR Calls:** Unique `@username` registry, global user discovery, synced profile photos, live Messaging across Quest, Rift, and SteamVR menus, persistent background **24 kHz HD** Party & Messenger calls (P2P + relay fallback), live Screen Sharing, group links, and Invite to Game.
- **Quick Settings, Voice Commands & Settings:** Real hardware brightness & volume sliders, system-wide **Mute Microphone**, headset & controller battery, **Voice Commands**, Switch View (Near/Far), Passthrough (color or greyscale), Night Display, Do Not Disturb, Photo/Video capture (with mic audio), Hand Tracking, **Menu Version**, **Adjust Height**, real `72–120 Hz` refresh rate, Date & Time, Accessibility, and **Manage Storage** breakdown.
- **Files, Browser (with 6DoF WebXR) & Camera:** Native Files views with APK install & `⋮` menus, Browser with spatial audio, Private Mode, RFC 5987 download naming, and 6DoF WebXR support, plus photo/video capture saved to `Oculus/Screenshots` and `Oculus/VideoShots`.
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
