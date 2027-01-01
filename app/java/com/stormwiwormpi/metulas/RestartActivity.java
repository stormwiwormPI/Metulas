package com.stormwiwormpi.metulas;

import android.app.Activity;
import android.content.ComponentName;
import android.content.Intent;
import android.os.Bundle;

/**
 * Starts Metulas again after a change of menu. It lives in a process of its own, so it survives the end of the old one, and as it is on the
 * screen itself, Android lets it open the new one without the permission to show over other apps.
 */
public class RestartActivity extends Activity {
    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        int pid = getIntent().getIntExtra("pid", 0);
        if (pid > 0) android.os.Process.killProcess(pid);
        startActivity(Intent.makeRestartActivityTask(new ComponentName(this, MainActivity.class)));
        finish();
        Runtime.getRuntime().exit(0);
    }
}
