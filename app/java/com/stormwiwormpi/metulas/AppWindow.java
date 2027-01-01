package com.stormwiwormpi.metulas;

import android.app.Activity;

/** An installed 2D app inside a Metulas window. */
final class AppWindow {
    final String name, pkg, status;
    final Offscreen view;

    AppWindow(Activity act, Apps.App a, int w, int h, Runnable onFrame, Runnable failed) {
        name = a.label;
        pkg = a.pkg;
        status = "Opening " + a.label + "…";
        view = new Offscreen(act, w, h, onFrame, a.component.flattenToString(), failed);
    }

    void back() {
        long t = android.os.SystemClock.uptimeMillis();
        for (int k = 0; k < 2; k++) view.key(new android.view.KeyEvent(t, t, k, android.view.KeyEvent.KEYCODE_BACK, 0, 0, android.view.KeyCharacterMap.VIRTUAL_KEYBOARD, 0, 0, android.view.InputDevice.SOURCE_KEYBOARD));
    }

    void release() { view.release(); }
}
