# Metulas

Made by **stormie** (`@s.edits.storm` on TikTok)

`Metulas.apk` brings back the classic Oculus Quest v40/v41/v44 home environment and interface as a standalone VR app that runs on top of your headset's current system software.

**Supported Headsets:** Quest 1, Quest 2, Quest 3, Quest 3S

## What's New in v5

- **Real Headset Hardware Brightness:** The Quick Settings and Settings › System › Display brightness slider now adjusts your Quest's actual display brightness (enable **Modify System Settings** in `Settings › Security › Permissions`, or via ADB).
- **Authentic v41 Browser & Built-in 6DoF WebXR:** Firmware-authentic v41 Oculus Browser with official New Tab and Private Mode start pages, Popular site icons, live My Stuff (History, Bookmarks, Saved For Later), Forward/Home/HTTPS padlock toolbar, Desktop/Mobile site toggle, direct `.apk` installs from Downloads, and a built-in zero-copy 6DoF WebXR engine so VR browser games (including embedded WebXR games on itch.io, HeyVR, Construct Arcade, and Moon Rider) play directly inside Metulas without opening Meta Browser.
- **Built-in v41 Store (Powered by SideQuest):** Full widescreen v41 Store with Games, Apps, Entertainment, Wishlist, Your Account, live search, voice search, right-hand `Filter by` sidebar (Genre, Rating, Play Mode, Player Mode, Deals & Sales), star & comfort ratings, and background APK downloading & installation straight into your App Library.
- **Worldwide People & Background Voice Parties:** Complete v41 People app with global **Suggested** discovery for v5+ users with a `@username`, friends list, search, filters, internet & local DMs, voice dictation, default profile avatar, and persistent background Party voice calls & invites with the authentic v41 unified dock Party/Mute/App bar.
- **v41 App Library Upgrades:** Authentic greyed-out **Not installed** tiles with download badges when apps are uninstalled, **Unknown Sources** recreated 1:1 with the policy banner and clickable `⋮` menu, stricter multi-source game thumbnail matching, and **Scroll to top** pill.
- **Level Window Alignment, Accessibility & v41 Polish:** Perfectly level horizontal alignment across all 3 window slots, smooth zero-snap grabbing, Quest-style head-proximity fade, closing & reopening the menu follows where you look while preserving your custom layout, **Settings › Accessibility › Mobility › Adjust Height**, color-coded v41 Storage bar, firmware hover tooltips, and true v41 floating notification pop-ups.
- **3D Surround Audio & Background Recording:** Spatialized 3D audio for Browser media, video playback, and UI sounds; background screen recording stays ready across clips without repeatedly asking for screen share; plus improved stability when launching VR and 2D apps and opening system permission dialogs.
- **v41 Cursor & Keyboard Polish:** Solid white dot cursor that smoothly shrinks to 70% on trigger pull, hold-to-repeat keys on the virtual keyboard, and refined Light Mode & Quick Settings clock styling.

## What It Can Do

- **Boot & Home Environment:** Plays the classic Oculus boot screen and startup chime before loading into the v44 **Bubbles** home environment, or your own custom `.glb`/`.gltf` environment.
- **Universal Menu (Dock):** Displays time, profile photo, battery, Wi-Fi, notifications, Explore, Store, People, Sharing, your recent/pinned apps, active Party call bar, and the App Library.
- **Store:** Browse Games, Apps, Entertainment, and your Wishlist in a 1:1 v41 Store window with live search, filters, and direct background APK downloads straight into your Library.
- **App Library:** Features v41/v44 app tiles with cached 16:9 banners, sorting by Recent or Name, filtering (All, Oculus apps, Installed, Not installed, Unknown Sources), greyed-out uninstalled tiles, in-VR keyboard search, hover "Open" with last-used info, and a `⋮` menu to pin, view App Info, or uninstall.
- **People & Parties:** Set your `@username` during setup, discover other Metulas users in **Suggested**, add friends, chat, and run voice Parties over the internet or local Wi-Fi that stay connected in the background while playing other games.
- **Quick Settings & Settings:** Adjust real headset hardware brightness and volume, toggle Switch View (curved windows), Passthrough, Night Display, Do Not Disturb, Take Photo, Record Video, Hand Tracking, **Adjust Height** (`Settings › Accessibility › Mobility`), color-coded Storage breakdown, and classic v44 Settings with selection mini-menus and built-in Wi-Fi controls.
- **File Manager, Browser (with WebXR) & Sharing:** Built-in v41 File Manager with APK installation, firmware-authentic v41 Browser with spatial audio, Private Mode, and built-in 6DoF WebXR gameplay, plus instant photo/video capture (mic + game audio) saved to `Oculus/Screenshots` and `Oculus/VideoShots`.
- **Controllers & Hand Tracking:** Quest 2 (ivory) or Quest 1 (matte black) Touch controllers with animated finger poses, Quest 3 hand tracking, and v41 trigger cursor feedback.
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
3. *(Optional)* Grant hardware brightness permission right away via ADB (or enable **Modify System Settings** inside `Settings › Security › Permissions`):
   ```bash
   adb shell appops set com.v40port.shell WRITE_SETTINGS allow
   ```
