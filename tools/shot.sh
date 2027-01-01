#!/usr/bin/env bash
# Takes a headset screenshot through the system capture service (adb shell is allowed to) and
# saves it plus a 1000px copy to work/shots/<name>.jpg. Usage: tools/shot.sh <name>
export MSYS_NO_PATHCONV=1
ADB="$LOCALAPPDATA/Android/Sdk/platform-tools/adb.exe"
"$ADB" shell am startservice -n com.oculus.metacam/.capture.CaptureService -a TAKE_SCREENSHOT >/dev/null
sleep 4
f=$("$ADB" shell ls -t /sdcard/Oculus/Screenshots | head -1 | tr -d '\r')
mkdir -p work/shots
"$ADB" pull "/sdcard/Oculus/Screenshots/$f" "work/shots/$1.jpg" >/dev/null
python -I -c "from PIL import Image; im=Image.open('work/shots/$1.jpg'); im.thumbnail((1000,1000)); im.save('work/shots/$1_s.jpg')"
echo "work/shots/$1_s.jpg"
