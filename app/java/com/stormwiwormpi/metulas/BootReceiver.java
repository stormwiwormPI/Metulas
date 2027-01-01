package com.stormwiwormpi.metulas;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

/** Starts the shell after the headset boots when "Start when the headset turns on" is enabled. */
public class BootReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context ctx, Intent intent) {
        if (!ctx.getSharedPreferences("v40shell", Context.MODE_PRIVATE).getBoolean("autostart", false)) return;
        try {
            // allowed from the background because the app holds "display over other apps"
            ctx.startActivity(new Intent(ctx, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        } catch (Exception ignored) {
        }
    }
}
