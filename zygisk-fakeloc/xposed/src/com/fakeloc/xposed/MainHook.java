package com.fakeloc.xposed;

import android.location.Location;
import android.location.LocationListener;
import android.location.LocationRequest;
import android.os.CancellationSignal;
import android.os.Looper;
import android.os.SystemClock;

import java.util.concurrent.Executor;
import java.util.function.Consumer;

import de.robv.android.xposed.IXposedHookLoadPackage;
import de.robv.android.xposed.XC_MethodHook;
import de.robv.android.xposed.XposedBridge;
import de.robv.android.xposed.XposedHelpers;
import de.robv.android.xposed.callbacks.XC_LoadPackage;

public class MainHook implements IXposedHookLoadPackage {

    static {
        try {
            System.loadLibrary("fakeloc");
        } catch (Throwable t) {
            try {
                XposedBridge.log("[fakeloc] loadLibrary failed: " + t);
            } catch (Throwable ignored) {
            }
        }
    }

    private static native double[] nativeReadCoords();

    private static void log(String msg) {
        try {
            XposedBridge.log("[fakeloc] " + msg);
        } catch (Throwable ignored) {
        }
    }

    @Override
    public void handleLoadPackage(XC_LoadPackage.LoadPackageParam lpparam) {
        if ("android".equals(lpparam.packageName)) {
            hookServerSide(lpparam.classLoader);
            return;
        }

        Class<?> lm = XposedHelpers.findClass(
                "android.location.LocationManager", lpparam.classLoader);

        // getLastKnownLocation(String)
        XposedHelpers.findAndHookMethod(lm, "getLastKnownLocation", String.class,
                new XC_MethodHook() {
                    @Override
                    protected void beforeHookedMethod(MethodHookParam param) {
                        Location loc = spoofLocation();
                        if (loc != null) {
                            log("getLastKnownLocation(" + param.args[0] + ") -> fake");
                            param.setResult(loc);
                        }
                    }
                });

        // getLastLocation()
        try {
            XposedHelpers.findAndHookMethod(lm, "getLastLocation", new XC_MethodHook() {
                @Override
                protected void beforeHookedMethod(MethodHookParam param) {
                    Location loc = spoofLocation();
                    if (loc != null) {
                        log("getLastLocation() -> fake");
                        param.setResult(loc);
                    }
                }
            });
        } catch (Throwable ignored) {
        }

        // getCurrentLocation(String, CancellationSignal, Executor, Consumer) (API 30+)
        try {
            XposedHelpers.findAndHookMethod(lm, "getCurrentLocation",
                    String.class, CancellationSignal.class, Executor.class, Consumer.class,
                    new XC_MethodHook() {
                        @Override
                        protected void beforeHookedMethod(MethodHookParam param) {
                            final Location loc = spoofLocation();
                            if (loc != null) {
                                log("getCurrentLocation(String) -> fake");
                                @SuppressWarnings("unchecked")
                                Consumer<Location> consumer = (Consumer<Location>) param.args[3];
                                Executor executor = (Executor) param.args[2];
                                if (consumer != null) {
                                    if (executor != null) {
                                        executor.execute(new Runnable() {
                                            public void run() { consumer.accept(loc); }
                                        });
                                    } else {
                                        consumer.accept(loc);
                                    }
                                    param.setResult(null);
                                }
                            }
                        }
                    });
        } catch (Throwable ignored) {
        }

        // getCurrentLocation(LocationRequest, CancellationSignal, Executor, Consumer) (API 31+)
        try {
            XposedHelpers.findAndHookMethod(lm, "getCurrentLocation",
                    LocationRequest.class, CancellationSignal.class, Executor.class, Consumer.class,
                    new XC_MethodHook() {
                        @Override
                        protected void beforeHookedMethod(MethodHookParam param) {
                            final Location loc = spoofLocation();
                            if (loc != null) {
                                log("getCurrentLocation(LocationRequest) -> fake");
                                @SuppressWarnings("unchecked")
                                Consumer<Location> consumer = (Consumer<Location>) param.args[3];
                                Executor executor = (Executor) param.args[2];
                                if (consumer != null) {
                                    if (executor != null) {
                                        executor.execute(new Runnable() {
                                            public void run() { consumer.accept(loc); }
                                        });
                                    } else {
                                        consumer.accept(loc);
                                    }
                                    param.setResult(null);
                                }
                            }
                        }
                    });
        } catch (Throwable ignored) {
        }

        // isProviderEnabled(String)
        XposedHelpers.findAndHookMethod(lm, "isProviderEnabled", String.class,
                new XC_MethodHook() {
                    @Override
                    protected void beforeHookedMethod(MethodHookParam param) {
                        if (isEnabled()) {
                            String p = (String) param.args[0];
                            if ("gps".equals(p) || "network".equals(p) || "passive".equals(p)
                                    || "fused".equals(p)) {
                                param.setResult(true);
                            }
                        }
                    }
                });

        // requestLocationUpdates(String, long, float, LocationListener)
        try {
            XposedHelpers.findAndHookMethod(lm, "requestLocationUpdates",
                    String.class, long.class, float.class, LocationListener.class,
                    new XC_MethodHook() {
                        @Override
                        protected void beforeHookedMethod(MethodHookParam param) {
                            feedListener(param, (LocationListener) param.args[3]);
                        }
                    });
        } catch (Throwable ignored) {
        }

        // requestLocationUpdates(String, long, float, LocationListener, Looper)
        try {
            XposedHelpers.findAndHookMethod(lm, "requestLocationUpdates",
                    String.class, long.class, float.class, LocationListener.class, Looper.class,
                    new XC_MethodHook() {
                        @Override
                        protected void beforeHookedMethod(MethodHookParam param) {
                            feedListener(param, (LocationListener) param.args[3]);
                        }
                    });
        } catch (Throwable ignored) {
        }

        // requestLocationUpdates(LocationRequest, LocationListener, Looper) (API 30+)
        try {
            XposedHelpers.findAndHookMethod(lm, "requestLocationUpdates",
                    LocationRequest.class, LocationListener.class, Looper.class,
                    new XC_MethodHook() {
                        @Override
                        protected void beforeHookedMethod(MethodHookParam param) {
                            feedListener(param, (LocationListener) param.args[1]);
                        }
                    });
        } catch (Throwable ignored) {
        }
    }

    private void feedListener(XC_MethodHook.MethodHookParam param, LocationListener listener) {
        Location loc = spoofLocation();
        if (loc != null && listener != null) {
            log("requestLocationUpdates -> fake");
            listener.onLocationChanged(loc);
            param.setResult(null);
        }
    }

    // ---- server-side (system_server) hooks: single choke point for all location ----
    private void hookServerSide(ClassLoader cl) {
        log("SERVER hook init in system_server");
        // LocationManagerService.getLastLocation(LastLocationRequest, CallerIdentity, int) -> Location
        try {
            XposedHelpers.findAndHookMethod(
                    "com.android.server.location.LocationManagerService", cl,
                    "getLastLocation",
                    "android.location.LastLocationRequest",
                    "android.location.util.identity.CallerIdentity",
                    int.class,
                    new XC_MethodHook() {
                        @Override
                        protected void beforeHookedMethod(MethodHookParam param) {
                            Location loc = spoofLocation();
                            if (loc != null) {
                                log("SERVER getLastLocation -> fake");
                                param.setResult(loc);
                            }
                        }
                    });
            log("SERVER getLastLocation hook OK");
        } catch (Throwable t) {
            log("hook getLastLocation failed: " + t);
        }

        // LocationProviderManager.onReportLocation(boolean, Location) : providers report here
        try {
            XposedHelpers.findAndHookMethod(
                    "com.android.server.location.provider.LocationProviderManager", cl,
                    "onReportLocation",
                    boolean.class, Location.class,
                    new XC_MethodHook() {
                        @Override
                        protected void beforeHookedMethod(MethodHookParam param) {
                            Location loc = spoofLocation();
                            if (loc != null && param.args.length > 1) {
                                log("SERVER onReportLocation -> fake");
                                param.args[1] = loc;
                            }
                        }
                    });
            log("SERVER onReportLocation hook OK");
        } catch (Throwable t) {
            log("hook onReportLocation failed: " + t);
        }
    }

    private static Location spoofLocation() {
        double[] c = coords();
        if (c == null) {
            return null;
        }
        try {
            Location loc = new Location("gps");
            loc.setLatitude(c[0]);
            loc.setLongitude(c[1]);
            loc.setAccuracy((float) c[2]);
            loc.setTime(System.currentTimeMillis());
            loc.setElapsedRealtimeNanos(SystemClock.elapsedRealtimeNanos());
            return loc;
        } catch (Throwable t) {
            return null;
        }
    }

    private static boolean isEnabled() {
        double[] c = coords();
        return c != null;
    }

    private static double[] coords() {
        try {
            double[] c = nativeReadCoords();
            if (c == null || c.length < 4 || c[0] == 0.0) {
                return null;
            }
            return new double[]{c[1], c[2], c[3]};
        } catch (Throwable t) {
            log("nativeReadCoords failed: " + t);
            return null;
        }
    }
}
