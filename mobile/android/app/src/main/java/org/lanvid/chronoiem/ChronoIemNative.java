/*
 * ChronoIEM Monitor v2.2.0 — Pure Java JNI Bridge (0 External Dependencies)
 * 100% Sovereign MIT License. Copyright (c) 2026 ChronoIEM / LanVid Contributors.
 */
package org.lanvid.chronoiem;

public final class ChronoIemNative {
    static {
        System.loadLibrary("chrono_iem_jni");
    }

    public static native boolean nativeStart(String serverIp, int audioPort, int ctrlPort, int busId, int profile,
                                             int dacRate, boolean chirpProbe);
    public static native void nativeStop();
    public static native void nativeSetHeadphoneStatus(int status);
    public static native String nativeGetStatusLine();
    public static native void nativeSetDiagPolicy(boolean enabled);
    public static native boolean nativeExportDiag(String outPath);
}
