#!/usr/bin/env bash
# Installs Metulas.apk on the connected headset and grants everything it needs, so nothing asks for permission:
# controller battery + app watching (DUMP), notifications (notification listener), all files access (captures,
# Files), display over other apps (start on boot, coming back after an app closes). Then starts it.
set -euo pipefail
export MSYS_NO_PATHCONV=1
ADB="${ADB:-$LOCALAPPDATA/Android/Sdk/platform-tools/adb.exe}"
PKG=com.stormwiwormpi.metulas
cd "$(dirname "$0")/.."
"$ADB" install -r Metulas.apk
"$ADB" shell pm grant $PKG android.permission.DUMP
"$ADB" shell cmd notification allow_listener $PKG/$PKG.NotifListener
"$ADB" shell appops set $PKG MANAGE_EXTERNAL_STORAGE allow
"$ADB" shell appops set $PKG SYSTEM_ALERT_WINDOW allow
"$ADB" shell pm grant $PKG android.permission.PACKAGE_USAGE_STATS
"$ADB" shell appops set $PKG GET_USAGE_STATS allow   # dumpsys activity (coming back after a game, Guardian mode)
# no force-stop: Android switches off an app's accessibility service (the Meta button) when it is force-stopped;
# installing already restarts the app
"$ADB" shell am start -n $PKG/.MainActivity
echo "Metulas installed and started"
