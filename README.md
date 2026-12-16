# Metulas

Made by **stormie** (@s.edits.storm on TikTok)

Metulas.apk brings back the classic Oculus Quest v40/v41/v44 home environment and interface as a standalone VR app that runs on top of your headset's current system software.

**Supported Headsets:** Quest 1, Quest 2, Quest Pro, Quest 3, Quest 3S

## What's New in v6

- **Full Firmware v44 Messenger System & Messenger VR Calls:** Rebuilt Messenger inside People from the original v44 SocialPlatform firmware — featuring live message reactions (❤, 😆, 😮, 😢, 😠, 👍, 👎), message Unsend, 1-tap firmware Quick Reply chips, dynamic Send / Thumbs-Up composer, date-break dividers, unread badges on the Dock & Messenger tab, New Message recipient picker, Chat Settings popup (View profile, Audio call, Add to party, Mute notifications, Leave chat, Block/Unblock), blocked-user banner, and the dedicated v44 **Messenger Call** screen.
- **All 12 Official Meta Party & Messenger VR Sounds:** Fixed the outgoing calling ringback sound to use the real firmware ringback tone and wired every official v44 Party and Messenger sound accurately across calling, incoming ringtones, invite chimes, call connect, member join, member leave, hangup, and incoming messages.
- **Direct Headset-to-Headset Calling, Live PFP Sync & Long Multi-Line Chat:** Upgraded internet voice calls to automatically connect **directly headset-to-headset** (full 16 kHz audio with lower latency and no relay bottleneck), with seamless automatic fallback for strict networks and **full backwards compatibility** when calling friends on older Metulas versions. Also fixed Party Leader voice transmission, added live profile photo syncing across all users in People, and upgraded chat messages to multi-line wrapped scrollable bubbles (up to 1,000 characters).
- **1:1 Firmware v41 Files App:** Rebuilt from the original Quest firmware with **Recent**, **Media**, **Downloads**, **Synced**, and **File location → This headset**, live search, Sort & Filter, Grid/List view, sharper v41 button corners, direct .apk installation, and working three-dots (⋯ / ⋮) context menus.
- **Real Headset Brightness & System-Wide Red Mute Button:** Quick Settings and Settings › System › Display sliders adjust your headset's real hardware display brightness. Added the firmware **Mute Microphone** button in Quick Settings (turns red when muted) that mutes your mic system-wide across games, Parties, Messenger calls, and screen recordings.
- **Complete Setup Permissions & Zero-Command Controller Battery:** First-time Welcome setup includes all Security permissions upfront (Usage Access, All Files Access, Display Over Other Apps, Notification Access, and Modify System Settings), with zero-command controller battery detection.
- **Windowing, Resume & Grabbing Polish:** Fixed clicking buttons in side-slot windows, added a movable white grab pill beneath Quick Settings and Sharing, fixed close-up window grabbing so panels never snap away, fixed 1-click **Resume** so games never restart or require two clicks, eliminated in-game Meta-button black flashes, and kept permission & APK installer windows open cleanly.
- **Browser Hold-Trigger Image Download, Built-in 6DoF WebXR & Quest 3 / 3S Support:** Hold trigger on any image in the v41 Browser to download it to Downloads/, play WebXR games directly inside Metulas, and enjoy native **Quest 3 / 3S Touch Plus** and **Quest Pro** controller profiles with 90 Hz tuning.

## What It Can Do

- **Boot & Home Environment:** Plays the classic Oculus boot screen and startup chime before loading into the v44 **Bubbles** home environment, or your own custom .glb/.gltf environment.
- **Universal Menu (Dock):** Displays time, profile photo, battery, Wi-Fi, notifications, Explore, Store, People (with unread badge), Sharing, your recent/pinned apps, live Party / Messenger call bar, and the App Library.
- **Store (Powered by SideQuest):** Browse Games, Apps, Entertainment, and your Wishlist in a 1:1 v41 Store window with live search, voice search, Filter by sidebar, ratings, and background APK downloads straight into your Library.
- **App Library:** Features v41/v44 app tiles with cached 16:9 banners, sorting by Recent or Name, filtering (All, Oculus apps, Installed, Not installed, Unknown Sources), greyed-out uninstalled tiles, 1:1 Unknown Sources with policy banner and ⋮ menu, and in-VR keyboard search.
- **People, Messenger & Direct Headset-to-Headset Calls:** Set your @username during setup, discover other Metulas users in **Suggested**, see each other's synced profile photos, chat in the full v44 Messenger UI (reactions, unsend, quick replies, muted threads, unread badges), and run persistent background Party & Messenger voice calls directly headset-to-headset (with automatic relay fallback, backwards compatibility, and all 12 official Meta Party & Messenger VR sounds).
- **Quick Settings & Settings:** Adjust real headset hardware brightness and volume, mute your mic system-wide across games & recordings, view headset & controller battery, toggle Switch View, Passthrough, Night Display, Do Not Disturb, Take Photo, Record Video, Hand Tracking, **Adjust Height** (Settings › Accessibility › Mobility), color-coded Storage breakdown, and classic v44 Settings with firmware dropdowns and Wi-Fi controls.
- **Files, Browser (with WebXR) & Sharing:** 1:1 v41 Files app with APK installation and working three-dots menus, firmware-authentic v41 Browser with spatial audio, Private Mode, hold-to-download images, and built-in 6DoF WebXR gameplay, plus instant photo/video capture (mic + game audio) saved to Oculus/Screenshots and Oculus/VideoShots.
- **Controllers & Hand Tracking:** Quest 2 (ivory) or Quest 1 (matte black) Touch controllers with animated finger poses, native Quest 3 / 3S Touch Plus & hand tracking support, and v41 trigger cursor feedback.
- **Auto-Start (Optional):** Can launch automatically when your headset boots up (requires "Display over other apps" permission).

## Limitations

Because Metulas runs as a standard user app rather than replacing Horizon OS, Android restricts it from:
- Silently force-closing background VR apps or silently installing first-time APKs without system/root/ADB privileges
- Rendering an OpenXR 3D overlay directly inside another live VR game without switching activities
- Reading private Meta account credentials or downgrading system firmware

## How to Install & Use

1. **Download** Metulas.apk from the [Releases](https://github.com/stormwiwormPI/Metulas/releases) page.
2. **Sideload the APK** onto your Quest using ADB (via PC, SideQuest, or an on-headset file manager):
   ```bash
   adb install -r Metulas.apk
   ```
3. *(Optional)* Grant hardware brightness and fast Meta-button log access via ADB (all standard permissions can also be allowed in-headset during setup):
   ```bash
   adb shell appops set com.v40port.shell WRITE_SETTINGS allow
   adb shell pm grant com.v40port.shell android.permission.READ_LOGS
   ```