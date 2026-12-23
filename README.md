# Metulas

Made by **stormie** (`@s.edits.storm` on TikTok)

`Metulas.apk` brings back the classic Oculus Quest v40/v41/v44 **and** Meta Quest v57 home environments and interfaces as a standalone VR app that runs on top of your headset's current system software.

**Supported Headsets:** Quest 1, Quest 2, Quest Pro, Quest 3, Quest 3S  
**Package ID:** `com.stormwiwormpi.metulas`

## What's New in v11

- **Dual Firmware Menu Versions (`v44 Classic` & `v57 Meta Quest`):**
  - Switch between authentic **v44 Classic (2022)** and **v57 Meta Quest (2023)** in **Settings → Personalization → Menu Version** (Metulas cleanly restarts to apply the chosen firmware version across Home and the In-Game Patched Menu).
  - Real extracted **v57 firmware assets**: 48 vector system icons, authentic v57 audio mapping (`ui_sounds_experimental.json`, `kb_hover.ogg`, `sfx_scroll.ogg`, `sv_swipe.ogg`), hollow ring-fill cursor dot, spring animations, and balanced `17dp` dock corners with smaller `24.5dp` rounded squircle icons.
  - Kept **v44 Classic** pure without unwanted v57-only UI chrome, while fixing v44 **Switch View** so it transitions smoothly without resetting your view and adding **Manage Storage** to both v44 and v57.
- **Rebuilt v57 System Apps & Standalone Call Pill:**
  - Recreated v57 **Keyboard** (firmware sounds + spring key rebound), **Files** (minimal header + borderless 3-column grid), **Settings** (compact 4×4 grid), **Camera** (Recents with View All + AAC microphone recording), **People** (chat photos, unsend, group links & app invites), **Store**, **Browser**, and **Resume/Quit** top-bar menu.
  - Detached the **Active / Incoming Call Pill** into its own standalone floating panel cleanly below the dock so it never clips or mixes with other windows, moving with the Universal Menu by default and draggable anywhere.
- **Hand Tracking, Direct Touch & Spherical Workspace Anchoring:**
  - Added genuine baked `pinch_arrow.bin` GPU morph-target teardrops.
  - **Direct Touch ("Tablet Mode")** for both bare hands and controller hands with a soft half-transparent fingertip dot, physical surface stop so hands don't poke through windows, and anti-slip click stabilization.
  - Fixed the frosted bezel white fade spotlight orientation, made bottom fade shadows independent per window, added bare-hand pinch grabbing anywhere along the bottom fade bar / bezel, and anchored all windows & dock rigidly on a sphere centered at your eyes with free forward/backward dragging and a close comfort barrier.
  - Soft white-wash head-proximity feedback when leaning close to panels.
- **Real Environment Teleportation & Barriers:**
  - Builds a lightweight 64×64 XZ floor & wall collision grid straight from each environment's `scene.bin` mesh (all built-in and custom environments).
  - Smooth uniform-width parabolic arc reaches anywhere walkable in the environment, turns **red with an X** and blocks teleporting on walls, barriers, cliffs, or void, updates elevation to match the floor, and plays the firmware `sv_swipe.ogg` swoosh sound.
- **Working Quest 2 Voice Commands:**
  - Bound directly to Meta Quest's `com.oculus.systemintelligence` speech recognizer with live partial transcripts and instant activation from the Quick Settings **Voice Commands** tile.
  - Supports opening built-in pages or any installed app, Go Home, Reset View, Take Photo, Record/Stop Video, Passthrough, Night Mode, Do Not Disturb, Mute/Unmute, Hand Tracking, Switch View (Near/Far), Volume/Brightness adjustments, Time, Battery, Environment switching, Menu Version switching, and Store/Web search.
- **Hardened Release Build:**
  - Packed and encrypted all bundled assets into a single opaque `assets/m.pak` container (`M4P1`), shortened `res/` paths, R8 shrinking/obfuscation, and stripped native libraries.

## What It Can Do

- **Boot & Home Environments:** Classic Oculus boot screen and startup sound before loading into built-in or custom `.glb`/`.gltf` environments, with real mesh-based free-form teleportation and optional 3D Meta Avatar & planar-reflection Home Mirror.
- **Universal Menu (Dock):** Switchable **v44 Classic** or **v57 Meta Quest** dock with time, profile photo, battery, Wi-Fi, notifications, Search, Explore / Horizon Feed, Store, People (with unread badge), Camera / Sharing, recent/pinned apps, standalone floating Party / Messenger call pill, and App Library.
- **Multi-Account & Profile:** Switch between up to 4 isolated local headset accounts, customize Display Name, `@username`, Bio, Profile Photo, and 3D Meta Avatar (32 presets with live mirror preview), and control per-account App Sharing.
- **Store (SideQuest + itch.io):** Browse Games, Apps, Entertainment, Homes, itch.io, and Wishlist with live search, voice search, filter sidebar, full hero backdrop product pages, and direct background APK installation.
- **App Library & Experimental Patching:** App tiles with cached 16:9 banners, custom thumbnail replacement & revert, Recent/Name sorting, filtering (All, Oculus apps, Installed, Not installed, Unknown Sources), **Patch for in-game menu (Buggy)** in the `⋮` menu with one-tap **Unpatch**, and in-VR keyboard & voice search.
- **People, Messenger & HD VR Calls:** Unique `@username` registry, global user discovery, synced profile photos, Messenger with image messages/unsend, persistent background **24 kHz HD** Party & Messenger calls (P2P + relay fallback), live Screen Sharing, group links, and Invite to Game.
- **Quick Settings, Voice Commands & Settings:** Real hardware brightness & volume sliders, system-wide red **Mute Microphone**, headset & controller battery, **Voice Commands**, Switch View (Near/Far), Passthrough (color or greyscale), Night Display, Do Not Disturb, Photo/Video capture (with mic audio), Hand Tracking, **Menu Version (v44 / v57)**, **Adjust Height**, real `72–120 Hz` refresh rate, Date & Time, Accessibility, and **Manage Storage** breakdown.
- **Files, Browser (with 6DoF WebXR) & Camera:** v44 and v57 Files views with APK install & `⋮` menus, Browser with spatial audio, Private Mode, RFC 5987 download naming, real game thumbnails, and 6DoF WebXR support, plus photo/video capture saved to `Oculus/Screenshots` and `Oculus/VideoShots`.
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
