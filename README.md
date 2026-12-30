# OpenRGB Audio Flash Plugin

OpenRGB 原生插件（C++ / Qt），支持 **音乐联动、固定颜色、关灯，以及机箱和键盘的分区灯效编排**。

不占用音频线、不用麦克风（也可以选麦克风）：插件通过 **WASAPI Loopback** 采集 Windows 正在输出的声音，计算响度与节奏重音（onset），然后直接通过 OpenRGB 的 RGBController 接口逐灯写入颜色——所以不需要再单独跑 SDK 客户端，也不再依赖 Python。音频源可选：跟随默认播放设备、指定播放/采集设备，或者**只采集某一个应用的声音**（如 `cloudmusic.exe`）。

默认效果：**#66CCFF 浅蓝色，跟随鼓点/重音闪烁**，重音瞬间冲到最亮再快速回落。

![Audio Flash 灯效编辑器](docs/screenshot.jpg)

> 已测试：技嘉 Z890M AORUS ELITE WIFI7 ICE（主板板载 + ARGB 风扇）、OpenRGB 1.1、Qt 6.8.3 / MSVC 2022、Windows 11。只要求 OpenRGB 能驱动你的设备。

---

## 目录

- [功能特性](#功能特性)
- [工作原理](#工作原理)
- [环境要求](#环境要求)
- [编译](#编译)
- [安装到 OpenRGB](#安装到-openrgb)
- [使用说明](#使用说明)
- [配置保存](#配置保存)
- [调参指南](#调参指南)
- [常见问题 FAQ](#常见问题-faq)
- [项目结构](#项目结构)
- [已知限制](#已知限制)
- [License](#license)

---

## 功能特性

- 🎵 **系统音频回环采集**：WASAPI Loopback 直接读默认播放设备，浏览器 / 音乐软件 / 游戏 / 视频的声音都联动，不需要麦克风。
- 🎚️ **音频源可选**：下拉框可选「默认播放设备（自动跟随）」「指定播放设备」「某个应用（仅此应用）」或「麦克风 / 线路输入」；点「刷新」重新扫描设备和正在发声的应用。选择会被记住，重启 OpenRGB 后自动恢复。
- 🎯 **单应用采集（进程回环）**：用 Windows 的 `AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK` 只统计目标应用（含其子进程，如浏览器播放器进程）的声音，其他软件的声音不会触发灯光。应用源按 **exe 文件名**保存，应用关闭再打开会自动绑定新进程，不用重新选择。
- ▶️ **开机自动恢复**：记住上次的启动/停止状态（默认启动闪烁）；OpenRGB 启动后自动开始联动并自动绑定保存的音频源，点「停止闪烁」可让它下次保持关闭。
- ⚡ **节奏触发式闪烁**：慢速平均响度做突增检测（onset）——鼓点/重音瞬间冲到最亮，再用可调的回落时间常数衰减；持续音乐只保留较低底亮，所以是“闪”而不是一直亮。
- 🔁 **自适应音量**：慢速峰值跟踪归一化响度，系统音量大小都能触发。
- 🎨 **自定义颜色**：预设色块、Hex 输入框、系统调色板任选；默认 `#66CCFF`。
- 🖥️ **内嵌 OpenRGB 的标签页**：「基础控制」保留原来的颜色、亮度、音乐响应、实时电平和音频源选择。「灯效编辑器」提供设备树、屏幕预览和时间轴。
- 🎞️ **分区灯效与关键帧**：按机箱、键盘和其他设备分组，可继续选择单台设备、OpenRGB 分区、子段或逐颗灯珠。每个区域独立编排颜色、亮度、过渡和音乐响应。
- 🚀 **跟随设备热拔插**：OpenRGB 重新扫描设备后自动刷新控制器列表（`ResourceManagerUpdated`）。
- 💾 **设置自动保存**：所有改动写入 OpenRGB 的设置文件（`AudioFlashPlugin` key），重启 OpenRGB 沿用。
- 🪟 **纯 Win32 音频采集**：用 `IAudioClient` + `AUDCLNT_STREAMFLAGS_LOOPBACK`，单应用用 `ActivateAudioInterfaceAsync("VAD\\Process_Loopback")`，不引第三方音频库；设备回环支持 float32 / int16 / int32 混合格式，进程回环自动转换为 48 kHz 双声道 16-bit PCM。
- 🎛️ **托盘菜单**：OpenRGB 托盘菜单里有 `Audio Flash → 启动闪烁 / 停止闪烁`。
- 📦 **依赖极少**：只依赖 Qt Core/Gui/Widgets 和 Win32 自带库（ole32、user32、gdi32、ws2_32、mmdevapi）。

---

## 工作原理

```
音频源（默认播放设备 / 指定设备 / 单应用进程回环 / 采集设备）
        │  WASAPI IAudioCaptureClient 每包取 PCM（~20ms 一块）
        ▼
RMS 响度 ──► 慢速峰值 peak（τ=1.8s）──► level = rms/peak ──► 基础亮度 base（「音乐底亮」）
        └──► 慢速平均 avg （τ=0.8s）──► ratio = rms/avg  ──► 重音触发 onset（「灵敏度」）
        ▼
target = max(base, onset)
        │  起亮快（τ=0.02s），回落用「闪烁回落」τ（0.05~0.50s，默认 0.14s）
        ▼
env += (target - env) × (1 - exp(-dt/τ))
        │
        ▼
bright = min + (max - min) × env^1.35      （min=「静音底光」，max=「最大亮度」）
color  = 选定颜色 × bright
        │  controller->SetAllColors(color); controller->UpdateLEDs();
        ▼
OpenRGB 中所有支持 Direct 模式的控制器（主板板载 + ARGB 插针等）
```

算法常量在 `src/AudioFlashTab.cpp` 顶部：

| 常量 | 默认 | 说明 |
|---|---|---|
| `ATTACK_TAU` | 0.02 s | 重音到达时冲亮快慢 |
| `PEAK_TAU` | 1.8 s | 自适应峰值记忆长度 |
| `AVG_TAU` | 0.8 s | 重音检测的滑动平均窗口 |
| `PEAK_FLOOR` | 0.02 | 峰值下限（防放大底噪） |
| `SILENCE_RMS` | 0.003 | 静音阈值（约 -50 dBFS） |
| `ONSET_RANGE` | 0.5 | 越过触发比值到全亮所需增量 |
| `GAMMA` | 1.35 | 亮度曲线，越大亮暗对比越强 |

### 音频源类型

`AudioCapture::ListSources()` 每次打开面板或点「刷新」时扫描并填进下拉框：

| 下拉框条目 | 内部 id | 采集方式 |
|---|---|---|
| 默认播放设备（自动跟随） | `""`（空） | 每次打开 / 设备失效时重新取默认播放设备，做 WASAPI Loopback；换耳机、蓝牙音箱自动跟随 |
| 🔊 某个播放设备 | 设备 id（`{0.0.0...}`） | 对该指定播放设备做 Loopback，即使它不是系统默认设备 |
| 🎵 某个应用（仅此应用） | `appname:<exe>` | 进程回环（`ActivateAudioInterfaceAsync` + `VAD\Process_Loopback`），只采集该进程及其子进程的输出，自动转 48 kHz 立体声 16-bit PCM |
| 🎤 某个采集设备 | 设备 id（`{0.0.1...}`） | 普通共享模式采集（麦克风 / 线路输入），不做 Loopback |

- 应用列表来自当前所有活动播放设备上的音频会话（`IAudioSessionManager2`），按 exe 名去重，显示 exe 文件名（如 `cloudmusic.exe（仅此应用）`）。应用要先播放过声音、创建了音频会话，才会出现在列表里。
- 应用源保存为 `appname:<exe>`（例如 `appname:cloudmusic.exe`），不是 PID。采集线程按 exe 名解析当前进程：优先选拥有音频会话的进程，其次选同名进程中 PID 最小的主进程；应用退出后状态栏显示「应用 xxx.exe（未运行，等待启动）」，每 0.5 秒重试，**应用重新打开会自动绑定新 PID**，不需要点「刷新」重新选择。运行中应用被杀掉也会自动回到等待并在重新打开后重新绑定。
- 旧版本保存的 `app:<PID>` 在升级后首次启动时如果该进程还在运行，会自动迁移成 `appname:<exe>`；如果进程已经退出，选回「默认播放设备」或重新选一次应用即可。
- 设备打开失败 / 被拔出时会显示「(音频设备不可用)」并自动重试，不会让采集线程退出。

---

## 环境要求

- **Windows 11 / Windows 10 64 位**（WASAPI Loopback；单应用进程回环需要系统提供 `ActivateAudioInterfaceAsync` 进程回环 API，已在 Windows 11 测试）。
- **OpenRGB 1.1**（插件 API v5，`OPENRGB_PLUGIN_API_VERSION = 5`）。更老的 OpenRGB（0.9 / 1.0）插件 API 版本不同，ABI 不兼容，**不要混用**。
- **OpenRGB 以 GUI 模式运行**（`OpenRGB.exe` 或 `OpenRGB.exe --server`）。纯 `--server` 无窗口模式**不会**扫描加载插件。
- 编译需要：**Qt 6.8.x msvc2022_64**（含 qmake/moc）+ **MSVC 2022 Build Tools**（vcvarsall.bat / nmake）。官方 OpenRGB 1.1 也是用 Qt 6.8.3 + MSVC 2022 构建，用同一套能保证 ABI 一致。
- 不要同时运行其他会抢灯控的软件（技嘉 GCC 里的 RGB Fusion、Windows 动态光效等）。

---

## 编译

仓库里已经自带编译所需的 OpenRGB SDK 头文件（`sdk/`，从 OpenRGB 1.1 源码复制的 `OpenRGBPluginInterface.h`、`RGBController/`、`nlohmann/json` 等），**不需要克隆 OpenRGB 整个工程**。

1. 安装 Qt 6.8.3（msvc2022_64）与 MSVC 2022 Build Tools（可只装「使用 C++ 的桌面开发」工作负载）。
2. 编辑 `scripts/build_plugin.bat` 顶部的两个路径（或用环境变量 `QT_DIR` / `VCVARS` 指定）：
   - `QT_DIR`：例如 `C:\Qt\6.8.3\msvc2022_64`
   - `VCVARS`：例如 `C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat`
3. 运行：
   ```bat
   scripts\build_plugin.bat
   ```
   成功会打印 `BUILD OK`，产物为 `src\release\AudioFlashPlugin.dll`。

手动编译等价于（在 `src\` 目录）：

```bat
call "<vcvarsall.bat>" x64
set PATH=<QT_DIR>\bin;%PATH%
qmake AudioFlashPlugin.pro CONFIG+=release
nmake
```

> 重新编译前记得关闭正在运行的 OpenRGB，否则 DLL 可能被占用。
> 如果改用其他 Qt 版本编译，请确认与 OpenRGB.exe 用的是同一套 Qt 版本（ABI 必须一致，否则插件加载失败或崩溃）。

---

## 安装到 OpenRGB

把编译好的 DLL 放进 OpenRGB 的**用户插件目录**：

```
%APPDATA%\OpenRGB\plugins\AudioFlashPlugin.dll
```

（本机对应 `C:\Users\Administrator\AppData\Roaming\OpenRGB\plugins\AudioFlashPlugin.dll`；中文界面下「设置 → 常规设置 → 打开设置文件夹」可以打开该目录。）

1. 重启 OpenRGB（GUI 模式）。
2. 顶部标签栏会多出 **「Audio Flash」**（在「设置」和「Effects」之间；如果装了 OpenRGB Effects Plugin 也一样）。
3. 日志（`%APPDATA%\OpenRGB\logs\OpenRGB_*.log`）里应能看到：
   ```
   [AudioFlashPlugin] version 2.0.1 loaded (plugin API 5)
   [AudioFlashPlugin] resolved 2 controller(s), N LED(s)
   ```
4. 在 **设置 → 插件** 里确认 *Audio Flash* 处于已启用状态。

> OpenRGB 的插件列表里「Settings → Plugins」可以手动启用/禁用；插件只会在 OpenRGB 首次检测完设备后加载一次。

---

## 使用说明

### 基础控制

| 控件 | 作用 |
|---|---|
| **模式：音乐闪烁** | 默认。按音频包络闪亮，颜色为当前选定颜色 |
| **模式：固定颜色** | 不采音频，直接把所有灯设成「颜色 × 最大亮度」的静态颜色 |
| **模式：关闭** | 把所有灯设成 `(0,0,0)` 关灯 |
| **模式：自定义灯效** | 播放灯效编辑器当前选中的方案 |
| **颜色** | 色块预览 + Hex 输入框（回车生效）+ `选色…` 调色板 + 8 个预设色（第一个是 #66CCFF） |
| **最大亮度** | 0–100%，限制最终输出亮度 |
| **灵敏度** | 0–100，越大越容易触发闪亮（重音阈值从 1.6 倍降到 0.5 倍），默认 50 |
| **闪烁回落** | 0.05–0.50 秒，越小闪得越干脆，默认 0.14s |
| **音乐底亮** | 0–80%，持续播放时保留的基础亮度，默认 30% |
| **静音底光** | 0–20%，完全无声时的底光，默认 4% |
| **实时电平 / 百分比** | 当前响度包络电平 + 实际输出亮度百分比 |
| **状态** | 控制的设备名与灯珠总数、当前采集源（`当前采集：...`） |
| **音频源** | 下拉选择采集源：默认播放设备（自动跟随）/ 指定播放设备 / 某个应用（仅此应用）/ 麦克风等采集设备；切换立即生效并保存，重启 OpenRGB 自动恢复 |
| **刷新** | 重新扫描音频设备与当前有音频会话的应用，并强制重新打开 / 重新绑定当前音频源 |
| **启动闪烁 / 停止闪烁** | 开始 / 停止音频联动（启动时才会把控制器切到 Direct 模式并开始写灯）。启动/停止状态会被记住 |

- 所有修改实时生效，并自动保存。
- **自动启动**：`auto_start` 默认为 `true`。OpenRGB 启动约 0.7 秒后插件会自动开始闪烁，并恢复上次选择的音频源（应用源自动绑定当前进程；应用还没开就等它启动后自动接上）。点「停止闪烁」后 `auto_start` 变为 `false`，下次启动保持关闭，直到再点「启动闪烁」。OpenRGB 托盘菜单 **Audio Flash → 启动闪烁 / 停止闪烁** 同样生效并会记住状态。
- 停止输出会关闭当前模式控制的灯光。正常退出 OpenRGB 时保留自动启动状态。

### 灯效编辑器

1. 打开「Audio Flash → 灯效编辑器」，选择内置的「机箱与键盘接力」，或点「新建」。
2. 在「设备与区域」中选择整个机箱、整把键盘、单台设备、分区或子段，点「添加区域轨道」。选中分区后，可在预览里点击或拖过若干按键或灯珠，再点「添加所选灯珠」。键盘预览使用 OpenRGB 提供的按键矩阵。
3. 在时间轴上点击刻度定位，双击轨道添加关键帧，拖动菱形调整时间。右侧可精确编辑时间、颜色、亮度和到下一帧的过渡。线性按时间匀速变化，平滑在两端缓入缓出，阶跃保持当前值直到下一帧。
4. 做区域接力时，可以把 A 区从 100% 降到 0%，同时让 B 区从 0% 升到 100%。重叠灯位由时间轴下方的有效轨道决定。开了「随音乐」的轨道应用基础控制中的音频源和响应参数。
5. 「预览播放」和拖动时间轴只更新屏幕。点「输出到设备」才会应用当前方案并从头播放。继续改动后，再点一次即可应用。循环关闭时关键帧停在末尾。方案可自动保存、复制、改名、撤销和重做。
6. 播放栏的「速度」可直接拖动，也可以输入百分比。50% 为半速，100% 为原速，200% 为两倍速。它即时调整所有方案的屏幕预览和正在输出的关键帧、周期动画，保留当前播放进度。每条轨道的周期和方案时长可分别调整。

用「更换轨道区域」可把当前轨道和已有关键帧迁移到另一个区域。已选中部分灯珠时，按钮会用所选灯珠替换范围。设备离线时，方案仍保留其目标。整组轨道可以预先编辑，设备出现后会被纳入对应分组。

### 灯效预设

「灯效预设」提供彩虹波浪、双色呼吸、色谱循环、星光、火焰、旋转色轮、固定颜色、音频电平、按键响应、按键涟漪和屏幕取色。选中预设后会创建可编辑方案并开始屏幕预览。也可以在任一轨道点「轨道效果」，按效果调整周期、方向、主辅色、亮度、波峰宽度或星光密度。

- 波浪、色轮和涟漪会利用 OpenRGB 提供的键位矩阵。线性灯带以灯珠顺序作为运动方向。
- 按键响应与涟漪在效果运行时使用 Windows 按键状态，使能映射到键位名称的灯位响应。星光、按键响应和涟漪可叠在其他轨道上。
- 屏幕取色在效果运行时使用主屏幕五个区域的平均颜色。音频电平沿选定方向显示当前音频响应。

### 托盘菜单

OpenRGB 系统托盘图标右键菜单中有：

- **Audio Flash → 启动闪烁**
- **Audio Flash → 停止闪烁**

### 关于 Direct 模式

基础模式沿用对所有可见 Direct 控制器的全灯输出。自定义灯效只向有效轨道覆盖的灯位写入颜色。关闭轨道或迁移范围后，原先覆盖的灯位会恢复本轮接管前的颜色。RGB Fusion 等灯控程序也会写这些设备，同一时间请使用一套灯控软件。

---

## 配置保存

设置通过 OpenRGB 的设置系统保存（`api->GetSettings("AudioFlashPlugin")` / `SetSettings` / `SaveSettings`），随 OpenRGB 的设置文件（`%APPDATA%\OpenRGB\OpenRGB.json`）持久化。字段：

| 字段 | 类型 | 范围 | 默认 |
|---|---|---|---|
| `mode` | string | `music` / `static` / `off` / `timeline` | `music` |
| `color` | `[R,G,B]` | 0–255 | `[102, 204, 255]` |
| `max_brightness` | int | 0–100 | `100` |
| `sensitivity` | int | 0–100 | `50` |
| `decay` | double | 0.05–0.50 | `0.14` |
| `base_level` | int | 0–80 | `30` |
| `min_brightness` | int | 0–20 | `4` |
| `audio_source_id` | string | `""`（默认播放设备）/ 设备 id / `appname:<exe>`（旧版 `app:<PID>` 仍兼容并自动迁移） | `""` |
| `auto_start` | bool | `true` 启动 OpenRGB 后自动开始闪烁；`false` 保持停止 | `true` |
| `scenes` | array | 灯效方案、区域轨道和关键帧 | 内置机箱与键盘接力 |
| `active_scene` | int | 编辑器当前方案索引 | `0` |
| `output_scene` | object | 最近一次应用到设备的方案，用于恢复输出 | 内置机箱与键盘接力 |
| `playback_speed_percent` | int | 全局动画速度 25%–400% | `100` |

- 面板上每次改动都会实时 `SetSettings` + `SaveSettings`；点「启动闪烁 / 停止闪烁」会同步保存 `auto_start`；OpenRGB 退出（插件 `Unload`）时也会再保存一次且保留 `auto_start`。
- `appname:<exe>` 保存的是 exe 名（小写，如 `appname:cloudmusic.exe`），所以应用重启、换 PID、甚至重启电脑后都不用重新选择。
- 想恢复默认：关掉 OpenRGB，删掉 OpenRGB.json 里 `AudioFlashPlugin` 对应的设置项（或把字段删掉），再启动 OpenRGB。

---

## 调参指南

- **音乐很轻 / 不闪**：把「灵敏度」调到 70–90，或提高「音乐底亮」，或把系统音量调大。
- **闪得太频繁、累**：降低「灵敏度」、把「闪烁回落」调小（如 0.08s 让闪一下就灭）、降低「音乐底亮」。
- **闪得不够明显**：提高「音乐底亮」到 40–50%；确认「最大亮度」是 100%；改 `GAMMA`（源码里）。
- **只想要固定颜色**：模式选「固定颜色」，调「最大亮度」。
- **只想让某个软件的声音触发**：先让该软件播放一下声音，在「音频源」下拉框里选 `🎵 xxx.exe（仅此应用）`；新开的应用没出现在列表里就点「刷新」。
- **只想让某个音箱 / 显示器发声时才闪**：音频源里直接选对应播放设备（`🔊 ...`），不用改系统默认设备。
- **ARGB 风扇不亮 / 只亮一部分**：ARGB 插针不能自动探测灯珠数。在 OpenRGB 的 **Zone Initialization / 编辑设备** 里填实际灯珠数；本插件的单色闪烁只要求区大小 ≥ 实际灯珠数，整区同色所以填大也没关系。
- **想改闪烁算法**：见[工作原理](#工作原理)；常量在 `src/AudioFlashTab.cpp` 顶部。

---

## 常见问题 FAQ

**Q：OpenRGB 顶部没有「Audio Flash」标签？**
A：确认 DLL 放在 `%APPDATA%\OpenRGB\plugins\`，并且 OpenRGB 是以 **GUI 模式**运行的（纯 `--server` 无窗口模式不加载插件）。看 OpenRGB 日志里有没有 `[AudioFlashPlugin] ... loaded`。也检查「设置 → 插件」里 Audio Flash 是否启用。

**Q：日志说 `resolved 0 controller(s)` / 状态栏显示「未找到支持 Direct 模式的设备」？**
A：OpenRGB 没检测到支持 Direct 模式的设备，或设备被隐藏了。到「设备」页确认主板在列表中；在「设置 → 插件」确认隐藏不支持的设备开关没有把它隐藏；必要时点「重新扫描设备」。

**Q：启动后灯完全不闪，但实时电平条在动？**
A：电平在动说明音频采集正常。检查：① 设备是否在列表里（状态栏有「N 颗灯珠」）；② 其他灯控软件是否在抢（关掉 GCC RGB Fusion 等）；③ 模式是不是误选了「关闭」。

**Q：实时电平条不动？**
A：先看状态栏「当前采集」：选「默认播放设备」时，确认系统声音确实输出到默认播放设备（Windows 音量合成器里看得到电平）；选「某应用」时，确认那个应用正在播放、没被静音。状态栏显示「应用 xxx.exe（未运行，等待启动）」说明该应用还没启动，启动后约 0.5 秒内会自动接上；如果一直没接上，点「刷新」强制重新扫描一次。

**Q：选了「仅此应用」，应用关闭再打开 / 重启电脑后还要重新选吗？**
A：不需要。应用源保存的是 `appname:<exe>`，采集线程每 0.5 秒检查并自动解析到当前进程 PID；应用退出时进入等待状态，重新打开后自动绑定新进程。同名多开的应用会绑定到当前有音频会话的那个实例（没有音频会话时选 PID 最小的主进程）。

**Q：单应用采集对浏览器 / 游戏有效吗？**
A：有效。进程回环使用 `PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE`，会包含目标进程的整个子进程树（例如浏览器里真正出声的音频进程、游戏的子进程），不需要手动找子进程 PID。不过有些程序把音频放到独立子进程、而进程名与主程序不同，这时要选有音频会话的那个 exe（点「刷新」后看列表里多出来的条目）。

**Q：ARGB 风扇不亮？**
A：这些 zone 在 OpenRGB 里默认 LED 数量是 0 时不会被插件点亮（插件只写每个 zone 现有的 LED）。在 OpenRGB 里给 ARGB zone 设置灯珠数量即可。

**Q：和其它灯控软件冲突？**
A：不要同时跑 RGB Fusion / Mystic Light / Aura / Windows 动态光效。GCC 托盘常驻一般没事，但不要在 GCC 里打开 RGB Fusion 页面调灯。

**Q：点 OpenRGB 的 ✕ 会怎样？**
A：OpenRGB 默认 ✕ 是退出（插件随之卸载、灯停在最后状态）。如果退出时正在闪烁，下次打开 OpenRGB 会自动恢复闪烁并绑定保存的音频源；如果之前点过「停止闪烁」，下次保持停止。如果不希望退出，可用最小化 `—` 或托盘图标。

**Q：支持别的主板 / 设备吗？**
A：插件不挑设备——它对 OpenRGB 里**所有支持 Direct 模式且未隐藏的控制器**生效（主板板载、ARGB 插针、显卡、内存条……）。只想控制一部分设备的话，可在 OpenRGB 里把不想要的设备隐藏，或修改 `AudioFlashTab::ResolveControllers()` 的筛选逻辑。

**Q：能用在 Linux / macOS 吗？**
A：目前只实现了 Windows 的 WASAPI Loopback；Linux/macOS 需要另写音频采集（如 PipeWire / OpenAL），未实现。

**Q：资源占用？**
A：音频线程约 50 次/秒读取 20ms 块；效果线程约 50 次/秒写灯；256 颗 LED 时 CPU 占用约 1%。静音时颜色不变，仍会按 20ms 周期写（每帧颜色相同），开销很低。

**Q：为什么默认颜色是 #66CCFF？**
A：作者个人喜好，面板里随时可改。

---

## 项目结构

```
openrgb-audio-flash-plugin/
├── src/
│   ├── AudioFlashPlugin.h / .cpp   OpenRGB 插件入口（PluginInfo、Load/Unload、托盘菜单、设备刷新）
│   ├── AudioFlashTab.h / .cpp      UI + 效果线程（Qt 控件 + 闪烁算法）
│   ├── AudioCapture.h / .cpp       WASAPI 采集（默认/指定设备回环、单应用进程回环、采集设备；COM RAII 封装）
│   ├── AudioFlashPlugin.json       Q_PLUGIN_METADATA 元数据
│   └── AudioFlashPlugin.pro        qmake 工程文件
├── sdk/                            OpenRGB 1.1 插件 SDK 头文件（vendored）
│   ├── OpenRGBPluginInterface.h
│   ├── filesystem.h / LogManager.h / ResourceManagerCallback.h
│   ├── RGBController/              RGBControllerInterface.h 等
│   └── dependencies/json/          nlohmann::json
├── scripts/
│   └── build_plugin.bat            一键编译脚本（vcvarsall → qmake → nmake）
├── docs/
│   └── screenshot.jpg              插件界面截图
├── LICENSE                         MIT（sdk/ 下为 OpenRGB 头文件，按 GPL-2.0-or-later 分发）
├── .gitignore
└── README.md
```

> `sdk/` 目录里的头文件来自 [OpenRGB](https://gitlab.com/CalcProgrammer1/OpenRGB)（GPL-2.0-or-later），仅用于编译本插件；本插件自己的代码为 MIT。`AudioFlashPluginInterface` 等接口的版权归 OpenRGB 作者所有。

---

## 已知限制

- 仅 Windows（WASAPI Loopback）。
- 仅支持 OpenRGB 插件 API v5（OpenRGB 1.0 / 1.1）；OpenRGB 版本升级导致 API 变化时可能需要重新编译。
- 整条灯带同一颜色（不支持逐灯珠频谱/流水；那类效果请用 OpenRGB Effects Plugin）。
- 控制所有支持 Direct 模式的设备；不支持按设备分别设色。可在 OpenRGB 隐藏设备来排除。
- 「仅此应用」音频源按 exe 名自动绑定，同名多开时无法区分具体实例（优先绑定当前有音频会话的进程，其次 PID 最小的主进程）；若程序把音频放在改名后的独立子进程里，请选择那个子进程的 exe 名。
- 已测试组合：Windows 11 + Qt 6.8.3 msvc2022_64 + MSVC 2022 Build Tools + OpenRGB 1.1 + 技嘉 Z890M AORUS ELITE WIFI7 ICE。
- 不是 OpenRGB 官方项目，与 OpenRGB 开发者无关。

---

## License

[MIT](LICENSE) © 2026 darkzhexue

`sdk/` 目录下的 OpenRGB 头文件为 GPL-2.0-or-later，版权归其作者所有。

## 致谢

- [OpenRGB](https://openrgb.org/) — 开源 RGB 控制软件与插件 SDK
- Microsoft WASAPI / Qt — 音频回环与界面框架
