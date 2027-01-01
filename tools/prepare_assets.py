"""Copy everything the shell needs out of the extracted v44 firmware into the app tree (app/assets, app/res_gen).
Run after payload_dump.py, ext4x.py and the convert_*.py tools (build.sh does all of it)."""
import os, sys, shutil, zipfile
sys.path.insert(0, os.path.dirname(__file__))
from axml2vector import decode

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
W = os.path.join(ROOT, 'work44')
FS = os.path.join(W, 'fs')
APP = os.path.join(ROOT, 'app')
A = os.path.join(APP, 'assets'); R = os.path.join(APP, 'res_gen')
for d in (A, R): shutil.rmtree(d, ignore_errors=True)


def put(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    open(path, 'wb').write(data)


# startup chime (/system/media/audio/ui/startup.wav)
put(f'{A}/sounds/startup.wav', open(f'{FS}/system/media/audio/ui/startup.wav', 'rb').read())
# every VrShell UI / keyboard sound
vs = zipfile.ZipFile(f'{FS}/system/priv-app/VrShell/VrShell.apk')
for n in vs.namelist():
    if n.startswith('assets/audio/') and n.endswith('.ogg'):
        put(f'{A}/sounds/' + n.rsplit('/', 1)[1], vs.read(n))
# system camera / recording / tick sounds (/system/product/media/audio/ui)
for n in ['camera_click.ogg', 'camera_focus.ogg', 'VideoRecord.ogg', 'VideoStop.ogg', 'Effect_Tick.ogg']:
    put(f'{A}/sounds/{n}', open(f'{FS}/system/product/media/audio/ui/{n}', 'rb').read())
# SystemUX notification toast sound
ux = zipfile.ZipFile(f'{FS}/system/priv-app/SystemUX/SystemUX.apk')
put(f'{A}/sounds/oc_notif_toast.wav', ux.read('res/raw/oc_notif_toast.wav'))

# home environment (convert_env.py) and Quest 2 controller + hand poses (convert_controller.py, convert_hand_poses.py)
shutil.copytree(os.path.join(W, 'conv', 'controllers'), f'{A}/controllers')

# v44 system icon set: vector drawables from SystemResource.apk
ICONS = '''apps_filled_48 store_filled_24 explore_filled_24 internet_filled_24 tv_filled_24 friends_filled_24
share_filled_24 settings_filled_24 wifi_on_filled_24 wifi_off_filled_24 battery_full_filled_24
battery_eightypercent_filled_24 battery_sixtypercent_filled_24 battery_fortypercent_filled_24
battery_twentypercent_filled_24 battery_tenpercent_filled_24 battery_charge_filled_24 pass_through_filled_24
guardian_filled_24 oculus_airlink_filled_24 do_not_disturb_on_filled_24 move_filled_24 environment_filled_24
volume_on_filled_24 volume_off_filled_24 close_filled_24 headset_filled_24 info_filled_24 camera_filled_24
video_capture_filled_24 profile_filled_48 oculus_filled_48 check_alt_filled_24 unknown_sources_filled_24
notifications_filled_24 search_filled_24 chevron_down_filled_24 file_filled_24 view_gallery_filled_24
play_circle_filled_24 screen_brightness_on_filled_24 hand_tracking_filled_24 more_vertical_filled_24
trash_filled_24 add_filled_24 keyboard_back_filled_24 keyboard_filled_24 arrow_up_circle_filled_24
touch_2_left_filled_24 touch_2_right_filled_24 night_mode_filled_24 edit_filled_24 desktop_filled_24
accessibility_filled_24 privacy_filled_24 lock_filled_24 experiments_filled_24 storage_filled_24
arrow_left_filled_24 stop_circle_filled_24 headset_casting_filled_24 close_circle_filled_24 bug_filled_24 more_horizontal_filled_24
microphone_off_filled_24 chevron_right_filled_24 bluetooth_filled_24 play_filled_24 pause_filled_24 image_filled_24
video_camera_filled_24 notifications_filled_24 calendar_filled_24 font_scaling_filled_24 check_circle_filled_24
tips_filled_24 home_filled_24 profile_circle_filled_24 list_view_filled_24'''.split()
sr = zipfile.ZipFile(f'{FS}/system/priv-app/SystemResource/SystemResource.apk')
names = set(sr.namelist())
for n in ICONS:
    src = f'res/drawable-anydpi-v21/oc_icon_{n}.xml'
    if src not in names: print('missing icon', n); continue
    put(f'{R}/drawable/v40_{n}.xml', decode(sr.read(src)).encode())

# old Oculus Home launcher icon as our app icon
vh = zipfile.ZipFile(f'{FS}/system/app/VrHome/VrHome.apk')
put(f'{R}/mipmap-xxxhdpi/ic_launcher.png', vh.read('res/mipmap-xxxhdpi-v4/ic_launcher.png'))
print('assets ready:', sum(len(f) for _, _, f in os.walk(A)), 'asset files,', len(ICONS), 'icons')
