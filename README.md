# Metulas

Made by **stormie** (`@s.edits.storm` on TikTok)

`metulas.apk` brings back the classic Oculus Quest v44 home environment and interface as a standalone VR app that runs on top of your headset's current system software.

**Supported Headsets:** Quest 1, Quest 2, Quest 3, Quest 3S

## What It Can Do

- **Boot & Home Environment:** Plays the classic Oculus boot screen and startup chime before loading into the v44 **Bubbles** home environment.
- **Universal Menu (Dock):** Displays time, profile, battery, Wi-Fi, notifications, Explore, Store, People, Sharing, your 3 most recent (or pinned) apps, and the App Library. You can reposition it using the grab bar.
- **App Library:** Features v44-style app tiles, sorting by Recent or Name, filtering (All, VR, 2D, Unknown Sources), in-VR keyboard search, hover "Open" with last-used info, and a `⋮` menu to pin apps to the dock, view App Info, or uninstall. Panels include close/minimize buttons and a grab bar.
- **Quick Settings:** Adjust volume and shell brightness, view battery/date, access Wi-Fi, Guardian, and Air Link tiles, or toggle Reset View, Passthrough, Night Display, Do Not Disturb, Take Photo, Record Video, and Hand Tracking.
- **Settings:** Classic v44 category grid with Search Settings that opens either Metulas's built-in pages or your headset's system settings.
- **Sharing:** Capture real photos and videos of your Metulas view, saved to `Oculus/Screenshots` and `Oculus/VideoShots` (or `Pictures/Oculus` and `Movies/Oculus` if "All files access" isn't granted).
- **Resume Card:** Automatically displays a Resume card for the last app you launched from Metulas when you return.
- **Controllers & Hand Tracking:** Renders the classic Touch controller model with animated finger poses for trigger and grip, plus full hand-tracking support with your headset's hand mesh.
- **Auto-Start (Optional):** Can launch automatically when your headset boots up (requires "Display over other apps" permission).

## Limitations

Because Metulas runs as a standard user app rather than replacing Horizon OS, Android restricts it from:
- Running other apps *inside* Metulas or forwarding controller input into them
- Opening its menu over an active game when pressing the menu (`☰`) button
- Recording or screenshotting other apps
- Reading your Meta account details or downgrading system firmware

## How to Install & Use

1. **Download** `metulas.apk` from this repository.
2. **Sideload the APK** onto your Quest using ADB (via PC, SideQuest, or an on-headset file manager):
   ```bash
   adb install metulas.apk