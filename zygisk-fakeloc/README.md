# fakeloc — 虚拟 GPS（强隐藏）Zygisk 模块

在**所有 App 进程**内 hook `android.location.LocationManager`，让
`getLastKnownLocation()` / `getLastLocation()` / `isProviderEnabled()` 等返回
伪造坐标。返回的 `Location` 用 `new Location("gps")` 构造（**不是** mock
provider），因此 `Location.isFromMockProvider() == false`，绕过了最常见的定位检测。

坐标来自系统属性（`fakeloc.enabled/lat/lng/accuracy`），由 scrcpy 服务端通过
Magisk `resetprop` 写入；模块在每次调用时实时读取，**选点后运行中的 App 立即生效**。

## 与阶段 1 的区别

| | 阶段 1（mock location） | 阶段 2（本模块） |
|---|---|---|
| `isFromMockProvider()` | `true`（可被检测） | `false` |
| 覆盖范围 | 仅 `gps` provider 直连 | 所有走 `LocationManager` 的 App |
| 实现 | `addTestProvider` | ART 方法 hook（LSPlant） |

## 架构

```
scrcpy 地图 → POST /v1/location → scrcpy 服务端
    ├─ 写 /data/local/tmp/fake_loc.json        （阶段 0/1，供调试）
    └─ su -c resetprop fakeloc.* ...           （阶段 2，控制通道）

App 进程（zygote fork）→ Zygisk 加载本模块 → postAppSpecialize
    → LSPlant::Init（Dobby 内联 hook + ART 符号解析）
    → 加载内嵌 dex（LocationHook 回调类）
    → hook LocationManager.getLastKnownLocation / getLastLocation / ...
    → 回调内 nativeReadCoords() 读系统属性 → 构造 Location("gps") 返回
```

## 关键设计点

### 1. 控制通道用系统属性，不用 `/data/local/tmp` 文件

App 进程（SELinux `untrusted_app`）**读不了** `/data/local/tmp/fake_loc.json`
（`shell_data_file` 域）。实测 `magisk resetprop` 设置的属性可被任意进程读取，
因此用系统属性作为控制通道，且天然支持运行时热更新。

### 2. 强隐藏的核心

`new Location("gps")` + `setLatitude/setLongitude/...` 构造出的 Location 不经过
mock provider，`isFromMockProvider()` 恒为 `false`。这是阶段 1 `addTestProvider`
（会被打上 mock 标记）做不到的。

### 3. 当前只 hook 客户端 `LocationManager`

覆盖「直接走原生定位 API」的 App。走 GMS 融合定位（`FusedLocationProviderClient`）
或 OPPO `com.oplus.location` 的 App 需要再 hook 服务端
`com.android.server.location.LocationManagerService`（`postServerSpecialize`，已预留）。

## 构建

**难点：LSPlant 的编译。** LSPlant 的 CMake 需要 Google 的 **`cxx` C++23 模块
工具链**（`find_package(cxx REQUIRED)`），普通 NDK **没有**这个包，因此无法直接用
NDK 编译 LSPlant。

两条路：

1. **用 LSPosed 的构建环境编 LSPlant**（或从其产物里取 `liblsplant.a`）。
2. **改用现成 LSPosed + Xposed 模块**（见下），工作量小得多。

LSPlant 就绪后，本模块的构建：

```bash
export NDK=/path/to/android-ndk
export ANDROID_JAR=$ANDROID_SDK_ROOT/platforms/android-36/android.jar
export D8=$ANDROID_SDK_ROOT/build-tools/36.0.0/d8
./build.sh
# 产出 build/fakeloc-zygisk.zip
```

安装：

```bash
adb push build/fakeloc-zygisk.zip /data/local/tmp/
adb shell su -c "magisk --install-module /data/local/tmp/fakeloc-zygisk.zip"
adb reboot
```

## 服务端配合（阶段 2 的 scrcpy 改动，尚未实现）

`Device.setFakeLocation()` 除写文件外，还要用 `su` 写系统属性：

```java
String cmd = String.format(Locale.US,
    "resetprop fakeloc.enabled %d && resetprop fakeloc.lat %.7f && "
    + "resetprop fakeloc.lng %.7f && resetprop fakeloc.accuracy %.2f",
    enabled ? 1 : 0, lat, lng, (double) accuracy);
Runtime.getRuntime().exec(new String[]{"su", "-c", cmd});
```

（`resetprop` 位于 `/product/bin/resetprop`，Magisk 提供；scrcpy 服务端以 shell
UID 运行，`su` 默认被 Magisk 授权。）

## 更轻量的替代路径（推荐先试）

如果 LSPosed（或其 fork）在你的 Android 16 上可用，**用 LSPosed + 一个 Xposed
模块**远比自制 Zygisk+LSPlant 省事——hook 逻辑完全相同，但不需要编译 LSPlant。
Xposed 模块只需一个 Java 类（`IXposedHookLoadPackage` + `findAndHookMethod`）。

## 验证

1. 安装模块并重启后，`logcat | grep -i fakeloc` 应无报错。
2. 用测试 App 断言 `Location.isFromMockProvider() == false`。
3. 打开高德/Google Maps，看定位是否跳到选点。

## 局限 / TODO

- 尚未 hook `LocationManagerService`（覆盖 GMS 融合定位），`postServerSpecialize` 已预留。
- `resolve_elf_symbol` 的「前缀符号解析」目前是占位（精确符号用 `dlsym` 已覆盖常见情况），
  完整实现需要解析 libart.so 的 `.dynsym/.symtab`。
- 网络层 IP/基站/Wi-Fi 反查无法靠本地 hook 伪造（需 VPN 级方案）。
