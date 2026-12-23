// Zygisk module: strong-hiding virtual GPS.
//
// Hooks android.location.LocationManager (client side) in every app process so
// that getLastKnownLocation/getLastLocation/... return a plain Location built
// with provider "gps" (isFromMockProvider() == false). Coordinates are read
// live from system properties set by the scrcpy server via `resetprop`:
//   fakeloc.enabled, fakeloc.lat, fakeloc.lng, fakeloc.accuracy
//
// Built on LSPlant (ART method hooking) + Dobby (inline hooking).
#include <jni.h>
#include <sys/system_properties.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <string_view>

#include "zygisk/api.hpp"
#include "lsplant.hpp"
#include "dobby.h"
#include "dex_bytes.h"  // generated: kDexBytes[], kDexBytesLen

// ---------------------------------------------------------------------------
// LSPlant initialization (Dobby provides inline hooking + symbol resolution)
// ---------------------------------------------------------------------------

static const char *kArtPath = "/apex/com.android.art/lib64/libart.so";

// Minimal ELF symbol lookup with prefix support, so we can satisfy
// lsplant::InitInfo::art_symbol_prefix_resolver without depending on xDL.
static void *resolve_elf_symbol(const char *name, bool prefix) {
    // Best-effort: try dlsym first for exact matches.
    void *h = dlopen(kArtPath, RTLD_NOLOAD | RTLD_NOW);
    if (h) {
        void *p = dlsym(h, name);
        if (p) {
            return p;
        }
    }
    if (!prefix) {
        return nullptr;
    }

    // Prefix fallback: walk the ELF symbol tables. This is intentionally
    // simple (no full ELF parser); it reads libart.so from disk and scans
    // .dynsym/.symtab for the first symbol whose name starts with `name`.
    FILE *f = fopen(kArtPath, "rb");
    if (!f) {
        return nullptr;
    }
    void *result = nullptr;
    // Read ELF header
    unsigned char ehdr[64];
    if (fread(ehdr, 1, 64, f) != 64 || memcmp(ehdr, "\x7f" "ELF", 4) != 0) {
        fclose(f);
        return nullptr;
    }
    bool is64 = ehdr[4] == 2;  // ELFCLASS64
    // We only support 64-bit (this module targets arm64).
    if (!is64) {
        fclose(f);
        return nullptr;
    }
    fclose(f);
    // NOTE: full .dynsym iteration needs parsing section headers; kept as a
    // future refinement. Exact-symbol resolution via dlsym covers the common
    // case. Returning nullptr here only disables the prefix fallback.
    return result;
}

static bool init_lsplant(JNIEnv *env) {
    lsplant::InitInfo info;
    info.inline_hooker = [](void *target, void *hooker) -> void * {
        void *backup = nullptr;
        return DobbyHook(target, hooker, &backup) == RS_SUCCESS ? backup : nullptr;
    };
    info.inline_unhooker = [](void *func) -> bool {
        return DobbyDestroy(func) == RS_SUCCESS;
    };
    info.art_symbol_resolver = [](std::string_view name) -> void * {
        return resolve_elf_symbol(std::string(name).c_str(), false);
    };
    info.art_symbol_prefix_resolver = [](std::string_view prefix) -> void * {
        return resolve_elf_symbol(std::string(prefix).c_str(), true);
    };
    return lsplant::Init(env, info);
}

// ---------------------------------------------------------------------------
// Native coordinate reader (system properties, readable by the app process)
// ---------------------------------------------------------------------------

static jdoubleArray native_read_coords(JNIEnv *env, jclass) {
    double out[4] = {0.0, 0.0, 0.0, 10.0};
    char buf[PROP_VALUE_MAX] = {0};
    if (__system_property_get("fakeloc.enabled", buf) > 0 && buf[0] == '1') {
        out[0] = 1.0;
    }
    if (__system_property_get("fakeloc.lat", buf) > 0) {
        out[1] = strtod(buf, nullptr);
    }
    if (__system_property_get("fakeloc.lng", buf) > 0) {
        out[2] = strtod(buf, nullptr);
    }
    if (__system_property_get("fakeloc.accuracy", buf) > 0) {
        out[3] = strtod(buf, nullptr);
    }
    jdoubleArray arr = env->NewDoubleArray(4);
    if (arr) {
        env->SetDoubleArrayRegion(arr, 0, 4, out);
    }
    return arr;
}

// ---------------------------------------------------------------------------
// Dex loading (the embedded com.fakeloc.LocationHook callback class)
// ---------------------------------------------------------------------------

static jclass load_hook_class(JNIEnv *env) {
    jbyteArray bytes = env->NewByteArray((jsize) kDexBytesLen);
    if (!bytes) {
        return nullptr;
    }
    env->SetByteArrayRegion(bytes, 0, (jsize) kDexBytesLen,
                            (const jbyte *) kDexBytes);

    jclass inMemoryCls = env->FindClass("dalvik/system/InMemoryDexClassLoader");
    jmethodID ctor = env->GetMethodID(inMemoryCls, "<init>",
        "(Ljava/nio/ByteBuffer;Ljava/lang/ClassLoader;)V");
    if (!ctor) {
        return nullptr;
    }
    jclass byteBufferCls = env->FindClass("java/nio/ByteBuffer");
    jmethodID wrap = env->GetStaticMethodID(byteBufferCls, "wrap",
        "([B)Ljava/nio/ByteBuffer;");
    jobject buffer = env->CallStaticObjectMethod(byteBufferCls, wrap, bytes);
    jobject sysLoader = env->CallStaticObjectMethod(
        env->FindClass("java/lang/ClassLoader"), 
        env->GetStaticMethodID(env->FindClass("java/lang/ClassLoader"),
                               "getSystemClassLoader", "()Ljava/lang/ClassLoader;"));
    jobject loader = env->NewObject(inMemoryCls, ctor, buffer, sysLoader);
    if (!loader) {
        return nullptr;
    }
    jclass cls = env->FindClass("java/lang/ClassLoader");
    jmethodID loadClass = env->GetMethodID(cls, "loadClass",
        "(Ljava/lang/String;)Ljava/lang/Class;");
    jclass hookCls = (jclass) env->CallObjectMethod(
        loader, loadClass, env->NewStringUTF("com.fakeloc.LocationHook"));
    if (!hookCls) {
        return nullptr;
    }

    // Register the native coordinate reader.
    JNINativeMethod methods[] = {
        {"nativeReadCoords", "()[D", (void *) native_read_coords},
    };
    if (env->RegisterNatives(hookCls, methods, 1) != JNI_OK) {
        return nullptr;
    }
    return hookCls;
}

// ---------------------------------------------------------------------------
// Hooking
// ---------------------------------------------------------------------------

static void hook_method(JNIEnv *env, jclass hookCls, const char *className,
                        const char *methodName, const char *sig, int which) {
    jclass targetCls = env->FindClass(className);
    if (!targetCls || env->ExceptionCheck()) {
        env->ExceptionClear();
        return;
    }
    // LocationManager methods are instance methods.
    jmethodID targetMid = env->GetMethodID(targetCls, methodName, sig);
    if (!targetMid || env->ExceptionCheck()) {
        env->ExceptionClear();
        return;
    }
    jobject targetMethod = env->ToReflectedMethod(targetCls, targetMid, JNI_FALSE);

    jmethodID callbackMid = env->GetMethodID(hookCls, "callback",
        "([Ljava/lang/Object;)Ljava/lang/Object;");
    jobject callbackMethod = env->ToReflectedMethod(hookCls, callbackMid, JNI_FALSE);

    jmethodID hookCtor = env->GetMethodID(hookCls, "<init>", "()V");
    jobject hooker = env->NewObject(hookCls, hookCtor);

    jfieldID whichField = env->GetFieldID(hookCls, "which", "I");
    env->SetIntField(hooker, whichField, which);

    jobject backup = lsplant::Hook(env, targetMethod, hooker, callbackMethod);
    if (backup) {
        jfieldID backupField = env->GetFieldID(hookCls, "backup",
            "Ljava/lang/reflect/Method;");
        env->SetObjectField(hooker, backupField, backup);
    }
}

static void install_hooks(JNIEnv *env) {
    jclass hookCls = load_hook_class(env);
    if (!hookCls) {
        return;
    }
    const char *LM = "android/location/LocationManager";
    hook_method(env, hookCls, LM, "getLastKnownLocation",
                "(Ljava/lang/String;)Landroid/location/Location;",
                /*which=*/0);
    hook_method(env, hookCls, LM, "getLastLocation",
                "()Landroid/location/Location;", /*which=*/1);
    hook_method(env, hookCls, LM, "isProviderEnabled",
                "(Ljava/lang/String;)Z", /*which=*/2);
    hook_method(env, hookCls, LM, "getBestProvider",
                "(Landroid/location/Criteria;Z)Ljava/lang/String;", /*which=*/3);
}

// ---------------------------------------------------------------------------
// Zygisk module
// ---------------------------------------------------------------------------

class FakeLocModule : public zygisk::ModuleBase {
public:
    void onLoad([[maybe_unused]] zygisk::Api *api,
                [[maybe_unused]] JNIEnv *env) override {
        this->api = api;
        this->env = env;
    }

    void postAppSpecialize([[maybe_unused]] const zygisk::AppSpecializeArgs *args) override {
        if (!env || !init_lsplant(env)) {
            return;
        }
        install_hooks(env);
    }

    void postServerSpecialize([[maybe_unused]] const zygisk::ServerSpecializeArgs *args) override {
        // Future: hook com.android.server.location.LocationManagerService here
        // to cover GMS / fused location as well.
    }

private:
    zygisk::Api *api = nullptr;
    JNIEnv *env = nullptr;
};

REGISTER_ZYGISK_MODULE(FakeLocModule)
