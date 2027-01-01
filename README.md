# Metulas

Made by **stormie** (`@s.edits.storm` on TikTok) — **Open Source (GPL-3.0)**

`Metulas` brings back classic VR home environments and system interfaces — from **Oculus Home 1.0**, **Oculus Rift Core 2.0 (Dash)**, **Quest v1**, **Quest v17**, **Quest v44 Classic**, **v50** and **Meta Quest v57** to **SteamVR on the Steam Frame** — as a standalone open-source VR app running on top of your headset's current system software (plus Phone & VR Box support).

**Supported Headsets:** Quest 1, Quest 2, Quest Pro, Quest 3, Quest 3S (plus Android Phone / VR Box)  
**Package ID:** `com.stormwiwormpi.metulas`  
**License:** [GNU General Public License v3.0](LICENSE)

<p align="center"><img src="screenshots/steamvr.jpg" width="100%" alt="The SteamVR menu with its library, in SteamVR's aurora home"></p>

| | |
|:---:|:---:|
| <img src="screenshots/v57.jpg" alt="Quick Settings, App Library and Settings of v57"><br>**Meta Quest v57** | <img src="screenshots/v50.jpg" alt="App Library of v50"><br>**v50** |
| <img src="screenshots/v44.jpg" alt="App Library of v44"><br>**v44 Classic** | <img src="screenshots/v17.jpg" alt="Library of v17"><br>**Quest v17** |
| <img src="screenshots/v1.jpg" alt="Library of v1"><br>**Quest v1** | <img src="screenshots/rift.jpg" alt="Rift Core 2.0 with its Dash"><br>**Rift Core 2.0 (Dash)** |
| <img src="screenshots/oculus-home.jpg" alt="Oculus Home 1.0"><br>**Oculus Home 1.0** | <img src="screenshots/v57-library.jpg" alt="App Library of v57"><br>**v57 App Library** |

<p align="center"><img src="screenshots/in-game.jpg" width="75%" alt="The SteamVR menu open inside a running VR game"><br><b>The menu inside a running game</b> (a small test game), without patching it</p>

## What's New in v14

> **One APK, and Metulas' own boundary.** There is one `Metulas.apk` for every headset and phone. Your headset's own boundary is **off** while Metulas, or a game inside it, is open: Metulas draws its own, in the look of the menu you use. You start with a circle around you. Draw your room in the menu's Settings (Boundary, Guardian or Room Setup, depending on the version) before you walk around. Games that open as their own app still use the headset's boundary.

- **VR games always open inside Metulas, with the full menu in the game.** No patching, and no question first.
  - The menu in the game is now the real one of your version, also in SteamVR.
  - **32-bit games** work too. Metulas brings a small second app for them and asks once before it is installed.
  - Games that check that they are the original, like Gorilla Tag, open normally as their own app, with your account and your saves. Metulas tells you so first. Start them from Metulas, and the Meta button still opens its menu.
- **Walk through the menus with the joystick**, and press **A** to choose.
- **A real field of view.** The setting now zooms like in a PC game instead of adding a black border. Field of view and world scale are in the game's Video settings.
- **Photos and videos from a game show the menu too**, and carry the game's name.
- **Desktop:** sharing your PC's screen stays on when you go to another window.
- **v50** has the cursor, the sounds and a rounder dock like the original.
- **Fixed:** the menu after you quit a game (the SteamVR menu stayed away or did not react), the v57 bar that covered Resume and Quit, the keyboard in Metulas' own windows, the camera page, and games that crashed at the start.
- **New and still being tested:** hand tracking in games inside Metulas, and the headset as Bluetooth mouse and keyboard for your PC. Tell me in the [issues](https://github.com/stormwiwormPI/Metulas/issues) if they don't work for you.

<details>
<summary><b>What came with v13 and v13.1</b></summary>

- **The real SteamVR menu:** Valve's own pages from the Steam Frame's software instead of a remake, with Steam Frame controllers, SteamVR's room setup and its sounds and animations. Your Quest apps are the games in it.
- **New menu: v50**, which makes 8 menus.
- **A new setup, and the original ones** with their films, music and words. Do it again any time: **Settings → Power → Redo Setup**.
- **The menu inside games, without patching.** A game that opens inside Metulas has its own saves there.
- **One app for headsets and phones.** On a phone, VR games open inside Metulas too, with the phone as the headset.
- **Boundaries per version**, a faster Store, Media and Downloads, and the PC's screen in VR through the PC's browser.
- **v13.1:** no more crash at the start on some headsets (mostly Quest 3S), and changing the menu version no longer closes Metulas.

</details>

## What It Can Do

- **Boot & Home Environments:** Authentic boot screens and home environments across Oculus Home 1.0, Rift Core 2.0, Quest v1–v57, SteamVR's Aurora, and custom `.glb`/`.gltf` environments, with real mesh-based free-form teleportation and optional 3D Meta Avatar & planar-reflection Home Mirror.
- **Universal Menu & Multi-Era Shells:** Switch between 8 VR menus with era-accurate sounds, cursors, notifications, keyboards, controllers, and in-game overlays.
- **Multi-Account & Profile:** Up to 4 isolated local headset accounts with Display Name, `@username`, Bio, Profile Photo, customizable 3D Meta Avatar (32 presets with live mirror preview), and per-account App Sharing.
- **Store (SideQuest + itch.io):** Browse Games, Apps, Entertainment, Homes, itch.io, and Wishlist with live search, voice search, filter sidebar, full hero backdrop product pages, and direct background APK installation.
- **App Library:** App tiles with cached 16:9 banners, active-game blue ring highlight, custom thumbnail replacement & revert, sorting & filtering, and in-VR keyboard & voice search. VR games open inside Metulas, with the menu in the game.
- **People, Messaging & HD VR Calls:** Unique `@username` registry, global user discovery, synced profile photos, live Messaging across Quest, Rift, and SteamVR menus, persistent background **24 kHz HD** Party & Messenger calls (P2P + relay fallback), live Screen Sharing, group links, and Invite to Game.
- **Quick Settings, Voice Commands & Settings:** Real hardware brightness & volume sliders, system-wide **Mute Microphone**, headset & controller battery, **Voice Commands**, Switch View (Near/Far), Passthrough (color or greyscale), Night Display, Do Not Disturb, Photo/Video capture (with mic audio), Hand Tracking, **Menu Version**, **Redo Setup**, **Adjust Height**, real `72–120 Hz` refresh rate, Date & Time, Accessibility, and **Manage Storage** breakdown.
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
4. *(Optional)* For games that open as their own app: a 3D still of the game around the menu instead of your room. Run this once after each restart of the headset:
   ```bash
   adb shell 'CLASSPATH=$(pm path com.stormwiwormpi.metulas | cut -d: -f2) setsid app_process /system/bin com.stormwiwormpi.metulas.WindowServer >/dev/null 2>&1 </dev/null &'
   ```
   This starts a small helper with ADB's rights, which only Metulas can talk to. While a game runs that opens as its own app, it keeps small pictures of the directions you look in, and one more when you press the Meta button, so that the paused game stands all around you. It also opens normal apps in Metulas' windows. The pictures stay in the headset's memory and are never saved or sent.

Updating from v12 or v13 keeps your data. Coming from v12, Metulas runs its new setup once.

## Source Code & Building

Metulas is now open source! Contributions, bug reports, and pull requests are welcome.

### Repository Layout

- [`app/`](app/) — Main Android/OpenXR application source:
  - `app/java/com/stormwiwormpi/metulas/` — Java UI shells, game hosting (`GameHost`), window server (`WindowServer`), browser, store, social/calls, Bluetooth remote, setup, boundary (`Guard`), and SteamVR bridge (`SteamUi`).
  - `app/cpp/` — Native OpenXR + GLES 3.0 renderer (`main.cpp`), in-game OpenXR overlay shim (`xr_shim.cpp`), guardian/boundary renderer (`guard.h`, `walls.h`), hand/avatar rendering (`hands.h`, `mirror_avatar.h`), and Vulkan SPIR-V FOV warp (`fov_warp_spv.h`).
  - `app/assets/` — Authored web assets (browser new-tab pages, WebXR runtime shim, and PC screen-share page).
  - `app/res/`, `app/AndroidManifest.xml`, `app/proguard-rules.pro` — Android manifest, resources, and R8 rules.
- [`phone_vr/`](phone_vr/) — Built-in Phone / VR Box OpenXR runtime (`phone_xr.cpp`, `GameView.java`).
- [`games32/`](games32/) — Companion 32-bit (`armeabi-v7a`) helper APK for running 32-bit VR games inside Metulas.
- [`pc_link/`](pc_link/) — Windows desktop companion (`MetulasPcLink.cs`) for streaming your PC screen into VR.
- [`tools/`](tools/) — Direct SDK/NDK build scripts (`make_release.py`, `build_release.ps1`, `pack_assets.py`), firmware/environment asset converters, and the Steam Frame UI bridge (`tools/steam_frame/`).
- [`third_party/`](third_party/) — Open-source dependencies (Khronos OpenXR Loader and Google LiteRT, Apache 2.0).

### Prerequisites

- **Android SDK** (Build-Tools `36.0.0`, platform `android-36.1` or `android-3x`) — set `ANDROID_SDK_ROOT`
- **Android NDK** (e.g. `27.2.12479018`) — set `ANDROID_NDK_ROOT` / `ANDROID_NDK_HOME`
- **JDK 17** (or Android Studio JBR) — set `JAVA_HOME` / `METULAS_JAVA`
- **Python 3** (with `numpy` for fast `m.pak` asset packing)

### Assets Note

Proprietary third-party binary assets (Meta Quest firmware environments, icons, sounds, avatars, setup videos, and Valve's Steam Frame UI files) and signing keystores are intentionally excluded from this repository. To build a full APK locally:

- Supply your own Quest v44 firmware / environment APKs and Steam Frame recovery image, and run the extraction/conversion scripts in [`tools/`](tools/) (`prepare_assets.py`, `prepare_envs.py`, `tools/steam_frame/make_ui.py`), **or**
- Place an existing `Metulas.apk` in the repository root and run [`tools/make_release.py`](tools/make_release.py) to rebuild native code, Java/R8, `phone_vr`, and `games32` with your changes.

### Build Commands

- **Build APK (Windows, Python pipeline — builds native libs, `phone_vr`, `games32`, Java/R8, and signs):**
  ```powershell
  py tools/make_release.py
  ```
- **Build APK (Windows PowerShell or Bash direct pipeline):**
  ```powershell
  powershell -ExecutionPolicy Bypass -File tools/build_release.ps1
  ```
  ```bash
  ./build.sh
  ```
- **Build Metulas PC Link (Windows, uses built-in .NET Framework `csc.exe`):**
  ```cmd
  pc_link\build.cmd
  ```

## Credits & Third-Party Notices

- **Steam Frame Controller Models:** Based on CAD files © 2026 Valve Corporation, released under [CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/). Converted to 3D meshes for Metulas using [`tools/steam_frame/`](tools/steam_frame/) and distributed under the same license.
- **Open-Source Dependencies:**
  - Khronos OpenXR Loader ([Apache License 2.0](third_party/openxr/LICENSE)) — https://www.khronos.org/openxr/
  - Google LiteRT / TensorFlow Lite & Android NDK Native App Glue (Apache License 2.0)
- **Trademark & Affiliation Notice:** Metulas is an independent, unofficial, non-commercial fan project. It is not affiliated with, endorsed by, sponsored by, or officially connected with Valve Corporation, Meta Platforms, Inc., Oculus, or SideQuest. Steam, SteamVR, and Steam Frame are trademarks of Valve Corporation; Oculus, Meta, and Meta Quest are trademarks of Meta Platforms, Inc.

## License

Copyright © 2026 **stormie** (`@s.edits.storm`).

Metulas's source code is free software licensed under the **GNU General Public License v3.0 (GPL-3.0)**. You may use, study, modify, and redistribute it under the terms of the GPL-3.0 — see [LICENSE](LICENSE) for the full license text. Third-party components in [`third_party/`](third_party/) remain subject to their respective open-source licenses.
