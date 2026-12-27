/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.poweroffalarm.bridge;

import android.app.AlarmManager;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.util.Log;

public class NextAlarmReceiver extends BroadcastReceiver {
    private static final String TAG = "PowerOffAlarmBridge";
    private static final String PREFS_NAME = "poweroff_alarm_bridge";
    private static final String KEY_LAST_ALARM_TIME = "last_alarm_time";

    private static final String TARGET_PACKAGE = "com.qualcomm.qti.poweroffalarm";
    private static final String ACTION_SET = "org.codeaurora.poweroffalarm.action.SET_ALARM";
    private static final String ACTION_CANCEL = "org.codeaurora.poweroffalarm.action.CANCEL_ALARM";
    private static final String EXTRA_TIME = "time";

    @Override
    public void onReceive(Context context, Intent intent) {
        if (intent == null || intent.getAction() == null) {
            return;
        }

        final String action = intent.getAction();
        final boolean forceSync = Intent.ACTION_LOCKED_BOOT_COMPLETED.equals(action)
                || Intent.ACTION_TIME_CHANGED.equals(action)
                || Intent.ACTION_TIMEZONE_CHANGED.equals(action);
        if (!forceSync && !AlarmManager.ACTION_NEXT_ALARM_CLOCK_CHANGED.equals(action)) {
            return;
        }

        final AlarmManager am = context.getSystemService(AlarmManager.class);
        if (am == null) {
            Log.w(TAG, "AlarmManager unavailable");
            return;
        }

        final Context storageCtx = context.createDeviceProtectedStorageContext();
        final SharedPreferences prefs =
                storageCtx.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
        final long lastTime = prefs.getLong(KEY_LAST_ALARM_TIME, 0L);

        final AlarmManager.AlarmClockInfo next = am.getNextAlarmClock();
        final long nextTime = (next != null) ? next.getTriggerTime() : 0L;

        if (nextTime > 0L && (forceSync || nextTime != lastTime)) {
            sendAlarmIntent(context, ACTION_SET, nextTime);
            prefs.edit().putLong(KEY_LAST_ALARM_TIME, nextTime).apply();
        } else if (nextTime == 0L && lastTime > 0L) {
            sendAlarmIntent(context, ACTION_CANCEL, lastTime);
            prefs.edit().putLong(KEY_LAST_ALARM_TIME, 0L).apply();
        }
    }

    private static void sendAlarmIntent(Context context, String action, long time) {
        Log.d(TAG, action + " time=" + time);
        final Intent out = new Intent(action)
                .setPackage(TARGET_PACKAGE)
                .putExtra(EXTRA_TIME, time);
        context.sendBroadcast(out);
    }
}
