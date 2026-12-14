# Metulas

Made by **stormie** (`@s.edits.storm` on TikTok)

`Metulas.apk` brings back the classic Oculus Quest v40/v44 home environment and interface as a standalone VR app that runs on top of your headset's current system software.

**Supported Headsets:** Quest 1, Quest 2, Quest 3, Quest 3S

## What's New in v4

- **Curved Multi-Window View (Switch View):** Toggle curved windows from Quick Settings with accurate curved raycasting, cursor tilt, and non-overlapping window spacing.
- **Quest 1 & Quest 2 Controller Models:** Switch between Quest 2 (subtle ivory tint) and Quest 1 (matte black) Touch controllers in Personalization, plus Quest 3 hand-tracking support and blue trigger laser feedback.
- **Meta Store Banners & Local Caching:** App Library fetches and caches 16:9 Meta Store banners with full-tile cover thumbnails.
- **Instant Recording & Background Capture:** Instant video recording with mic + game audio capture, background game recording support, and improved playback.
- **2021 v41 File Manager & Browser:** Classic v41 File Manager with APK installation, folder management, and storage bar, plus an updated Browser New Tab page.
- **Custom Environments:** Import custom `.glb`/`.gltf` Virtual Environments with preview thumbnails in Personalization.
- **Settings Mini-Menus & Incoming Call Music:** Selection popups for settings options, classic Meta calling music on incoming calls, and smoother dock/window positioning with minimize support.

## What It Can Do

- **Boot & Home Environment:** Plays the classic Oculus boot screen and startup chime before loading into the v44 **Bubbles** home environment, or your own custom `.glb`/`.gltf` environment.
- **Universal Menu (Dock):** Displays time, profile, battery, Wi-Fi, notifications, Explore, Store, People, Sharing, your 3 most recent (or pinned) apps, and the App Library. Reposition it smoothly using the grab bar.
- **App Library:** Features v44-style app tiles with Meta Store banners, sorting by Recent or Name, filtering (All, VR, 2D, Unknown Sources), in-VR keyboard search, hover "Open" with last-used info, and a `⋮` menu to pin apps to the dock, view App Info, or uninstall. Panels support snapping, minimizing, and curved Switch View.
- **Quick Settings:** Adjust volume and shell brightness, view battery/date, access Wi-Fi, Guardian, and Air Link tiles, or toggle Reset View, Switch View (curved windows), Passthrough, Night Display, Do Not Disturb, Take Photo, Record Video, and Hand Tracking.
- **Settings:** Classic v44 category grid with Search Settings and v41-style selection mini-menus for built-in options or your headset's system settings.
- **File Manager & Browser:** Built-in v41-style File Manager with APK sideloading/installation and a classic Oculus Browser New Tab page.
- **Sharing:** Instant photo and video capture (including background game recording with mic + game audio), saved to `Oculus/Screenshots` and `Oculus/VideoShots` (or `Pictures/Oculus` and `Movies/Oculus` if "All files access" isn't granted).
- **Resume Card:** Automatically displays a v41-style Resume card for the last app you launched from Metulas when you return.
- **Controllers & Hand Tracking:** Renders Quest 2 or Quest 1 Touch controller models with animated finger poses for trigger and grip, plus full Quest 3 hand-tracking support.
- **Auto-Start (Optional):** Can launch automatically when your headset boots up (requires "Display over other apps" permission).

## Limitations

Because Metulas runs as a standard user app rather than replacing Horizon OS, Android restricts it from:
- Running other apps *inside* Metulas or forwarding controller input into them
- Opening its menu over an active game when pressing the menu (`☰`) button
- Force-closing paused background VR apps without system/root/ADB privileges
- Reading your Meta account details or downgrading system firmware

## How to Install & Use

1. **Download** `Metulas.apk` from the [Releases](https://github.com/stormwiwormPI/Metulas/releases) page.
2. **Sideload the APK** onto your Quest using ADB (via PC, SideQuest, or an on-headset file manager):
   ```bash
   adb install -r Metulas.apk
   ```