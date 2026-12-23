package com.fakeloc;

import android.location.Location;
import android.os.SystemClock;

import java.lang.reflect.Method;

/**
 * LSPlant hook callback. One instance is created per hooked method; lsplant
 * invokes {@link #callback(Object[])} in place of the original method.
 *
 * <p>The fake coordinates come from native code (system properties set by the
 * scrcpy server via `resetprop`), so the location is a plain `Location` built
 * with provider "gps" — NOT a mock provider — which means
 * {@code Location.isFromMockProvider()} returns false.
 */
public class LocationHook {
    public static final int GET_LAST_KNOWN_LOCATION = 0;
    public static final int GET_LAST_LOCATION = 1;
    public static final int IS_PROVIDER_ENABLED = 2;
    public static final int GET_BEST_PROVIDER = 3;

    /** Original method (set by native code via reflection). */
    public Method backup;
    /** Which method this instance is hooking (set by native code). */
    public int which;

    /** Native: returns {enabled(1/0), lat, lng, accuracy} read from sysprops. */
    private static native double[] nativeReadCoords();

    // Called by lsplant with args[0] == receiver (null for static), args[1..] == real args.
    public Object callback(Object[] args) throws Throwable {
        double[] c = nativeReadCoords();

        switch (which) {
            case IS_PROVIDER_ENABLED: {
                if (c != null && c[0] != 0.0) {
                    Object provider = args.length > 1 ? args[1] : null;
                    if (isSpoofableProvider(provider)) {
                        return Boolean.TRUE;
                    }
                }
                break;
            }
            case GET_BEST_PROVIDER: {
                if (c != null && c[0] != 0.0) {
                    return "gps";
                }
                break;
            }
            case GET_LAST_KNOWN_LOCATION:
            case GET_LAST_LOCATION: {
                Location loc = (c != null && c[0] != 0.0) ? buildLocation(c) : null;
                if (loc != null) {
                    return loc;
                }
                break;
            }
        }
        return invokeBackup(args);
    }

    private Object invokeBackup(Object[] args) throws Throwable {
        Object receiver = args[0];
        int n = args.length - 1;
        Object[] real = new Object[n];
        System.arraycopy(args, 1, real, 0, n);
        return backup.invoke(receiver, real);
    }

    private static boolean isSpoofableProvider(Object provider) {
        return "gps".equals(provider)
                || "network".equals(provider)
                || "passive".equals(provider)
                || "fused".equals(provider);
    }

    private static Location buildLocation(double[] c) {
        try {
            Location loc = new Location("gps");
            loc.setLatitude(c[1]);
            loc.setLongitude(c[2]);
            loc.setAccuracy((float) c[3]);
            loc.setTime(System.currentTimeMillis());
            loc.setElapsedRealtimeNanos(SystemClock.elapsedRealtimeNanos());
            return loc;
        } catch (Throwable t) {
            return null;
        }
    }
}
