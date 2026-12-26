/*
 * ChronoIEM Monitor v2.1 — Native Android Kotlin UI (Pure Android SDK, 0 External Dependencies!)
 * Features:
 *   - WifiManager.WIFI_MODE_FULL_LOW_LATENCY + ConnectivityManager.bindProcessToNetwork(wifi)
 *   - AudioManager Wired Low-Lat vs Bluetooth Warning banner
 *   - 4 One-Handed Stage Dark (#1F1F1F) Tabs: Connect & Latency | Stage More-Me | Full Mixer | My Ear FX
 * 100% Sovereign MIT License. Copyright (c) 2026 ChronoIEM / LanVid Contributors.
 */
package org.lanvid.chronoiem

import android.app.Activity
import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.media.AudioDeviceInfo
import android.media.AudioManager
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.net.NetworkRequest
import android.net.wifi.WifiManager
import android.os.Build
import android.os.Bundle
import android.view.MotionEvent
import android.view.View

class ChronoIemActivity : Activity() {
    private var wifiLock: WifiManager.WifiLock? = null
    private var activeTab = 0 // 0=Connect, 1=More-Me, 2=Full Mixer, 3=My Ear FX
    private var bluetoothWarn = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        acquireLowLatencyWifi()
        bindStageWifiNetwork()
        bluetoothWarn = detectBluetoothOutput()
        setContentView(StageCanvasView(this))
    }

    private fun acquireLowLatencyWifi() {
        val wm = applicationContext.getSystemService(Context.WIFI_SERVICE) as? WifiManager ?: return
        val mode = if (Build.VERSION.SDK_INT >= 29) WifiManager.WIFI_MODE_FULL_LOW_LATENCY
                   else WifiManager.WIFI_MODE_FULL_HIGH_PERF
        wifiLock = wm.createWifiLock(mode, "ChronoIEM:LowLat").apply {
            setReferenceCounted(false)
            acquire()
        }
    }

    private fun bindStageWifiNetwork() {
        val cm = getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager ?: return
        val req = NetworkRequest.Builder()
            .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
            .build()
        cm.requestNetwork(req, object : ConnectivityManager.NetworkCallback() {
            override fun onAvailable(network: Network) {
                cm.bindProcessToNetwork(network)
            }
        })
    }

    private fun detectBluetoothOutput(): Boolean {
        val am = getSystemService(Context.AUDIO_SERVICE) as? AudioManager ?: return false
        for (dev in am.getDevices(AudioManager.GET_DEVICES_OUTPUTS)) {
            if (dev.type == AudioDeviceInfo.TYPE_BLUETOOTH_A2DP ||
                dev.type == AudioDeviceInfo.TYPE_BLUETOOTH_SCO ||
                (Build.VERSION.SDK_INT >= 31 && dev.type == AudioDeviceInfo.TYPE_BLE_HEADSET)) {
                return true
            }
        }
        return false
    }

    override fun onDestroy() {
        wifiLock?.release()
        super.onDestroy()
    }

    private inner class StageCanvasView(ctx: Context) : View(ctx) {
        private val bgPaint = Paint().apply { color = Color.parseColor("#1F1F1F") }
        private val cardPaint = Paint().apply { color = Color.parseColor("#262626") }
        private val accentPaint = Paint().apply { color = Color.parseColor("#2F81F7") }
        private val warnPaint = Paint().apply { color = Color.parseColor("#D93832") }
        private val textPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.parseColor("#EAECEF")
            textSize = 36f
            textAlign = Paint.Align.CENTER
        }
        private val tabs = arrayOf("Connect", "More-Me", "Mixer", "My Ear FX")

        override fun onDraw(canvas: Canvas) {
            canvas.drawRect(0f, 0f, width.toFloat(), height.toFloat(), bgPaint)
            if (bluetoothWarn) {
                canvas.drawRect(16f, 16f, width - 16f, 96f, warnPaint)
                canvas.drawText("BLUETOOTH WARNING (+80 ms) — Use Wired USB-C IEM!", width * 0.5f, 68f, textPaint)
            }
            val topY = if (bluetoothWarn) 112f else 24f
            canvas.drawRect(24f, topY, width - 24f, height - 150f, cardPaint)
            canvas.drawText("ChronoIEM v2.1 Turbo — ${tabs[activeTab]}", width * 0.5f, topY + 80f, textPaint)

            val tw = width.toFloat() / 4f
            for (i in 0 until 4) {
                val p = if (i == activeTab) accentPaint else cardPaint
                canvas.drawRect(i * tw + 6f, height - 130f, (i + 1) * tw - 6f, height - 16f, p)
                canvas.drawText(tabs[i], i * tw + tw * 0.5f, height - 60f, textPaint)
            }
        }

        override fun onTouchEvent(ev: MotionEvent): Boolean {
            if (ev.action == MotionEvent.ACTION_DOWN && ev.y >= height - 130f) {
                activeTab = (ev.x / (width / 4f)).toInt().coerceIn(0, 3)
                invalidate()
                return true
            }
            return super.onTouchEvent(ev)
        }
    }
}
