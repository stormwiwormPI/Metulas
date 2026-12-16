# Metulas

Made by **stormie** (@s.edits.storm on TikTok)

Metulas.apk brings back the classic Oculus Quest v40/v41/v44 home environment and interface as a standalone VR app that runs on top of your headset's current system software.

**Supported Headsets:** Quest 1, Quest 2, Quest Pro, Quest 3, Quest 3S
**Package ID:** `com.stormwiwormpi.metulas`

## What's New in v7

- **Real 3D Meta Avatars & Physical Planar-Reflection Home Mirror:**
  - Full-body LOD0 official Quest 2 Avatars (32 selectable presets with high-res half-body portraits, matte PBR shading, live eye-blink animation, exact 2-bone arm IK with natural axial arm stretch, zero-squeeze forearm twist, gimbal-lock-free look-down body tracking, and 1:1 animated controller/hand fingers).
  - Real planar-reflection Home Mirror (off by default, toggleable in **First-Time Setup** or **Settings › Personalization › Avatar & Mirror**), featuring a sleek anodized bezel, horizontal X-axis arc dragging with thumbstick push-back up to `4.2 m` (never crowding your face), exact window-style white grab pill & easing, and direct tap-to-open v44 **Avatar Customization Menu**.
- **Full Multi-Account System & Authentic v44 Profile Menu:**
  - Authentic v44 **Profile** window (top-right **Switch Account**, live transparent half-body Meta Avatar on the right, circular PFP, Display Name, `@username`, Bio, **Edit Profile**, **Edit Avatar**, and optional **Set as Profile Photo**).
  - Authentic **Settings › Accounts › This Headset** screen supporting Admin + up to 3 Secondary accounts, **App Sharing** toggle, duplicate-username blocking (checked both locally and globally), and **full per-account isolation** (separate UIDs, friends, chats, blocked users, pinned/recent apps, themes, environments, mirror toggle, and app visibility).
  - Refined v44 Settings left category rail matching the panel background with an ultra-thin translucent vertical divider.
- **HD 24 kHz Voice Calls, Speaking-Only Rings, Screen Sharing & Invite to Game:**
  - Upgraded voice engine to wideband **24 kHz HD PCM** (direct LAN/P2P) and **16 kHz wideband µ-law** (relay fallback) with hardware AEC, Noise Suppression, AGC, and an `85 Hz` rumble filter — while keeping **100% backwards compatibility** with older callers.
  - Replaced static green borders with clean, smooth **speaking-only green outlines** driven by live mic/peer voice activity (never shown when muted or silent).
  - Added **Live Screen Sharing** right inside Messenger VR Calls (one tap to stream your live 16:9 VR view directly into the call stage, zero permission popups).
  - Added working **Invite to Game** in Messenger & Party calls: pick any installed VR game to invite your friend — recipients see an interactive **Join Game** banner if they also own/have the game installed, or a clear notice (sent back to the inviter too) if they don't.
- **Unskippable 2-Step First-Time Setup:**
  - First launch walks you through **Step 1 (Unique Username & Permissions)** and **Step 2 (Enable/Disable Avatar & Choose from 32 Meta Avatars with live mirror preview)**, locking out the Dock and other menus until setup is finished.
- **Startup, Sleep/Wake, Fade, Passthrough & Window Polish:**
  - **Fixed black screen when turning VR off and back on** (re-binds EGL context & FBOs on OpenXR resume, retries passthrough cleanly, prevents sleep focus-loss from hiding UI, and clears stale fade state).
  - **Fixed half-black / half-normal startup screen** (eliminated Adreno tiled-GPU VBO hazard on fades, aligned Quest 2/3/3S swapchain dimensions to multiples of 16, and fixed splash/GL state resets).
  - **Authentic Boot & Game Transitions:** Classic Oculus boot logo + reverbed startup chime → `1.2 s` black hold → smooth fade into Metulas; `0.4 s` dark screen entering a game; `0.9 s` black hold + fade exiting a game to Home; **zero black fade** when opening or closing menus.
  - **Passthrough Hands Over Menus:** Tracked hand meshes stay invisible in empty passthrough space and smoothly appear whenever you hold your hands in front of an open Metulas menu.
  - **Window & Pointer Fixes:** Fixed windows jumping backward when grabbed, allowed pulling menus comfortably closer, clamped the pointer dot cleanly onto the grab pill at maximum distance, gently scaled the cursor dot larger further away, and removed Quick Settings hover tooltips.
- **New Package ID & Hardened Release Build:** Migrated package ID to `com.stormwiwormpi.metulas` and compiled with hidden-visibility stripped native libraries, R8 bytecode obfuscation, and `M4X1` encrypted native assets.

## What It Can Do

- **Boot & Home Environments:** Classic Oculus boot screen and reverbed startup chime before loading into the v44 **Bubbles** environment or custom `.glb`/`.gltf` environments, with optional 3D Meta Avatar & planar-reflection Home Mirror.
- **Universal Menu (Dock):** Time, profile photo, battery, Wi-Fi, notifications, Explore, Store, People (with unread badge), Sharing, recent/pinned apps, live Party / Messenger call bar, and App Library.
- **Multi-Account & Profile:** Switch between up to 4 isolated local headset accounts, customize your Display Name, `@username`, Bio, Profile Photo, and 3D Meta Avatar, and control per-account App Sharing.
- **Store (Powered by SideQuest):** Browse Games, Apps, Entertainment, and Wishlist in a 1:1 v41 Store window with live search, voice search, Filter sidebar, ratings, and background APK downloads straight into your Library.
- **App Library:** v41/v44 app tiles with cached 16:9 banners, Recent/Name sorting, filtering (All, Oculus apps, Installed, Not installed, Unknown Sources), greyed-out uninstalled tiles, 1:1 Unknown Sources with policy banner and ⋮ menu, and in-VR keyboard search.
- **People, Messenger & HD VR Calls:** Unique `@username` registry, global **Suggested** user discovery, synced profile photos, full v44 Messenger (reactions, unsend, quick replies, muted threads, unread badges, long multi-line messages), persistent background **24 kHz HD** Party & Messenger calls (headset-to-headset P2P + automatic relay fallback + all 12 official Meta Party/Messenger sounds), **live Screen Sharing**, and **Invite to Game**.
- **Quick Settings & Settings:** Real hardware brightness & volume sliders, system-wide red **Mute Microphone** button, zero-command headset & controller battery, Switch View, Passthrough (with hands-over-menus), Night Display, Do Not Disturb, Photo/Video capture, Hand Tracking, **Adjust Height**, color-coded Storage breakdown, and classic v44 Settings.
- **Files, Browser (with WebXR) & Sharing:** 1:1 v41 Files app with APK install & ⋮ menus, v41 Browser with spatial audio, Private Mode, hold-trigger image download, and built-in 6DoF WebXR gameplay, plus photo/video capture saved to `Oculus/Screenshots` and `Oculus/VideoShots`.
- **Auto-Start (Optional):** Can launch automatically on headset boot (requires "Display over other apps").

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
   *(If upgrading from an older pre-v7 release, uninstall the previous `com.v40port.shell` package first.)*
3. *(Optional)* Grant hardware brightness and fast Meta-button log access via ADB (all standard permissions can also be allowed in-headset during first-time setup):
   ```bash
   adb shell appops set com.stormwiwormpi.metulas WRITE_SETTINGS allow
   adb shell pm grant com.stormwiwormpi.metulas android.permission.READ_LOGS
   ```

## License

Copyright © 2026 **stormie**. All rights reserved. See [LICENSE](LICENSE) for full end-user license terms, third-party open-source attributions (OpenXR / Android), and trademark disclaimers.
