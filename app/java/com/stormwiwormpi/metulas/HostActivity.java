package com.stormwiwormpi.metulas;

import android.app.Activity;
import android.os.Bundle;

/** The place of a game that runs inside Metulas (see GameHost). It is only seen when the game could not be started. */
public class HostActivity extends Activity {
    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        try { startActivity(new android.content.Intent().setClassName("com.stormwiwormpi.metulas", "com.stormwiwormpi.metulas.MainActivity").addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK)); } catch (android.content.ActivityNotFoundException ignored) { }
        finishAndRemoveTask();
    }
}
