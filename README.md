# esp32_proj

ESP32-S3（N16R8）**双工对讲机**：INMP441 麦克风 + MAX98357A 功放，
通信方式可在编译期用宏切换 **ESP-NOW / UDP / MQTT**，带回声消除、降噪、防啸叫，3 个按键控制音量与复位。

开发环境：**VS Code + PlatformIO IDE 扩展**（不是 Arduino IDE）。

---

## 1. 功能

| # | 功能 | 说明 |
| - | ---- | ---- |
| 1 | 双工对讲 | 16 kHz / 16 bit 单声道，**Opus** 压缩（参考小智 AI：VOIP 模式、复杂度 3、DTX，另开带内 FEC），默认 24 kbps（实测均值约 20 kbps），两块相同固件的板子互通，收发同时进行 |
| 2 | 三种通信方式 | `COMM_MODE` 宏：`COMM_ESPNOW`（默认，无需路由器）/ `COMM_UDP` / `COMM_MQTT` |
| 3 | 降噪 | 100 Hz 高通（去直流与低频噪声）+ 频谱降噪（最小值噪声跟踪 + 维纳增益，最大衰减 18 dB） |
| 4 | 防啸叫 | ① NLMS 回声消除（512 抽头 = 32 ms）② 对端说话时发送端软衰减（-12 dB，仍可双讲）③ 持续窄带强音自动陷波 |
| 5 | 按键 | 音量+、音量-（按住连发）、RESET（软件复位） |
| 6 | 状态灯 | 红色慢闪 = 链路未就绪；绿色 = 待机；蓝色 = 正在播放对端语音；红色快闪 = 音频初始化失败 |
| 7 | 串口统计 | 开机打印 `hello nuaa...` 与配置；之后每 2 s 一行：收发包数、丢包、抖动缓冲、ERLE、每帧耗时、堆内存 |

### 1.1 切换通信方式

改 `platformio.ini` 里的 `-DCOMM_MODE=...`（**两块板必须一致**），重新编译烧录：

| 宏值 | 链路 | 需要 | 端到端延迟（预缓冲） |
| ---- | ---- | ---- | ---- |
| `COMM_ESPNOW` | ESP-NOW 广播，信道 `ESPNOW_CHANNEL`（默认 1） | 无 | 约 64 ms |
| `COMM_UDP` | WiFi STA + UDP 广播（端口 5004）；定义 `UDP_PEER_IP` 可改单播 | 同一路由器，且路由器未开 AP 隔离 | 约 96 ms |
| `COMM_MQTT` | WiFi STA + MQTT（QoS 0，主题 `MQTT_TOPIC`），Opus 帧 60 ms/包 | 路由器 + MQTT Broker | 约 240 ms |

UDP / MQTT 的 WiFi 与 Broker 配置放在 `src/secrets.h`（已加入 `.gitignore`），复制 `src/secrets.example.h` 并填写。
MQTT 默认指向公共 Broker `broker.emqx.io`，**语音内容会经过第三方**，请改成自建 Broker 或至少改用独有的 `MQTT_TOPIC`。

所有可调项（引脚、降噪强度、AEC 参数、抖动缓冲等）都集中在 [src/config.h](src/config.h)，均可用 `-D` 覆盖。

### 1.2 接线

| ESP32-S3 | INMP441 麦克风 | | ESP32-S3 | MAX98357A 功放 |
| -------- | -------------- | - | -------- | -------------- |
| GPIO4 | WS | | GPIO7 | DIN |
| GPIO5 | SCK | | GPIO15 | BCLK |
| GPIO6 | SD | | GPIO16 | LRC |
| 3V3 | VDD | | 3V3 | Vin（SD 短接 Vin = 左右声道混合） |
| GND | GND、L/R（左声道） | | GND | GND、GAIN（BGA 封装不用短接） |

按键（一端接引脚，另一端接 GND，使用内部上拉）：**GPIO9 = 音量+，GPIO10 = 音量-，GPIO11 = RESET**。
这三个脚不是 strapping 脚，也避开了 Flash/PSRAM（GPIO26–37）、USB（19/20）、串口（43/44）与 WS2812（48）。
开机时被按住的按键会被忽略直到松开，避免 RESET 键短路造成重启循环。

> 若 INMP441 的 L/R 接 3V3（右声道），加 `-DMIC_USE_RIGHT_CHANNEL=1`。

### 1.3 调试与调参

- **回声/啸叫仍然明显**：先看统计行里的 `erle`（对端说话时的回声抑制比，>15 dB 说明 AEC 已收敛）。
  `erle` 很低时，调整 `AEC_REF_DELAY`（默认 `kSpkQueueSamples-128`，即 384）±128 观察；麦克风与喇叭尽量隔开、不要对着放，
  喇叭音量别开太大；也可把 `DUCK_GAIN` 降到 0.1 增强抑制（代价是双讲时本地声音更弱）。
- **声音发“空”**：降低 `NS_MAX_ATTEN_DB`（如 12）。
- **本地声音太小/爆音**：调 `MIC_GAIN`（默认 4.0）。
- **断断续续**：看 `lost` / `under`；增大 `JITTER_TARGET_MS`。
- **CPU 余量**：统计行 `us: dsp / enc / dec (avg/max)` 为降噪+回声消除、Opus 编码、Opus 解码的每帧耗时（µs）。
  dsp 预算 16000；enc/dec 预算为 `CODEC_FRAME_MS × 1000`（默认 20000，MQTT 60000），均应明显低于预算。
  若 enc 太慢，可降 `CODEC_COMPLEXITY`。
- **Opus 参数**（[src/config.h](src/config.h)）：`CODEC_FRAME_MS`（10/20/40/60，默认 ESP-NOW/UDP 20、MQTT 60）、
  `CODEC_BITRATE`、`CODEC_COMPLEXITY`、`CODEC_DTX`、`CODEC_FEC`、`CODEC_LOSS_PERC`。两块板的 `CODEC_FRAME_MS` 不必相同（接收端按包解析时长）。
- **许可证提示**：Opus 库 `sh123/esp32_opus` 为 GPL-3.0（Opus 本身为 BSD），若要闭源分发固件请换用 BSD 许可的 Opus 源码。
- 降噪假定开机前约 0.3 s 为环境噪声，开机瞬间请保持安静；之后噪声谱会自动跟踪更新。

---

## 2. 硬件

- 核心板：**YD-ESP32-S3-classics**（ESP32-S3-WROOM-1，**16 MB Flash + 8 MB Octal PSRAM**）
- 板载 USB 转串口：**沁恒 CH34x 系**（VID `0x1A86`，非 ESP32-S3 原生 USB）
- 板上 WS2812：数据脚默认 **GPIO48**（用作状态灯）

> **GPIO48 与 GPIO38**：`variants/esp32s3` 的默认值是 48，本板原理图也命中 `IO48`，故默认用 48。
> 若烧录后**串口正常但灯不亮**，把 `platformio.ini` 里的 `-DPIN_RGB=38` 取消注释即可切换（部分 v1.1 版本用 38）。

---

## 3. 环境要求（重要）

| 组件 | 要求 | 本机实测 |
| ---- | ---- | -------- |
| VS Code | 任意较新版本 | ✔ |
| PlatformIO IDE 扩展 | `platformio.platformio-ide` | ✔ 3.3.4 |
| **PlatformIO Core** | **≥ 6.1.19** | ✔ **6.2.0.post1** |

无需安装任何额外的官方 SDK：Arduino-ESP32 3.3.11 及其底层组件由 PlatformIO 按需下载，
全部位于 `~/.platformio`（本机 `C:\Users\lt\.platformio`）内。

**为什么需要 Core ≥ 6.1.19**：本项目使用 pioarduino 平台（`55.03.311`），其 `platform.json` 声明
`engines.platformio = ">=6.1.19"`。Core 版本过低会直接报
`IncompatiblePlatform: ... depends on PlatformIO Core >=6.1.19` 并拒绝加载。

> **本机状态（已验证可编译）**：首次安装该平台时，其自带的依赖安装脚本会把
> Core 升级到 `pioarduino 6.2.0.post1`，从而满足要求 —— 当前 `pio --version` 输出即为
> `PlatformIO Core, version 6.2.0.post1`，`pio run` 已可正常完成完整构建。
> 若在别的机器上遇到 `IncompatiblePlatform`，把 Core 升级到 ≥ 6.1.19 即可：
> ```powershell
> & "C:\Users\lt\.platformio\penv\Scripts\python.exe" -m pip install -U platformio
> ```

**为什么不用官方 `espressif32` 平台**：官方平台锁定 Arduino-ESP32 **2.x**（`framework-arduinoespressif32 3.20017.0`），
而 `rgbLedWrite()` 是 Arduino-ESP32 **3.x** 才有的 API（2.x 只有已废弃的 `neopixelWrite()`）。
所以必须用 pioarduino（本项目锁定 `55.03.311` = Arduino-ESP32 **3.3.11**）。

> 六层开发环境结构、三者（VS Code / PlatformIO / pioarduino）的机制对比，以及本机版本实测与已知坑，
> 见 [docs/esp32-dev-env.md](docs/esp32-dev-env.md)。
> 本项目仅使用 **PlatformIO + pioarduino + Arduino-ESP32** 一条链路，不需要任何额外的官方 SDK 安装。

### 3.1 本机工具链复用（重要，请勿误删）

本机 GitHub 直连实测仅 **~140 KB/s**，而 pioarduino 需要下载：
`toolchain-xtensa-esp-elf` 压缩包约 **395 MiB** + `framework-arduinoespressif32-libs` 压缩包约 **285 MiB**
（解压后分别占用约 **1.36 GB** / **1.95 GB**，规划磁盘空间请按解压后体积算）。
为省掉其中 395 MiB 下载，本机把 Arduino IDE 已装的同版本编译器**目录联接（junction）**进了 PlatformIO：

| PlatformIO 包 | 类型 | 指向 |
| --- | --- | --- |
| `toolchain-xtensa-esp-elf` | **Junction** | `%LOCALAPPDATA%\Arduino15\packages\esp32\tools\esp-x32\2601` |
| `framework-arduinoespressif32` | **Junction** | `%LOCALAPPDATA%\Arduino15\packages\esp32\hardware\esp32\3.3.11` |
| `framework-arduinoespressif32-libs` | 真实目录 | 官方 `esp32-core-3.3.11-libs.tar.xz`（下载 285 MiB，解压后约 1.95 GB，含 `pioarduino-build.py`） |

之所以能复用：Arduino 侧 `esp-x32\2601` 的 GCC 为 `crosstool-NG esp-14.2.0_20260121`，
与 pioarduino `55.03.311` 要求的 `toolchain-xtensa-esp-elf 14.2.0+20260121` **完全一致**。

> **风险提示**：
> 1. 这两个 Junction 指向 **Arduino IDE 的安装目录**。若在 Arduino IDE 里卸载/升级 esp32 核心，
>    Junction 会失效，`pio run` 将报找不到编译器。届时删除 Junction 让 PlatformIO 重新下载即可：
>    ```powershell
>    Remove-Item "C:\Users\lt\.platformio\packages\toolchain-xtensa-esp-elf" -Force
>    Remove-Item "C:\Users\lt\.platformio\packages\framework-arduinoespressif32" -Force
>    pio run          # 会自动重新下载（约 395 MiB + 37 MiB，速度取决于网络）
>    ```
> 2. `framework-arduinoespressif32-libs` **不能**用 Arduino 的 `esp32s3-libs` 替代 ——
>    后者缺少 `esp32s3/pioarduino-build.py`（PlatformIO 专用胶水脚本），会在链接前报
>    `*** missing SConscript file ... pioarduino-build.py`。

### 3.2 其他机器 / 全新环境

若要在一台干净机器上复现，不必折腾上述 Junction，直接 `pio run` 让它完整下载即可，
只需注意：**首次安装 pioarduino 时 Python 依赖安装有 300 s 硬超时，大概率失败一次，重跑即可**。
若无障碍，一次 `pio run` 耗时约 45 分钟（取决于网速）。

---

## 4. 命令

```powershell
# 编译
pio run

# 烧录（自动探测串口；也可 -p COMx 指定）
pio run -t upload

# 串口监视器（115200）
pio device monitor

# 一条命令：编译 + 烧录 + 监视
pio run -t upload -t monitor

# 清理
pio run -t clean
```

> `pio` 来自 PlatformIO Core 的 penv（本机为 `C:\Users\lt\.platformio\penv\Scripts\pio.exe`）。
> 若 `pio` 不在 PATH 中，直接用该全路径调用即可。

---

## 5. 验收标准

| # | 判据 | 状态 |
| - | ---- | ---- |
| C1 | 三种 `COMM_MODE` 均 `pio run` 成功，无 warning / error | 已验证 |
| C2 | `pio run -t upload` 成功，板子自动复位；串口出现 `hello nuaa...` 与 `mode ...` / `pins ...` 配置行 | 需硬件验证 |
| C3 | 两块板同模式烧录后，状态灯变绿；一端说话，另一端喇叭听到清晰人声，双向同时说话互不中断 | 需硬件验证 |
| C4 | 安静环境下喇叭底噪明显低于未降噪；喇叭与麦克风靠近、音量开大时无持续啸叫 | 需硬件验证 |
| C5 | 对端说话时统计行 `erle` > 15 dB；`dsp` / `enc` / `dec` 的 max 均远小于各自帧预算 | 需硬件验证 |
| C6 | 按音量+/-：串口打印 `volume n/10`，喇叭音量随之变化，按住连发；按 RESET 板子重启 | 需硬件验证 |
| C7 | 连续运行 ≥ 5 min 无复位、无 `Guru Meditation` | 需硬件验证 |

Opus 已在主机上用合成语音测试编解码往返：20 ms 帧均值 51 B（20.6 kbps），最大 77 B（ESP-NOW 限 242 B）；60 ms 帧最大 197 B；
DTX 静音时降为 1 B/帧；每 4 包丢 1 包时 FEC 恢复正常。编码器/解码器状态约 38.6 KB / 17.8 KB。
DSP 算法（FFT 降噪、NLMS 回声消除、啸叫陷波）已在主机上用合成信号测试：
FFT/重叠相加重建误差 ~1e-14；底噪 -15 dB 且不吃语音；单讲回声 -45 dB（ERLE ≈ 42 dB）；
双讲时本地语音只受 DUCK_GAIN 衰减（-12 dB）；纯音啸叫 0.13 s 内被陷波。**真实声学路径需上板调参。**

---

## 6. 排错

| 现象 | 原因 / 处理 |
| ---- | ----------- |
| `IncompatiblePlatform: ... >=6.1.19` | PlatformIO Core 版本过低，升级 Core 到 ≥ 6.1.19（见第 3 节） |
| `Failed to install Python dependencies into penv` | pioarduino 安装 16 个 Python 依赖时有 **300 s 硬超时**（见 `platforms/espressif32/builder/penv_setup.py` 的 `timeout=300`）；网络慢就会失败。**再跑一次 `pio run` 即可**（依赖已缓存，第二次走缓存会很快通过） |
| `FileNotFoundError: ... 'esp-rom-elfs-*.tar.gz.tmp'` | 同类下载竞态，重跑即可 |
| 状态灯颜色不对 / 不亮 | WS2812 可能接 GPIO38，取消 `-DPIN_RGB=38` 注释后重新编译 |
| 红灯一直慢闪（UDP/MQTT） | WiFi 未连上或 Broker 不可达：检查 `src/secrets.h`；UDP 还要确认路由器未开 AP 隔离 |
| 灯绿但听不到对方 | 两块板 `COMM_MODE`、`ESPNOW_CHANNEL` / `UDP_PORT` / `MQTT_TOPIC` 是否一致；看统计行 `rx` 是否增长 |
| 麦克风无声 / 只有噪声 | 检查 INMP441 的 L/R 脚（接 GND = 左声道，接 3V3 需 `-DMIC_USE_RIGHT_CHANNEL=1`）；看 `mic` dBFS 是否随说话变化 |
| 喇叭无声 | 检查 MAX98357A 的 Vin、SD（接 Vin）、DIN/BCLK/LRC 接线；音量是否为 0 |
| 串口无任何输出 | 确认用的是**板上 USB 转串口**那个 USB-C 口；确认监视器波特率 115200；先关闭其它占用该 COM 口的程序 |
| 上传失败 “端口被占用” | 先关掉 PlatformIO/Arduino 的串口监视器再上传 |
| 上传握手失败 | 把 `upload_speed` 从 921600 降到 460800 或 115200 |
| PSRAM 显示 0 | 板型配置不对；确认 `board = esp32-s3-devkitc1-n16r8` |

---

## 7. 目录

```
esp32_proj/
├─ platformio.ini          # 板卡、平台、串口、构建参数（含 COMM_MODE 宏）
├─ src/
│  ├─ main.cpp             # 入口：启动、状态灯、串口统计
│  ├─ config.h             # 引脚、通信方式与全部可调参数
│  ├─ secrets.example.h    # WiFi / MQTT 凭据模板（复制为 secrets.h，不入库）
│  ├─ intercom.{h,cpp}     # audio / codec(Opus) / net 三个任务 + 抖动缓冲 + 丢包补偿 + 音量
│  ├─ audio_io.{h,cpp}     # I2S：INMP441 采集 / MAX98357A 播放
│  ├─ voice_dsp.{h,cpp}    # 高通、NLMS 回声消除、FFT 降噪、啸叫陷波、回声抑制
│  ├─ packet.h             # 网络包格式（8 字节包头 + 1 个 Opus 帧）
│  ├─ jitter_buffer.h      # 接收端抖动缓冲
│  ├─ buttons.{h,cpp}      # 音量+ / 音量- / RESET
│  └─ transport*.{h,cpp}   # ESP-NOW / UDP / MQTT 三种传输实现（按宏选其一编译）
├─ README.md               # 本文件
├─ .gitignore
└─ docs/
   ├─ agents.md            # 三个 agent 的协作说明
   ├─ esp32-dev-env.md     # 开发环境六层结构 + 工具链说明（合并文档，含矛盾更正）
   └─ assets/
      └─ dev-env-layers.png  # esp32-dev-env.md 引用的层次结构图
```
