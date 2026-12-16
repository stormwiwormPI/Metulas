# Metulas

Made by **stormie** (`@s.edits.storm` on TikTok)

`Metulas.apk` brings back the classic Oculus Quest v40/v41/v44 home environment and interface as a standalone VR app that runs on top of your headset's current system software.

**Supported Headsets:** Quest 1, Quest 2, Quest Pro, Quest 3, Quest 3S

## What's New in v5

- **Real Headset Hardware Brightness & System-Wide Mic Mute:** Quick Settings and `Settings › System › Display` brightness sliders adjust your Quest's real display brightness directly (enable **Modify System Settings** in `Settings › Security › Permissions` or via ADB). Added the firmware **Mute Microphone** toggle in Quick Settings (turns red when muted) that mutes your mic system-wide across games, Parties, and screen recordings.
- **1:1 Firmware v41 Files App:** Rebuilt from the original firmware layout with **Recent**, **Media**, **Downloads**, **Synced**, and **File location → This headset**, live search, Sort by (`Newest`, `Oldest`, `Largest`, `Smallest`, `Name`), Filter (`All`, `Photos`, `Videos`, `APKs`, `Folders`), Grid/List view, sharper v41 buttons, direct `.apk` installation, and working three-dots (`⋯` / `⋮`) context menus with Rename, Sync, Share, File Details, and Permanent Delete confirmation.
- **Authentic v41 Browser, Built-in 6DoF WebXR & Image Download:** Firmware-authentic v41 Oculus Browser with official New Tab and Private Mode start pages, Popular site icons, live My Stuff (History, Bookmarks, Saved For Later), Forward/Home/HTTPS padlock toolbar, Desktop/Mobile site toggle, direct `.apk` installs from Downloads, **hold trigger on any image to Download Image**, and a built-in zero-copy 6DoF WebXR engine so VR browser games (including embedded WebXR games on itch.io, HeyVR, Construct Arcade, and Moon Rider) play directly inside Metulas without opening Meta Browser.
- **Built-in v41 Store (Powered by SideQuest):** Full widescreen v41 Store with Games, Apps, Entertainment, Wishlist, Your Account, live search, voice search, right-hand `Filter by` sidebar (Genre, Rating, Play Mode, Player Mode, Deals & Sales), star & comfort ratings, and background APK downloading & installation straight into your App Library.
- **Worldwide People & Background Voice Parties:** Complete v41 People app with global **Suggested** discovery for v5+ users with a `@username`, friends list, search, filters, internet & local DMs, voice dictation, default profile avatar, and persistent background Party voice calls & invites with the authentic v41 unified dock Party/Mute/App bar.
- **Smoother Meta Button, Resume & Quest 3 / 3S Support:** Fixed pressing the Quest/Meta button after clicking Resume, eliminated multi-flash transitions and reduced latency when opening the menu in-game, clean return to Metulas after APK install/uninstall, native **Quest 3 / 3S Touch Plus** & **Quest Pro Touch Pro** OpenXR controller profiles, Quest 3 90 Hz swapchain tuning, multi-source controller battery reading, direct Notification Access settings shortcut, and firmware grey-box Settings dropdowns.
- **v41 App Library, Window Alignment & Polish:** Authentic greyed-out **Not installed** tiles, 1:1 **Unknown Sources** with policy banner and clickable `⋮` menu, level horizontal alignment across all 3 window slots, smooth zero-snap grabbing, head-proximity fade, **Settings › Accessibility › Mobility › Adjust Height**, color-coded v41 Storage bar, v41 shrinking white-dot cursor, hold-to-repeat keyboard keys, 3D surround audio, and background screen recording.

## What It Can Do

- **Boot & Home Environment:** Plays the classic Oculus boot screen and startup chime before loading into the v44 **Bubbles** home environment, or your own custom `.glb`/`.gltf` environment.
- **Universal Menu (Dock):** Displays time, profile photo, battery, Wi-Fi, notifications, Explore, Store, People, Sharing, your recent/pinned apps, active Party call bar, and the App Library.
- **Store:** Browse Games, Apps, Entertainment, and your Wishlist in a 1:1 v41 Store window with live search, filters, and direct background APK downloads straight into your Library.
- **App Library:** Features v41/v44 app tiles with cached 16:9 banners, sorting by Recent or Name, filtering (All, Oculus apps, Installed, Not installed, Unknown Sources), greyed-out uninstalled tiles, in-VR keyboard search, hover "Open" with last-used info, and a `⋮` menu to pin, view App Info, or uninstall.
- **People & Parties:** Set your `@username` during setup, discover other Metulas users in **Suggested**, add friends, chat, and run voice Parties over the internet or local Wi-Fi that stay connected in the background while playing other games.
- **Quick Settings & Settings:** Adjust real headset hardware brightness and volume, mute your mic across games & recordings, toggle Switch View (curved windows), Passthrough, Night Display, Do Not Disturb, Take Photo, Record Video, Hand Tracking, **Adjust Height** (`Settings › Accessibility › Mobility`), color-coded Storage breakdown, and classic v44 Settings with firmware dropdowns and built-in Wi-Fi controls.
- **Files, Browser (with WebXR) & Sharing:** 1:1 v41 Files app with APK installation and working three-dots menus, firmware-authentic v41 Browser with spatial audio, Private Mode, hold-to-download images, and built-in 6DoF WebXR gameplay, plus instant photo/video capture (mic + game audio) saved to `Oculus/Screenshots` and `Oculus/VideoShots`.
- **Controllers & Hand Tracking:** Quest 2 (ivory) or Quest 1 (matte black) Touch controllers with animated finger poses, native Quest 3 / 3S Touch Plus & hand tracking support, and v41 trigger cursor feedback.
- **Auto-Start (Optional):** Can launch automatically when your headset boots up (requires "Display over other apps" permission).

## Limitations

Because Metulas runs as a standard user app rather than replacing Horizon OS, Android restricts it from:
- Silently force-closing background VR apps or silently installing first-time APKs without system/root/ADB privileges
- Rendering an OpenXR 3D overlay directly inside another live VR game without switching activities
- Reading private Meta account credentials or downgrading system firmware

## How to Install & Use

1. **Download** `Metulas.apk` from the [Releases](https://github.com/stormwiwormPI/Metulas/releases) page.
2. **Sideload the APK** onto your Quest using ADB (via PC, SideQuest, or an on-headset file manager):
   ```bash
   adb install -r Metulas.apk
   ```
3. *(Optional)* Grant hardware brightness, controller battery, and fast Meta-button permissions via ADB:
   ```bash
   adb shell appops set com.v40port.shell WRITE_SETTINGS allow
   adb shell pm grant com.v40port.shell android.permission.DUMP
   adb shell pm grant com.v40port.shell android.permission.READ_LOGS
   ```
