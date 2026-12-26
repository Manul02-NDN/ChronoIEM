/*
 * ChronoIEM Monitor v2.2.0 — MediaPlayback Foreground Service
 * Keeps WifiLock (WIFI_MODE_FULL_LOW_LATENCY), Partial WakeLock, and AAudio MMAP alive with screen off!
 * 100% Sovereign MIT License. Copyright (c) 2026 ChronoIEM / LanVid Contributors.
 */
package org.lanvid.chronoiem;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.IBinder;
import android.os.PowerManager;

public class ChronoIemForegroundService extends Service {
    private static final String CHANNEL_ID = "chronoiem_stage_channel";
    private WifiManager.WifiLock wifiLock;
    private PowerManager.WakeLock wakeLock;

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        NotificationManager nm = (NotificationManager) getSystemService(Context.NOTIFICATION_SERVICE);
        if (nm != null) {
            NotificationChannel ch = new NotificationChannel(CHANNEL_ID, "ChronoIEM Stage Monitor",
                    NotificationManager.IMPORTANCE_LOW);
            nm.createNotificationChannel(ch);
        }
        Notification notif = new Notification.Builder(this, CHANNEL_ID)
                .setContentTitle("ChronoIEM Stage Monitor Active")
                .setContentText("Ultra-Low-Latency AAudio MMAP (< 5 ms)")
                .setSmallIcon(android.R.drawable.ic_lock_silent_mode_off)
                .build();

        if (Build.VERSION.SDK_INT >= 29) {
            startForeground(1001, notif, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK);
        } else {
            startForeground(1001, notif);
        }

        WifiManager wm = (WifiManager) getApplicationContext().getSystemService(Context.WIFI_SERVICE);
        if (wm != null && wifiLock == null) {
            wifiLock = wm.createWifiLock(WifiManager.WIFI_MODE_FULL_LOW_LATENCY, "ChronoIEM:StageLowLat");
            wifiLock.setReferenceCounted(false);
            wifiLock.acquire();
        }
        PowerManager pm = (PowerManager) getSystemService(Context.POWER_SERVICE);
        if (pm != null && wakeLock == null) {
            wakeLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "ChronoIEM:AudioWake");
            wakeLock.setReferenceCounted(false);
            wakeLock.acquire();
        }
        return START_STICKY;
    }

    @Override
    public void onDestroy() {
        if (wifiLock != null && wifiLock.isHeld()) wifiLock.release();
        if (wakeLock != null && wakeLock.isHeld()) wakeLock.release();
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
