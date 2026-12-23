// Native property reader for the fakeloc Xposed module.
// Reads fakeloc.* system properties via __system_property_get, which is a
// native API and is not affected by hidden-API restrictions.
#include <jni.h>
#include <stdlib.h>
#include <sys/system_properties.h>

JNIEXPORT jdoubleArray JNICALL
Java_com_fakeloc_xposed_MainHook_nativeReadCoords(JNIEnv *env, jclass clazz) {
    (void) clazz;
    double out[4] = {0.0, 0.0, 0.0, 10.0};
    char buf[PROP_VALUE_MAX] = {0};

    if (__system_property_get("persist.sys.fakeloc.enabled", buf) > 0 && buf[0] == '1') {
        out[0] = 1.0;
    }
    if (__system_property_get("persist.sys.fakeloc.lat", buf) > 0) {
        out[1] = strtod(buf, NULL);
    }
    if (__system_property_get("persist.sys.fakeloc.lng", buf) > 0) {
        out[2] = strtod(buf, NULL);
    }
    if (__system_property_get("persist.sys.fakeloc.accuracy", buf) > 0) {
        out[3] = strtod(buf, NULL);
    }

    jdoubleArray arr = (*env)->NewDoubleArray(env, 4);
    if (arr != NULL) {
        (*env)->SetDoubleArrayRegion(env, arr, 0, 4, out);
    }
    return arr;
}
