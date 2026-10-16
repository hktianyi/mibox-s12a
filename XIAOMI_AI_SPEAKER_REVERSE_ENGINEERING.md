# 小米AI音箱 (S12A / LX06) 完整业务逻辑与底层逆向工程分析报告

---

## 目录
1. [系统硬件与操作系统全貌](#1-系统硬件与操作系统全貌)
2. [总体系统架构与核心进程拓扑](#2-总体系统架构与核心进程拓扑)
3. [IPC通信中枢：OpenWrt UBUS总线接口规范](#3-ipc通信中枢openwrt-ubus总线接口规范)
4. [语音全链路逆向：从麦克风唤醒到云端AIVS交互](#4-语音全链路逆向从麦克风唤醒到云端aivs交互)
   - 4.1 麦克风阵列与前端声学引擎 (`mipns-xiaomi`)
   - 4.2 语音服务总线适配器 (`pns_ubus_helper`)
   - 4.3 小爱智能语音核心协议客户端 (`mico_aivs_lab`)
   - 4.4 本地AI与TTS合成中枢 (`mibrain_service`)
5. [米家智能家居与IoT控制逻辑 (`miio_client` & `mibt_mesh`)](#5-米家智能家居与iot控制逻辑-miio_client--mibt_mesh)
6. [VoIP网络通话业务逻辑 (`voip_service` & `voip_helper`)](#6-voip网络通话业务逻辑-voip_service--voip_helper)
7. [多媒体音频播放系统 (`mediaplayer` & `nano_httpd`)](#7-多媒体音频播放系统-mediaplayer--nano_httpd)
8. [云端推送与设备管理通道 (`messagingagent`)](#8-云端推送与设备管理通道-messagingagent)
9. [状态配置与密钥存储体系 (`micocfg` / `matool` / `/data`)](#9-状态配置与密钥存储体系-micocfg--matool--data)
10. [保留原厂能力前提下的第三方能力拓展与开发方案](#10-保留原厂能力前提下的第三方能力拓展与开发方案)

---

## 1. 系统硬件与操作系统全貌

| 维度 | 规格详情 |
| :--- | :--- |
| **设备型号** | 小米AI音箱第二代 (S12A / LX06, 晶晨平台) |
| **主控芯片 (SoC)** | Amlogic A113X (Meson AXG 系列, 4× ARM Cortex-A53 @ 1.2GHz, aarch64) |
| **系统架构** | 运行 32 位用户态 (ARMv7-A 32-bit / armhf)，内核运行 64 位 (Linux 4.9.61) |
| **内存 (RAM)** | 256MB DDR3 (系统可用约 242MB，空闲约 115MB，缓冲区 60MB) |
| **存储分区 (Flash)** | NAND Flash，采用 MTD + UBI 架构：<br>• `/dev/mtdblock4`: 只读 SquashFS 根系统 (`/`, 31MB, 100% 占用)<br>• `/dev/ubi0_0`: 读写 UBIFS 数据分区 (`/data`, 24MB, 剩余约 20MB)<br>• `tmpfs`: 内存临时文件系统 (`/tmp`, 121MB 可用) |
| **网络连接** | Marvell Wi-Fi 802.11 b/g/n/ac (2.4GHz / 5GHz) + 经典蓝牙/BLE 4.2 / BLE Mesh |
| **操作系统** | OpenWrt / LEDE SNAPSHOT 70-1-1 (定制版)，采用 `procd` 作为 PID 1 守护管理器 |

---

## 2. 总体系统架构与核心进程拓扑

系统采用高度松耦合、事件驱动的微服务架构，核心业务被划分为多个常驻守护进程，进程间依托 **OpenWrt UBUS (Unix Domain Socket)** 和本地 **TCP/FIFO** 进行高频 IPC 通信：

```mermaid
flowchart TD
    subgraph Audio_Hardware ["硬件输入输出层"]
        MIC["环形麦克风阵列 (PDM 16kHz)"]
        SPK["扬声器驱动 (ALSA / I2S)"]
        TOUCH["顶部触控面板 (/bin/touchpad)"]
        LED["环形RGB指示灯 (/bin/ledserver)"]
    end

    subgraph Audio_Pipeline ["声学与语音唤醒流水线"]
        MIPNS["mipns-xiaomi<br/>(前端降噪/AEC/VAD/本地DNN唤醒词识别)"]
        PNS_HELPER["pns_ubus_helper<br/>(PNS事件适配器 / 多机分布式唤醒仲裁)"]
    end

    subgraph XiaoAI_Core ["小爱大脑与协议客户端"]
        AIVS["mico_aivs_lab<br/>(AIVS云端长连接 / ASR流式上传 / Directives下发)"]
        MIBRAIN["mibrain_service<br/>(本地AI服务 / TTS合成中转 / 语义执行API)"]
    end

    subgraph Media_Subsystem ["多媒体与音频播放"]
        MP["mediaplayer<br/>(播放队列/音频分流/唤醒避让/Volume Stash)"]
        NANO["nano_httpd (127.0.0.1:8888)<br/>(TTS本地FIFO流转HTTP服务)"]
        QP["quickplayer<br/>(系统音效快速播放器)"]
    end

    subgraph IoT_SmartHome ["智能家居与IoT网关"]
        MIIO["miio_client<br/>(米家OT协议客户端 127.0.0.1:54322)"]
        MIIO_H["miio_helper<br/>(米家RPC中继)"]
        MESH["mibt_mesh<br/>(蓝牙Mesh网关 127.0.0.1:54323)"]
    end

    subgraph Telecom_VoIP ["通话与云端指令中枢"]
        VOIP["voip_service / voip_helper<br/>(声网Agora RTC + 移动IMS通话)"]
        MSG["messagingagent<br/>(小米Mina MQTT推送/手机App远程指令)"]
    end

    MIC -->|PCM 流| MIPNS
    MIPNS -->|唤醒事件 / Opus 32k 流| AIVS
    MIPNS <-->|FIFO 状态双向同步| PNS_HELPER
    PNS_HELPER <-->|UBUS Bus| AIVS
    PNS_HELPER <-->|UBUS Bus| MP
    AIVS <-->|WSS/TCP 443| CLOUD_AIVS["小米 AIVS 语音云<br/>(nlp.ai.xiaomi.com)"]
    AIVS -->|UBUS 指令| MP
    AIVS -->|UBUS 指令| MIBRAIN
    AIVS -->|UBUS 指令| VOIP
    AIVS -->|UBUS 指令| MIIO
    MIBRAIN -->|TTS 生成| NANO
    NANO -->|HTTP Audio 流| MP
    MP -->|ALSA 驱动| SPK
    QP -->|ALSA 驱动| SPK
    MIIO <-->|TLS 443| CLOUD_MIIO["米家 IoT 云端<br/>(ot.io.mi.com)"]
    MSG <-->|MQTT 1884| CLOUD_MQTT["小米 Mina Broker<br/>(120.133.85.227)"]
```

---

## 3. IPC通信中枢：OpenWrt UBUS总线接口规范

UBUS 是全机各模块交互的中枢。逆向提取出的主要活跃 UBUS 服务与方法规范如下：

### 3.1 `mibrain` (由 `mibrain_service` 注册)
- `text_to_speech`:
  - **入参**: `{"text": "文本内容", "save": 1, "play": 0, "volume": 60, "vendor": "AiNiRobot"}`
  - **返回值**: `{"code": 0, "info": "{\"path\":\"/tmp/tts/tts_xxx.opus\"}"}`
  - **作用**: 调用云端 TTS 生成音频文件或直接播放。
- `ai_service`:
  - **入参**: `{"nlp": 1, "nlp_text": "今天天气怎么样", "nlp_execute": 1, "tts": 1}`
  - **作用**: 文本直接注入小爱执行流水线，可绕过语音唤醒直接触发意图识别与执行。
- `aivs_event_post`:
  - **入参**: `{"namespace": "DeviceBinding", "name": "...", "payload": "{...}"}`
  - **作用**: 向 AIVS 云端主动上报事件。

### 3.2 `mediaplayer` (由 `mediaplayer` 注册)
- `player_play_url`:
  - **入参**: `{"url": "http://...", "type": 0, "media": "common", "dialog_id": "..."}`
  - **作用**: 播放指定 URL（网络音频、本地 HTTP、TTS 文件）。
- `player_wakeup`:
  - **入参**: `{"action": "start" | "stop", "source": "mipns"}`
  - **作用**: 唤醒时暂停/压低（ducking）背景音乐，并暂存播放进度（stash）；对话结束后恢复。
- `player_play_operation`:
  - **入参**: `{"action": "play" | "pause" | "stop" | "resume", "media": "music"}`
- `get_media_volume` / `player_set_volume`:
  - **入参/出参**: 当前音量与设置音量 (0~100)。

### 3.3 `voip` (由 `voip_service` 注册)
- `action`:
  - **入参**: `{"vender": "agora" | "cmcc-ims", "event": "callout" | "callin" | "hangup_local" | "pickup_local" | "query", "name": "老王", "contact_id": "...", "number": "..."}`
  - **返回值**: `{"code": 0, "status": "idle" | "calling" | "busy"}`
  - **作用**: VoIP 通话呼叫、接听、挂断与状态查询。

### 3.4 `miio` (由 `miio_client` / `miio_helper` 注册)
- `miot_rpc`:
  - **作用**: 执行 MIoT Spec 规范的属性读取/设置 (get_properties / set_properties) 与动作调用 (action)。

### 3.5 `pnshelper` (由 `pns_ubus_helper` 注册)
- `event_notify`:
  - **入参**: `{"src": 1~8, "event": 0~10, "detail": "..."}`
  - **作用**: 接收系统内其他模块的事件（播放器状态变化、闹钟响起、多轮对话进入等）以动态调整降噪抑制策略。

---

## 4. 语音全链路逆向：从麦克风唤醒到云端AIVS交互

### 4.1 麦克风阵列与前端声学引擎 (`mipns-xiaomi`)
1. **声学硬件配置**：
   - 配置位于 `/usr/share/xiaomi/xaudio_engine.conf`，引擎版本 `xaudio_s12a_1.4.1_0`。
   - 麦克风采样率：16kHz 16-bit PCM。
   - 声学前端算法：内置 AEC（回声消除）、BF（波束成形降噪）、DOA（声源测向）。
2. **唤醒词模型**：
   - 模型文件位于 `/usr/share/xiaomi/wakeup_model.bin`。
   - 本地轻量级深度神经网络（DNN-VAD）位于 `/usr/share/xiaomi/dnn_vad_model/`。
   - 当检测到唤醒词“小爱同学”时，计算置信度分数；若达标，触发硬件唤醒中断。
3. **音频编码输出**：
   - 音频采用 **Opus 32kbps** 实时编码压缩（命令行参数 `-r opus32 -l`），大幅减少内存占用并降低流式上传带宽。
   - 音频流通过 Unix Domain Socket 抛送给 `mico_aivs_lab`。

### 4.2 语音服务总线适配器 (`pns_ubus_helper`)
- 位于 `/usr/bin/pns_ubus_helper`，通过管道 `/tmp/mipns/pnshelper.fifo` 与 `mipns-xiaomi` 建立控制握手。
- **分布式唤醒仲裁 (MDSpeech)**：在多台小米音箱处于同一直播网络时，通过 UDP 局域网广播唤醒置信度分数与声能值，仅由最优距离设备应答，其余设备自动退回监听状态。
- **状态控制文件**：
  - `/tmp/mipns/mute`: 麦克风静音标志文件。
  - `/data/mipns/dialog_continuous`: 连续对话使能开关。
  - `/data/mipns/oneshot`: 一句话连说开关。

### 4.3 小爱智能语音核心协议客户端 (`mico_aivs_lab`)
`mico_aivs_lab` 是全机最复杂的 C++ 业务程序，实现了小米完整的 **AIVS 2.0+ (Artificial Intelligence Voice Service)** 协议：
1. **连接与鉴权机制**：
   - 建立长连接至 `access.speech.ai.xiaomi.com:443`（通过 TLS WebSocket，`link_mode: ws-wss`）。
   - 鉴权依赖 `/data/miio/miio_token` 及公私钥对认证。
2. **流式交互协议模型**：
   - **上行链路 (Uplink)**：
     - `SpeechRecognizer.Recognize`: 发送唤醒事件元数据（音频格式、采样率、唤醒词位置）。
     - 发送连续的 Opus 32k 二进制音频切片帧。
     - 本地 VAD 判停后发送 `SpeechRecognizer.RecognizeStreamFinished`。
   - **下行链路 (Downlink Directives)**：云端下发标准化指令集：
     - `SpeechRecognizer.RecognizeResult`: ASR 实时转写文字流。
     - `Dialog.EnterTemporaryContinuousDialog`: 指示设备在播放完 TTS 后保持麦克风开启，监听下一轮输入。
     - `SpeechSynthesizer.Synthesize`: 下发 TTS 合成音频流或 URL。
     - `AudioPlayer.Play`: 音乐、新闻等流媒体播放指令。
     - `MiotController.Operate`: 米家智能家居设备控制指令。
     - `Phone.Call` / `Phone.HangUp`: VoIP 呼叫指令。
3. **为什么原厂无法连续对话（一问一答）？**
   - 逆向分析表明：**底层固件完全支持连续对话**（存在 `EnterTemporaryContinuousDialog` 和 `dialog_continuous` 逻辑）。
   - 但小米官方将连续对话功能绑定在服务端白名单及 `/data/mipns/dialog_continuous` 配置文件上。在官方下发普通问答指令时，云端指令中未附带 `ExpectSpeech` 或 `EnterTemporaryContinuousDialog` directive，导致 `mico_aivs_lab` 在播放完毕后默认直接调用 `service_running` 关闭当前 session。

### 4.4 本地AI与TTS合成中枢 (`mibrain_service`)
- 提供 `mibrain` UBUS 服务，充当上层应用与底层语音客户端的适配层。
- 负责调用云端 TTS 接口并将音频写入 `/tmp/tts/tts_*.opus`。
- 本地脚本（如 `tts_play.sh`）直接通过此服务向扬声器播报任意语音。

---

## 5. 米家智能家居与IoT控制逻辑 (`miio_client` & `mibt_mesh`)

音箱在米家生态中扮演双重角色：**受控设备 (Device)** 与 **本地智能网关 (Mesh Gateway)**。

```mermaid
sequenceDiagram
    autonumber
    actor User as 用户语音
    participant MIC as 麦克风/mipns
    participant AIVS as mico_aivs_lab
    participant CLOUD as 小爱语音云
    participant MIIO as miio_client (127.0.0.1:54322)
    participant MESH as mibt_mesh (127.0.0.1:54323)
    participant DEV as 米家智能灯/插座

    User->>MIC: "把客厅灯打开"
    MIC->>AIVS: 音频流
    AIVS->>CLOUD: 流式 ASR + NLU
    CLOUD-->>AIVS: 下发 MiotController.Operate Directive
    alt 本地蓝牙Mesh设备
        AIVS->>MESH: UBUS / Local Socket
        MESH->>DEV: BLE Mesh 数据包直接控制 (低延迟)
    alt 普通 Wi-Fi / Zigbee 设备
        AIVS->>MIIO: UBUS 调用 miot_rpc
        MIIO->>DEV: 局域网加密 UDP/TCP 或云端转发
    end
    AIVS->>User: TTS播报: "已经为您打开客厅的灯"
```

1. **核心参数**：
   - 音箱自身的 Device ID (DID): `281878730`
   - 设备模型 (Model): `xiaomi.wifispeaker.s12`
   - 产品 ID (Product ID): `2287`
2. **通信通道**：
   - 内部端口 `54322`: `miio_client` 本地 RPC 监听端口，供本机程序通过加密 JSON 协议下发指令。
   - 内部端口 `54323`: 专供 `mibt_mesh`（蓝牙 Mesh 模块）交互的通信端口。
   - 外部端口 `443`: 长连接至米家 IoT 云端 (`ot.io.mi.com`)，负责跨设备协同与状态同步。

---

## 6. VoIP网络通话业务逻辑 (`voip_service` & `voip_helper`)

音箱支持“打电话给老王”的双向高清网络通话功能：

1. **双底层架构**：
   - **Agora (声网 RTC SDK)**：用于手机 App（小米通话/米家）与音箱间的互联网高清音视频/语音直连。
   - **CMCC-IMS (中国移动 VoLTE/SIP)**：在移动运营商定制版本中，直接通过 SIP 协议接入中国移动 IMS 核心网拨打普通电话。
2. **通话信令流程**：
   - **鉴权准备**：启动时调用 `matool_get_mimc_token` 获取小米即时通讯云 (MIMC) Token，保存在 `/data/voip/mimc_token`。
   - **呼叫发起 (Callout)**：
     - 用户说“打电话给老王” -> AIVS 云端根据通讯录解析出联系人 ID (`contact_id`) 和账号 -> 下发 `Phone.Call` 指令。
     - `mico_aivs_lab` 触发 `voip_helper -e callout -i <contact_id> -m "老王"`。
     - `voip_service` 调用 Agora SDK 加入通话房间，并通过 `miplayer` 循环播放回铃音 `/usr/share/common_sound/voip_ringback.opus`。
   - **来电通知 (Callin)**：
     - 云端通过 MQTT (`messagingagent`) 或 MIMC 推送来电通知。
     - `voip_helper -e ring_tts "老王来电"`：调用 `mibrain text_to_speech` 合成“老王来电”语音，与铃声交替循环播放。
     - 用户喊“接听”或触摸顶部面板 -> `voip_helper -e pickup_local`。
     - 麦克风与扬声器流直接切换至 VoIP 音频管道 `/tmp/mico-voip-audio.fifo`，此时暂停后台小爱语音识别服务，避免通话声音被误识别为指令。

---

## 7. 多媒体音频播放系统 (`mediaplayer` & `nano_httpd`)

1. **音频架构**：
   - 核心服务为 `/usr/bin/mediaplayer`，底层基于定制裁剪版 FFmpeg (`libffmpeg-miplayer.so`) 和 ALSA 声卡驱动。
   - 支持格式：Opus, AAC, MP3, WAV, FLAC 等。
2. **双通道状态机与 Stash (暂存) 机制**：
   - 音箱播放系统分为**前景通道 (Foreground)** 和 **暂存通道 (Stash)**。
   - 当正在播放音乐时发生唤醒或收到通知：
     1. `mediaplayer` 记录当前音乐的 URL、解码位置（精确到毫秒）、音量。
     2. 将音乐音量平滑渐变降低 (Ducking) 或暂停。
     3. 切换至临时通道播放系统提示音或 TTS。
     4. TTS 播放完毕后，从 Stash 中恢复音乐原状态与播放位置继续播放。
3. **`nano_httpd` 本地中继服务**：
   - 监听 `127.0.0.1:8888`。
   - 由于 `mediaplayer` 专为 HTTP/HTTPS 流媒体设计，本地合成的实时 TTS 往往通过 FIFO 管道流出；`nano_httpd` 将 FIFO 包装成标准 `http://127.0.0.1:8888/tmp/tts/tts_xxx.opus` 流式响应，解决了本地文件并发读写的死锁与卡顿问题。

---

## 8. 云端推送与设备管理通道 (`messagingagent`)

- 服务位于 `/usr/bin/messagingagent`。
- **协议**：MQTT 协议，长连接至小米云推送服务器（当前设备连接 IP 为 `120.133.85.227:1884`）。
- **核心职能**：
  - 手机端“小爱音箱 App”与设备的远程实时交互（查歌、点歌、闹钟增删、夜间模式设定）。
  - 设备状态上报 (`report_events`, `add_device_log`)。
  - 固件 OTA 检查与静默升级唤醒 (`/bin/ota`)。
  - 本地令牌生命周期管理 (`DeviceTokenV2`)。

---

## 9. 状态配置与密钥存储体系 (`micocfg` / `matool` / `/data`)

设备关键参数存储在可读写分区 `/data` 及固件环境变量中：

| 关键文件/配置 | 存储位置 | 作用与含义 |
| :--- | :--- | :--- |
| `binfo` | `/data/etc/binfo` | 固化设备出厂硬件信息：SN, Wi-Fi MAC, BT MAC, MIIO DID, MIIO Key |
| `miio_token` | `/data/miio/miio_token` | 米家局域网与云端加密通讯 Token (32位十六进制/明文字符串) |
| `messaging_token.cfg` | `/data/etc/messaging_token.cfg` | MQTT 推送长连接凭证 |
| `aivs_config` | `/data/mipns/aivs_config` | AIVS 接入配置：WSS 路由列表、RSA 公钥、上报采样率等 |
| `player.cfg` | `/usr/share/mico/player.cfg` | 默认音量等级曲线、提示音路径、云端 API 地址配置 |
| `micocfg` | `/usr/bin/micocfg` | 设备软硬件状态查询总线工具（支持查询 `sn`, `mac`, `token`, `volume` 等） |
| `matool` | `/usr/bin/matool` | 与小米 `api2.mina.mi.com` 交互的高级工具（获取歌单、刷新Token、上报日志等） |

---

## 10. 保留原厂能力前提下的第三方能力拓展与开发方案

为了在**完全保留官方小爱语音、米家智能家居控制、VoIP网络通话、原厂音乐播放**的前提下，拓展大语言模型（如 DeepSeek / Qwen / GPT）及连续多轮对话能力，基于上述逆向事实提出以下架构方案：

### 推荐方案：基于 UBUS 事件监听与无损抢断的“智能大脑并联”架构

```mermaid
flowchart TD
    WAKE["用户唤醒：'小爱同学'"] --> MIPNS["mipns-xiaomi 本地唤醒"]
    MIPNS --> AIVS["mico_aivs_lab 正常向小米云端请求"]
    
    subgraph Custom_Daemon ["第三方自定义守护进程 (运行于设备或局域网主机)"]
        HOOK["日志/UBUS 监听器<br/>(监听 ASR 识别结果)"]
        ROUTER{"意图判定路由"}
        LLM_ENGINE["外接大模型服务<br/>(DeepSeek / Qwen / OpenAI)"]
        STATE_MACHINE["多轮对话会话状态机"]
    end

    AIVS -.->|ASR 实时文本| HOOK
    HOOK --> ROUTER

    ROUTER -->|原厂基础意图:<br/>'开灯' / '打电话给老王' / '调大音量'| NATIVE["放行给小米官方执行<br/>(智能家居/VoIP/原生音乐正常工作)"]
    
    ROUTER -->|大模型百科/聊天/长问答:<br/>'为什么天空是蓝色的' / 复杂逻辑| INTERCEPT["触发抢断模式"]
    
    INTERCEPT -->|1. 压制官方回复| STOP_AIVS["ubus call mediaplayer player_play_operation '{\"action\":\"stop\"}'"]
    INTERCEPT -->|2. 发送LLM查询| LLM_ENGINE
    LLM_ENGINE -->|流式返回解答| STATE_MACHINE
    STATE_MACHINE -->|3. 本地TTS播放| TTS_PLAY["ubus call mibrain text_to_speech '{\"text\":\"...\"}'<br/>或自建 Edge-TTS 投送播放器"]
    STATE_MACHINE -->|4. 维持连续对话| KEEP_ALIVE["ubus call pnshelper event_notify '{\"src\":1, \"event\":0}'<br/>保持麦克风开启，无需重复喊小爱同学"]
```

### 核心实现要点：
1. **零破坏、高可靠**：
   - 不修改系统 SquashFS 固件，所有逻辑放置于 `/data/` 分区或局域网独立服务器。
   - 如果自定义进程异常或退出，系统自动回退至 100% 原厂模式，绝不影响音箱正常功能。
2. **精准意图分流 (Router)**：
   - 当 ASR 捕获的文本命中米家控制词（“打开”、“关闭”、“调高”、“播放歌曲”、“打电话”）时，不做任何拦截，由原厂 `mico_aivs_lab` 和 `miio_client` 原生执行。
   - 当命中了问答、翻译、推理、知识问询或闲聊时，毫秒级向 `mediaplayer` 发送 `stop` 指令截断官方生硬的回答，由外接 LLM 实时接管并生成富有智慧的回复。
3. **连续对话 (Multi-turn Conversation) 实现**：
   - 逆向分析已证实系统原生具备连续对话的控制接口。
   - 在 LLM 播报完毕后，通过调用 `/etc/init.d/pns mic_open` 或 `ubus call pnshelper event_notify '{"src":1, "event":0}'`，即可让顶环指示灯常亮并重新激活麦克风监听，无需用户再次呼唤“小爱同学”，从而实现真正流畅的多轮对话。
4. **国内网络适配**：
   - 可在设备端或国内内网机上接入 DeepSeek、Qwen（通义千问）或国内大模型 API，延迟控制在 300ms ~ 800ms 内，体验远超原厂云端服务。
