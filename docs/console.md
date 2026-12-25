# Miyu WL 控制台（0.5.0）

`miyu-wl-ui` 是一个多页的 Waydroid 管理器，把 Waydroid Helper 的功能和
miyu-wl 的猫鼠键位能力放在同一个窗口：左边导航切页，顶栏是合成器与
Waydroid 的状态和启停按钮。

需要 root 的操作（写 `/var/lib/waydroid/waydroid.cfg`、装扩展、挂共享文件夹）
走 `miyu-wl-ctl`，由 polkit 策略 `org.miyuwl.ctl` 通过 `pkexec` 提权；其余
（启动 Waydroid 会话、列应用、启合成器、键位）以桌面用户身份直接执行。

## 页面

### 设备与应用
- 应用列表：`waydroid app list`，点一下 `waydroid app launch`。
- 安装 APK、导入 MuMu 键位。
- Waydroid：启动/停止会话、完整界面、初始化、升级镜像、重启容器。
- 合成器分辨率：任意宽高或 1280×720 / 1920×1080 / 2560×1440 预设。
- 日志路径与打开按钮。

### 键位
- 方案下拉（牛杰/莉莉/泰菲/莱恩/侦杰），切换即 `scheme NAME` 重载。
- 键位表、重新加载、可视化编辑器、HUD 开关（同 F12）。

### 属性
三类，对应 Waydroid Helper 的属性页：

1. **Persist**（运行中用 `waydroid prop set` 写，重启会话生效）：
   `persist.waydroid.multi_windows`、`cursor_on_subsurface`、`invert_colors`、
   `suspend`、`uevent`、`fake_touch`、`fake_wifi`、`width_padding`、`height_padding`、
   `width`、`height`。
2. **Privileged**（写 `waydroid.cfg` 的 `[properties]`）：`qemu.hw.mainkeys`、
   `ro.product.brand`、`manufacturer`、`model`、`device`。
3. **Waydroid 配置**：`mount_overlays`、`auto_adb`、`images_path`、`drm_device`。

「恢复默认」删掉 privileged 覆写。

### 扩展
目录来自 `waydroid-helper/extension-catalog`（`index.json`），内置 18 个：
houdini、ndk_translation、teto、litegapps/mindthegapps/opengapps、microg、
magisk/kitsune、smartdock/kvaesitso、widevine、hidestatusbar、mockgps、
waydroid-desktop-ime 等。

安装流程复刻 Helper：按 Android 版本与架构挑 release → 下载 EXTENSION、
hooks、源码（sha256 校验，断点续传）→ `fakeroot` 跑 recipe 的
`prepare`/`package` → 解到 `/var/lib/waydroid/overlay` → 执行
`pre_install`/`props`/`post_install` 钩子 → 记录到
`/var/lib/miyu-wl/extensions.json`。卸载删 overlay 文件、清属性、恢复 seccomp。

pkexec 会丢环境变量，所以 GUI 通过 `--proxy` 把 `https_proxy` 传给助手。

### 共享文件夹
- 添加：宿主机目录挂到 `~/.local/share/waydroid/data/media/0/<名字>`；
  有 `bindfs` 时用 `bindfs -u 1023 -g 1023` 让 Android 的 media_rw 可写。
- 列表来自 `/var/lib/miyu-wl/shared.json`；移除时卸载并删目录。

### 脚本
来自 `/usr/share/miyu-wl/scripts`（或 `/usr/local/share/...`），每个子目录
一份 `script.json`（name/description/entry_file）和可执行入口。内置三个：
修复 Android 目录权限、保存 Waydroid 日志、切换 Waydroid 应用图标。
环境里有 `WAYDROID_USER`/`WAYDROID_UID`。

### 日志
读取 `/tmp/miyu-wl.log`，可刷新、可用系统程序打开。

## 验证记录（2026-12-21）

- `miyu-wl-ctl props list/set/reset`：persist 写入能用 `waydroid prop get`
  读回；privileged 写入 `waydroid.cfg` 的 `[properties]`；`reset` 删覆写。
- 扩展：smartdock 1.14.2 安装成功（4 个文件入 overlay、`qemu.hw.mainkeys=1`
  进 cfg），卸载后文件与属性回退；hidestatusbar 0.0.3 装/卸同样通过。
- 共享文件夹：`/home/FFN/Downloads/miyu-share` 绑到 `media/0/testshare`，
  容器内 `waydroid shell ls /sdcard/testshare` 看到 README.txt，移除后干净。
- 脚本：`scripts list` 能列出三个内置脚本。
- GUI：PySide6 离屏加载 7 页窗口无报错。
