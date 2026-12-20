# OpenRGB Audio Flash Plugin

让 **电脑主板 / 机箱 RGB 灯光随系统音乐闪烁** 的 OpenRGB 原生插件（C++ / Qt）。

不占用音频线、不用麦克风：插件通过 **WASAPI Loopback** 采集 Windows 默认播放设备正在输出的声音，计算响度与节奏重音（onset），然后直接通过 OpenRGB 的 RGBController 接口逐灯写入颜色——所以不需要再单独跑 SDK 客户端，也不再依赖 Python。

默认效果：**#66CCFF 浅蓝色，跟随鼓点/重音闪烁**，重音瞬间冲到最亮再快速回落。

![Audio Flash 插件界面](docs/screenshot.jpg)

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
- ⚡ **节奏触发式闪烁**：慢速平均响度做突增检测（onset）——鼓点/重音瞬间冲到最亮，再用可调的回落时间常数衰减；持续音乐只保留较低底亮，所以是“闪”而不是一直亮。
- 🔁 **自适应音量**：慢速峰值跟踪归一化响度，系统音量大小都能触发。
- 🎨 **自定义颜色**：预设色块、Hex 输入框、系统调色板任选；默认 `#66CCFF`。
- 🖥️ **内嵌 OpenRGB 的标签页**：顶部标签「Audio Flash」，界面包含模式、颜色、亮度、音乐响应四组控件，实时电平条、设备 / 灯珠数、音频源设备名。
- 🚀 **跟随设备热拔插**：OpenRGB 重新扫描设备后自动刷新控制器列表（`ResourceManagerUpdated`）。
- 💾 **设置自动保存**：所有改动写入 OpenRGB 的设置文件（`AudioFlashPlugin` key），重启 OpenRGB 沿用。
- 🪟 **纯 Win32 音频采集**：用 `IAudioClient` + `AUDCLNT_STREAMFLAGS_LOOPBACK`，不引第三方音频库；支持 float32 / int16 / int32 混合格式。
- 🎛️ **托盘菜单**：OpenRGB 托盘菜单里有 `Audio Flash → 启动闪烁 / 停止闪烁`。
- 📦 **依赖极少**：只依赖 Qt Core/Gui/Widgets 和 Win32 自带库（ole32、user32、gdi32、ws2_32）。

---

## 工作原理

```
WASAPI Loopback（默认播放设备）
        │  IAudioCaptureClient 每包取 PCM（~20ms 一块）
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

---

## 环境要求

- **Windows 10 / 11 64 位**（WASAPI Loopback）。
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
   [AudioFlashPlugin] version 1.0.0 loaded (plugin API 5)
   [AudioFlashPlugin] resolved 3 controller(s), N LED(s)
   ```
4. 在 **设置 → 插件** 里确认 *Audio Flash* 处于已启用状态。

> OpenRGB 的插件列表里「Settings → Plugins」可以手动启用/禁用；插件只会在 OpenRGB 首次检测完设备后加载一次。

---

## 使用说明

### 控制面板（Audio Flash 标签页）

| 控件 | 作用 |
|---|---|
| **模式：音乐闪烁** | 默认。按音频包络闪亮，颜色为当前选定颜色 |
| **模式：固定颜色** | 不采音频，直接把所有灯设成「颜色 × 最大亮度」的静态颜色 |
| **模式：关闭** | 把所有灯设成 `(0,0,0)` 关灯 |
| **颜色** | 色块预览 + Hex 输入框（回车生效）+ `选色…` 调色板 + 8 个预设色（第一个是 #66CCFF） |
| **最大亮度** | 0–100%，限制最终输出亮度 |
| **灵敏度** | 0–100，越大越容易触发闪亮（重音阈值从 1.6 倍降到 0.5 倍），默认 50 |
| **闪烁回落** | 0.05–0.50 秒，越小闪得越干脆，默认 0.14s |
| **音乐底亮** | 0–80%，持续播放时保留的基础亮度，默认 30% |
| **静音底光** | 0–20%，完全无声时的底光，默认 4% |
| **实时电平 / 百分比** | 当前响度包络电平 + 实际输出亮度百分比 |
| **状态** | 控制的设备名与灯珠总数、当前音频源设备名 |
| **启动闪烁 / 停止闪烁** | 开始 / 停止音频联动（启动时才会把控制器切到 Direct 模式并开始写灯） |

- 所有修改实时生效，并自动保存。
- 打开 OpenRGB 后插件**不会自动开始**，需要点一次「启动闪烁」；也可以在 OpenRGB 托盘菜单 **Audio Flash → 启动闪烁** 里点。
- 停止闪烁会把所有灯设成黑色（先离开当前颜色），再退出线程。

### 托盘菜单

OpenRGB 系统托盘图标右键菜单中有：

- **Audio Flash → 启动闪烁**
- **Audio Flash → 停止闪烁**

### 关于 Direct 模式

启动时插件会把所有「支持 Direct 模式」的控制器切换到 Direct，并按每帧 `SetAllColors + UpdateLEDs` 写入。这和其他灯效软件（RGB Fusion 等）互斥——同一时间只让一套软件控制主板。

---

## 配置保存

设置通过 OpenRGB 的设置系统保存（`api->GetSettings("AudioFlashPlugin")` / `SetSettings` / `SaveSettings`），随 OpenRGB 的设置文件（`%APPDATA%\OpenRGB\OpenRGB.json`）持久化。字段：

| 字段 | 类型 | 范围 | 默认 |
|---|---|---|---|
| `mode` | string | `music` / `static` / `off` | `music` |
| `color` | `[R,G,B]` | 0–255 | `[102, 204, 255]` |
| `max_brightness` | int | 0–100 | `100` |
| `sensitivity` | int | 0–100 | `50` |
| `decay` | double | 0.05–0.50 | `0.14` |
| `base_level` | int | 0–80 | `30` |
| `min_brightness` | int | 0–20 | `4` |

- 面板上每次改动都会实时 `SetSettings` + `SaveSettings`；OpenRGB 退出（插件 `Unload`）时也会再保存一次。
- 想恢复默认：关掉 OpenRGB，删掉 OpenRGB.json 里 `AudioFlashPlugin` 对应的设置项（或把字段删掉），再启动 OpenRGB。

---

## 调参指南

- **音乐很轻 / 不闪**：把「灵敏度」调到 70–90，或提高「音乐底亮」，或把系统音量调大。
- **闪得太频繁、累**：降低「灵敏度」、把「闪烁回落」调小（如 0.08s 让闪一下就灭）、降低「音乐底亮」。
- **闪得不够明显**：提高「音乐底亮」到 40–50%；确认「最大亮度」是 100%；改 `GAMMA`（源码里）。
- **只想要固定颜色**：模式选「固定颜色」，调「最大亮度」。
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
A：确认系统有声音输出到**当前默认播放设备**（状态栏「音频源」显示的就是它）；Windows 音量合成器没把程序静音；声音插件会自动跟随默认设备切换（默认播放设备换到耳机/蓝牙后约 1 秒内自动重开采集）。

**Q：ARGB 风扇不亮？**
A：这些 zone 在 OpenRGB 里默认 LED 数量是 0 时不会被插件点亮（插件只写每个 zone 现有的 LED）。在 OpenRGB 里给 ARGB zone 设置灯珠数量即可。

**Q：和其它灯控软件冲突？**
A：不要同时跑 RGB Fusion / Mystic Light / Aura / Windows 动态光效。GCC 托盘常驻一般没事，但不要在 GCC 里打开 RGB Fusion 页面调灯。

**Q：点 OpenRGB 的 ✕ 会怎样？**
A：OpenRGB 默认 ✕ 是退出（插件随之卸载、灯停在最后状态）。插件不会自己起，重新打开 OpenRGB 后再点「启动闪烁」。如果不希望退出，可用最小化 `—` 或托盘图标。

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
│   ├── AudioCapture.h / .cpp       WASAPI Loopback 采集（默认输出设备，thread-local 状态）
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
- 已测试组合：Windows 11 + Qt 6.8.3 msvc2022_64 + MSVC 2022 Build Tools + OpenRGB 1.1 + 技嘉 Z890M AORUS ELITE WIFI7 ICE。
- 不是 OpenRGB 官方项目，与 OpenRGB 开发者无关。

---

## License

[MIT](LICENSE) © 2026 darkzhexue

`sdk/` 目录下的 OpenRGB 头文件为 GPL-2.0-or-later，版权归其作者所有。

## 致谢

- [OpenRGB](https://openrgb.org/) — 开源 RGB 控制软件与插件 SDK
- Microsoft WASAPI / Qt — 音频回环与界面框架
