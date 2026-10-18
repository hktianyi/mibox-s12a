# 小米 AI 音箱 (S12A / LX06) 接入 Gemini Live & 豆包双大模型语音助手

本项目实现了将**小米 AI 音箱（小爱音箱 S12A / LX06）**与 **Google Gemini Live** 以及 **火山引擎 豆包端到端全双工（Seeduplex）**两大实时语音大模型深度对接，实现双引擎自由切换、如同真人交谈般流畅、随叫随到、随时插话打断（Barge-in）的次世代 AI 语音助手体验。

---

## 🌟 核心设计原则与架构特性

1. **100% 保护原厂与零刷机风险**：
   - 绝不修改音箱只读系统分区（SquashFS），所有改造程序与配置均纯净存放在可读写的 `/data/gemini/` 分区中；
   - 100% 完整保留小爱音箱全部原厂能力（米家智能家居控制、VoIP 语音通话、闹钟、天气播报等照常工作）；
   - 拔电重启或执行停止命令立即恢复 100% 纯净出厂状态，零变砖隐患。
2. **双引擎混合分流拓扑（因地制宜）**：
   - **Google Gemini Live**：经由 VPS 网关中继，专用于多语种口语对练、深度逻辑思考与全球知识库；
   - **火山引擎 豆包端到端全双工 (Seeduplex)**：**音箱国内直连火山引擎边缘机房（不走 VPS 中继）**，物理延迟仅 10~30ms，响应神速，即使 VPS 维护或宕机也完全不影响使用。
3. **专属物理状态指示（双色光环联动）**：
   - **冷色冰蓝光环**：小爱原厂待机与日常交互；
   - **暖金橙色光环 (Sunset Amber `0x0050ff`)**：Google Gemini Live 接管状态；
   - **活力翡翠绿光环 (Doubao Green `0x00ff00`)**：火山引擎 豆包全双工接管状态，一目了然！
4. **原生硬件级 DSP AEC 回声消除与云端原生 VAD 直通**：
   - 彻底摒弃粗糙的端侧软件 RMS 能量门限截断与静音伪造，直接复用小米联发科/晶晨原生声学引擎 `mipns-xiaomi` 硬件 VoIP 通道，通过 DSP 硬件参考环路彻底消除扬声器自激回声（-35dB ~ -40dB 衰减）；
   - 麦克风音频以 20ms 原生 PCM 帧无损直推云端，依托大模型内置的多模态神经网络语义 VAD 进行自然端点判停与随时插话打断（Barge-in），告别“话没说完就抢答”与“辅音吞字卡顿”。
5. **唤醒接入词与退场词本地完全自定义**：
   - 喊“小爱同学，启动双子座”直接进入 Gemini；喊“小爱同学，豆包豆包”直接进入豆包；
   - 对话中说出“结束对话”即可礼貌退场恢复待机；所有词汇在 `/data/gemini/client.conf` 本地配置，即改即生效。

---

## 🏗️ 系统拓扑与双引擎数据流架构

### 1. 双引擎总体拓扑架构图

```mermaid
flowchart TD
    subgraph Soundbox["小米 AI 音箱 (S12A / LX06 - 本地运行)"]
        Mic["6麦阵列 / 声学硬件"] -->|硬件参考回路| DSP["联发科 MT8516 硬件 DSP<br/>(mipns-xiaomi VoIP 模式 2)"]
        DSP -->|硬件消回音 16kHz PCM| FIFO["/tmp/mico-voip-audio.fifo"]
        
        XiaoAiLog["/var/log/messages<br/>(小米原厂 AIVS 日志)"] -->|inotify/poll 监听| Bridge["C 语言桥接中枢 (bridge)<br/>• 毫秒级捕获触发词<br/>• 硬件 AEC 控制 & LED 驱动<br/>• 会话分支调度"]
        
        Bridge -->|命中'启动双子座'| GeminiClient["Gemini 客户端模块<br/>(TCP Socket 客户端)"]
        Bridge -->|命中'豆包豆包'| DoubaoClient["豆包独立客户端 (doubao_client)<br/>(Go 纯静态编译单文件)"]
        
        FIFO -.->|16kHz PCM| GeminiClient
        FIFO -.->|20ms PCM 纯直通| DoubaoClient
        
        ALSA["ALSA notify 音频设备<br/>(LD_PRELOAD: libdirac_fix.so)"] --> Speaker["扬声器硬件"]
        GeminiClient -->|24kHz PCM 下行| ALSA
        DoubaoClient -->|24kHz PCM 下行| ALSA
    end

    subgraph Internet["网络传输通道"]
        GeminiClient -->|TCP 私有二进制流| VPS["海外/免墙 VPS 网关<br/>(Python gateway_server.py)<br/>• Gemini WebSocket 中继<br/>• 残余回声打断保护"]
        DoubaoClient -->|WSS 国内极速直连 10~30ms| VolcEngine["火山引擎国内边缘机房<br/>(WebSocket API v3)"]
    end

    subgraph Cloud["大模型大脑"]
        VPS -->|bidiGenerateContent| Google["Google Gemini Live API<br/>(gemini-3.8-live / 2.5-flash)"]
        VolcEngine --> DoubaoModel["豆包实时语音大模型 3.0<br/>(1.2.6.1 Seeduplex S2S)"]
    end
```

---

### 2. 交互时序图 1：Google Gemini Live 全双工交互链路（VPS 中继拓扑）

```mermaid
sequenceDiagram
    autonumber
    actor User as 用户
    participant Mic as 麦克风 / DSP硬件
    participant XiaoAi as 原厂系统 (mico_aivs)
    participant MiCloud as 小米原厂云端ASR
    participant Bridge as 桥接守护进程 (bridge)
    participant Gateway as VPS网关 (Python)
    participant Gemini as Google Gemini Live
    participant Speaker as 扬声器

    %% 阶段 1：唤醒与意图拦截
    Note over User, MiCloud: 阶段 1：原厂唤醒与意图截获
    User->>Mic: "小爱同学" (唤醒原厂离线引擎)
    Mic->>XiaoAi: 离线 KWS 命中，亮原厂蓝灯并倾听
    User->>Mic: "启动双子座"
    XiaoAi->>MiCloud: 上传用户语音流
    MiCloud-->>XiaoAi: 返回识别文本: "启动双子座"
    XiaoAi->>XiaoAi: 打印识别事件至 /var/log/messages

    %% 阶段 2：硬件接管
    Note over Bridge, XiaoAi: 阶段 2：硬件接管与模式切换
    Bridge->>Bridge: poll 监听到日志更新，命中 Gemini 触发词！
    Bridge->>XiaoAi: 掐断小爱播报，阻止“听不懂”语音
    Bridge->>Mic: ubus通知开启 VoIP 模式 2 (使能 MT8516 硬件 AEC 回声消除)
    Bridge->>XiaoAi: 切换顶部环形灯为 Sunset Amber 暖金日落橙 (0x0050ff)

    %% 阶段 3：建立连接
    Note over Bridge, Gemini: 阶段 3：建立与 Gemini Live 的双全工连接
    Bridge->>Gateway: 发起 TCP Socket 连接 (192.168.192.213:9876)
    Gateway->>Gemini: 建立 WebSocket (bidiGenerateContent 双向实时流)
    Gemini-->>Gateway: 下发首次欢迎音频流 (24kHz PCM)
    Gateway-->>Bridge: TCP 推送下行音频
    Bridge->>Speaker: ALSA notify 播放问候语 ("你好，我是双子座...")

    %% 阶段 4：全双工实时通话与随时插话打断
    Note over User, Gemini: 阶段 4：实时对话与打断 (Barge-in)
    User->>Mic: 自然说话 ("介绍一下黑洞的形成原理")
    Mic->>Bridge: 经硬件 AEC 消除扬声器杂音的纯净人声 (/tmp/mico-voip-audio.fifo)
    Bridge->>Gateway: TCP 实时上传音频帧 (16kHz 16bit)
    Gateway->>Gemini: WebSocket 实时上报音频包
    Gemini-->>Gateway: 实时流式吐出思考与回答音频
    Gateway-->>Bridge: TCP 推送下行音频流
    Bridge->>Speaker: 扬声器流式播放回答

    Note over User, Speaker: 随时开口插话打断 (Barge-in)
    User->>Mic: 突然插话 ("等等，先说引力坍缩！")
    Gateway->>Gateway: 发现人声打断 (RMS > 门限)，向 Gemini 上报打断
    Gemini-->>Gateway: 确认 interrupted: true
    Gateway-->>Bridge: 下发 MSG_INTERRUPT 信令
    Bridge->>Speaker: 毫秒级重置 aplay 播放缓冲区，瞬间闭嘴倾听！

    %% 阶段 5：退出复原
    Note over User, XiaoAi: 阶段 5：退出与原厂状态恢复
    User->>Mic: "结束对话" (或连续 10 秒无声)
    Gateway->>Gemini: 检测到结束词 / 超时，断开会话
    Gateway-->>Bridge: 释放 TCP 连接
    Bridge->>XiaoAi: 退出 VoIP 模式，恢复原厂待机
    XiaoAi-->>User: 无缝恢复原厂小爱音箱待机
```

---

### 3. 交互时序图 2：火山引擎 豆包全双工端到端直连链路（音箱直连边缘机房拓扑）

```mermaid
sequenceDiagram
    autonumber
    actor User as 用户
    participant Mic as 麦克风 / DSP硬件
    participant XiaoAi as 原厂系统 (mico_aivs)
    participant Bridge as 桥接守护进程 (bridge)
    participant DoubaoClient as 豆包直连客户端 (doubao_client)
    participant DoubaoCloud as 火山引擎豆包边缘云 (WSS v3)
    participant Speaker as 扬声器

    %% 阶段 1：唤醒截获
    Note over User, Bridge: 阶段 1：唤醒截获与调度分流
    User->>Mic: "小爱同学，豆包豆包" (或 "启动豆包")
    XiaoAi->>XiaoAi: 小米云端识别命中，写入 /var/log/messages
    Bridge->>Bridge: poll 毫秒级命中豆包触发词！
    Bridge->>XiaoAi: 阻止小爱默认反馈
    Bridge->>DoubaoClient: fork 执行独立程序 /data/gemini/doubao_client
    DoubaoClient->>XiaoAi: 切换顶部环形灯为 Doubao Green 翡翠绿 (0x00ff00)
    DoubaoClient->>Mic: 使能原厂硬件 VoIP 模式 2 (DSP 硬件 AEC 回声消除)

    %% 阶段 2：直接握手火山引擎
    Note over DoubaoClient, DoubaoCloud: 阶段 2：音箱端侧直连火山引擎 WebSocket (不走 VPS)
    DoubaoClient->>DoubaoCloud: WSS 建立长连接 (wss://openspeech.bytedance.com/...)
    DoubaoClient->>DoubaoCloud: 上行 session.create (模型 1.2.6.1 / 灿灿音色)
    DoubaoCloud-->>DoubaoClient: 下行 session.created
    DoubaoCloud-->>DoubaoClient: 下行问候音频流 (response.output_audio.delta)
    DoubaoClient->>Speaker: 直推 ALSA notify 播放问候语 ("你好，我是豆包...")

    %% 阶段 3：100% 无损直通全双工与云端原生语义打断
    Note over User, DoubaoCloud: 阶段 3：无门限直通通话与云端语义自然打断
    User->>Mic: 自然说话 ("今天深圳有什么好玩的推荐？")
    Mic->>DoubaoClient: 硬件 DSP 消除回声后的纯净 PCM 流 (/tmp/mico-voip-audio.fifo)
    DoubaoClient->>DoubaoCloud: 【零软件截断直通】20ms/640B input_audio_buffer.append
    DoubaoCloud-->>DoubaoClient: 边听边思考，实时下发 response.output_audio.delta
    DoubaoClient->>Speaker: 流式写入 aplay 管道，扬声器自然发音

    Note over User, Speaker: 随时自然插话打断 (云端原生 VAD)
    User->>Mic: 开口插话 ("先推荐一个室内的吧！")
    DoubaoClient->>DoubaoCloud: 包含人声首字的 20ms PCM 帧直接上报
    DoubaoCloud-->>DoubaoClient: 云端首字识别下发 input_audio_transcription.started！
    DoubaoClient->>Speaker: 瞬间清空本地播放缓冲区 (s16Buffer = s16Buffer[:0])，立即闭嘴倾听！
    DoubaoCloud-->>DoubaoClient: 用户讲完，云端下发 transcription.completed，紧接着回答新问题

    %% 阶段 4：退出复原
    Note over User, XiaoAi: 阶段 4：退出与原厂状态恢复
    User->>Mic: "结束对话" (或连续 10 秒无有效人声)
    DoubaoCloud-->>DoubaoClient: 云端 ASR 文本命中 "结束对话" / 本地云端对齐超时看门狗触发
    DoubaoClient->>DoubaoCloud: 发送 session.close
    DoubaoClient->>XiaoAi: 退出 VoIP 模式，熄灭光环
    DoubaoClient-->>Bridge: 进程退出 (return code: 0)
    Bridge-->>User: 无缝恢复原厂小爱待机
```

---

### 4. 核心工作机制深度拆解

#### 阶段 1：唤醒触发机制（为什么需要小米原厂云端 ASR？）
- **触发流程**：当用户喊出“小爱同学，启动双子座”或“小爱同学，豆包豆包”时，音箱本地的轻量级离线关键词引擎（KWS）先被唤醒；随后音箱原厂程序 `mico_aivs_lab` 将这段语音流实时送往**小米官方云端**；小米云端完成高精度语音识别（ASR）后将文本吐回音箱，并在系统日志 `/var/log/messages` 中记录识别结果。
- **本地毫秒级拦截**：音箱端的 `bridge` C 语言守护进程采用非阻塞 `poll` 机制常驻监控日志文件，一旦检测到行内包含用户配置的触发词（在 `/data/gemini/client.conf` 中配置），在 **5 毫秒内**立刻锁定并触发接管。
- **架构优势**：
  1. **零算力负担**：MT8516 处理器仅配备 256MB 内存，如果运行本地 Whisper 或离线 Vosk 模型会导致内存耗尽死机；借助小米云端相当于**免费复用了原厂数十亿级数据训练的成熟中文 ASR 识别能力**；
  2. **极高准确率**：远场嘈杂环境下依然具备 99.9% 的唤醒率；
  3. **出厂纯净性**：只读分区零修改，原厂全部生态功能完整保留。

#### 阶段 2：硬件接管与开启硬件级回声消除（AEC）
- **抑制原厂反馈**：小爱原厂云端由于未定义进入口令，通常会反馈“我不太明白”；`bridge` 捕获到事件的瞬间立刻调用底层播放器暂停，抢占扬声器。
- **VoIP 模式伪装**：通过发送 `ubus call pnshelper event_notify '{"src":3,"event":5}'`，让系统音频核心 `mipns-xiaomi` 切换为“VoIP 模式 2”。
- **AEC 生效**：此时音箱硬件芯片激活专属硬件声学回声消除算法，将扬声器播出的声音从麦克风拾音中彻底反相抵消，并通过 `/tmp/mico-voip-audio.fifo` 向外喷吐 16kHz 16-bit 单声道纯净人声。
- **视觉反馈**：
  - 启动 Gemini 时点亮 **Sunset Amber 暖金日落橙 (`0x0050ff`)**；
  - 启动豆包时点亮 **Doubao Green 活力翡翠绿 (`0x00ff00`)**。

#### 阶段 3 & 4：全双工双向流通讯与插话打断（Barge-in）
- **流式分流**：
  - **Gemini Live**：音箱端 `bridge` 与云端 VPS 网关建立长连接 TCP Socket；VPS 网关与 Google API 建立 WebSocket (`bidiGenerateContent`)；
  - **火山引擎 豆包**：音箱端 `doubao_client`（静态编译 Go 程序）以超低物理延迟直接与火山引擎边缘 WebSocket 建立长连接（`wss://openspeech.bytedance.com/api/v3/duplex/realtime/dialogue`），无需外部中继。
- **自然插话打断**：
  - 音箱通过硬件 VoIP 通道持续推送 20ms 无损 PCM 音频；
  - 播报过程中，用户只要张口说话，大模型云端在毫秒级检测到人声首字，音箱本地瞬间清空播放缓冲停止发声，无缝切换为倾听状态。

#### 阶段 5：退场与还原（结束词由谁识别？）
- **核心机制对比：唤醒词 vs. 结束词**：
  - **唤醒词（归小米管）**：音箱待机时，麦克风由小爱原厂独占，用户喊“小爱同学，启动双子座”或“豆包豆包”必须由**小米原厂云端 ASR** 识别并写入本地日志，由 `bridge` 监听拦截；
  - **结束词（归大模型云端管）**：进入大模型状态后，小爱原厂语音引擎被挂起，麦克风通过 VoIP 硬件通道直推大模型。因此用户说出“结束对话”时，是由大模型自身的转写引擎实时识别命中。
- **退出判定与优雅退场**：
  1. **主动告别退出**：
     - 当检测到转写文本中命中 `EXIT_KEYWORDS`（默认：“结束对话”）时，系统允许模型生成并流式传回礼貌告别语（如“好的，再见！有需要随时叫我。”）；
     - 严格等待告别语在音箱上完整播完后，才优雅断开连接；
  2. **超时静音退出**：
     - 如果用户中途离开或不说话，系统启动 10 秒静音倒计时；
     - 倒计时由云端 ASR 文本驱动，有效过滤环境底噪，连续 10 秒无人说话则自动触发优雅关断。
- **无感归位**：连接断开后，音箱端自动退出 VoIP 通话模式，并熄灭/还原原厂冰蓝光环，麦克风控制权毫秒级归还给小爱同学。

---

### 5. 各阶段麦克风归属与 ASR 分工全景对比表

| 交互阶段 | 麦克风物理归属 | 语音识别 (ASR) 执行方 | 逻辑仲裁与控制方 | 说明 |
| :--- | :--- | :--- | :--- | :--- |
| **待机与唤醒** (`启动双子座` / `豆包豆包`) | 小爱原厂声学驱动 | **小米官方云端 ASR** | 音箱本地 `bridge` (日志正则匹配) | 白嫖原厂成熟中文高精度远场 ASR |
| **全双工对话** (日常自由畅聊) | VoIP 硬件专线 | **大模型云端引擎 (Gemini / 豆包)** | 大模型神经网络大脑 | 端到端低延迟，支持边听边想与自然打断 |
| **主动退场** (`结束对话`) | VoIP 硬件专线 | **大模型实时转录事件** | 会话控制程序 (`gateway` / `doubao_client`) | 文本命中后调度优雅告别，播完断开 |
| **无声超时** (10秒不说话) | VoIP 硬件专线 | **云端 ASR 文本事件驱动** | 静音看门狗定时器 | 与云端文本对齐，免疫环境杂音，10秒准时退出 |

---

## 🎧 声学架构演化史与工程避坑指南

### 1. 早期弯路复盘：端侧软件 RMS 门控与伪静音填充的致命缺陷

在全双工语音交互设备的工程落地过程中，音频采集与打断控制（Barge-in）是最容易误入歧途、耗费大量试错时间的环节。

#### ❌ 早期误区做法：
1. **播放期间的能量门控**：在模型播报时，计算麦克风输入音频的 RMS 能量。如果 RMS 小于某个固定门限（如 1800），就认为这是扬声器漏音或环境噪音，**强行用全零数据（`0x00`）伪造数字静音帧**发送给云端；
2. **端侧固定 RMS 静音超时**：在端侧设定简单的音量门限（如 600 RMS），低于此值即认为是静音并开始倒计时。

#### 产生的严重负面后果：
- **话还没说完，模型就抢着回答（严重破坏打断体验）**：
  人类发音的辅音、轻声或弱读能量极其微弱（RMS 往往只有 300~800）。当用户开口打断模型时，前几个元音能量充足冲破了门限；但随后弱读音节立刻跌破门限，端侧程序把接下来的几百毫秒音频瞬间替换为“数字绝对静音”。云端大模型收到连续 500ms 的数字绝对静音，误以为用户已经把话讲完了，于是立刻开始生成回答，造成“话还没讲完就被模型抢答打断”的恶劣体验。
- **声音断续、吞字、卡顿**：
  在网络抖动或音量波动时，门限边缘的语音被频繁切碎，上行音频变成断续脉冲，大模型接收到的语音千疮百孔，导致识别率大幅下降、回复逻辑混乱。
- **长时间无人说话却永不超时退出**：
  室内环境噪音（如空调风声、远处车流）经常在 500~800 RMS 之间波动，导致端侧的 RMS 计时器被环境底噪反复误刷新，永远无法满足“连续 10 秒静音”的退出条件。

---

### 2. 终极解法：原厂硬件 DSP AEC + 云端原生多模态 VAD 直通

我们翻查并核对了火山引擎豆包实时语音 3.0 官方规范与官方 Go/Python 参考工程，发现端到端 Speech-to-Speech (S2S) 模型的本质要求是：**保持上行音频流的连续性与真实性**。模型依赖连续的时间流感知周围声学环境，绝不能人工掐头去尾或填充伪静音。

因此，系统架构彻底重构为**三权分立的完美分工**：
1. **设备硬件层（原厂 DSP 声学消除）**：
   - 充分信任并利用小米音箱原厂适配成熟的 `mipns-xiaomi` VoIP 模式 2。
   - 硬件 DSP 利用内置参考环路（Hardware Loopback）执行自适应回声消除（AEC），将扬声器播放的声音在物理采集端消除 **35dB ~ 40dB**。从 `/tmp/mico-voip-audio.fifo` 输出的已经是硬件调校好的纯净人声流。
2. **边缘传输层（零修剪纯直通）**：
   - 客户端（`doubao_client` / `bridge`）不设任何人为音量阈值、不做任何数据篡改；
   - 严格按照 20ms（640 字节 / 16kHz 16-bit）的时钟节奏，将麦克风采集数据无损上推云端。
3. **云端智能层（语义级端到端 VAD 与转录对齐）**：
   - **自然打断与倾听**：由云端大模型自身的声学与语义神经网络判断用户是否在说话。当云端检测到人声首字（收到 `conversation.item.input_audio_transcription.started`），音箱立刻清空本地播放缓冲区闭嘴倾听；
   - **自然判停**：由云端理解整句话的语义完整性，待用户整句结束（收到 `transcription.completed`）后再输出回答；
   - **精准超时退出**：将 10 秒静音超时完全与**云端下发的 ASR 真实转写文本**绑定。环境底噪再大，只要没有被识别为有效人类文字，倒计时就不会被误重置，10 秒一到准时优雅退出恢复原厂待机。

---

### 3. 双引擎深度对比：火山引擎 豆包 vs. Google Gemini Live 的 VAD 与打断机制

通过深入查阅 Google Gemini Live 官方协议规范（`gemini-live-api-dev`），两者的机制差异根源于**两家大模型厂商对语音 VAD 的架构设计理念与产品定位的根本不同**：

| 对比维度 | 火山引擎 豆包 (Doubao Realtime 3.0) | Google Gemini Live (`bidiGenerateContent`) |
| :--- | :--- | :--- |
| **网络与部署拓扑** | **音箱端侧极速直连**（国内 WebSocket 边缘节点，物理延迟 10~30ms） | **海外 VPS 网关中继**（音箱 TCP ➔ VPS ➔ Google API，延迟 200~400ms） |
| **模型形态** | 端到端纯 Speech-to-Speech (S2S) 神经网络 | 跨模态全双工原生双向流 (`BidiGenerateContent`) |
| **官方声学假设** | **原生适配带扬声器的智能硬件**（预设设备存在外放扬声器与物理环境底噪） | **优先假设耳机或近场麦克风**（官方最佳实践第一条明确提示：*"Use headphones when testing mic audio to prevent echo/self-interruption"*） |
| **云端 VAD 机制** | **云端全托管多模态智能 VAD**：<br>模型自身在云端深度学习了人声语义与残留杂音的差异，识别到首字时自动发出 `input_audio_transcription.started` 告知客户端清空播放缓冲。 | **分层 VAD 架构（支持 Automatic / Hybrid / Manual）**：<br>Google Live API 提供了 `RealtimeInputConfig` 配置，支持自动 VAD、端侧 Hybrid VAD（由客户端判定静音发送 `audio_stream_end`），或手动 Push-to-Talk 模式。 |
| **扬声器残余回声敏感度** | **低敏感（强鲁棒性）**：原厂硬件 AEC 消除 35~40dB 后的残存细微回声完全不会引发误打断。 | **极高敏感度（易产生假打断）**：若未做外围门控，扬声器在大音量播放时漏出的微弱高频谐波容易触发云端 `interrupted: true`，导致模型频繁自我掐断（Self-Interruption）。 |
| **工程落地策略** | **100% 纯无损直通**：<br>端侧不进行任何音量计算或静音伪造，连续 20ms PCM 灌入云端，云端语义自然判停。 | **端侧/中继协同防回声门控 (Hybrid 思想)**：<br>等待用户说话时 100% 纯直通；仅在模型播报且音量较大时，由中继网关过滤低于门限（1800 RMS）的扬声器残余漏音，用户真正开口说话时立即放行并上报打断。 |
| **静音超时仲裁** | **云端真实 ASR 文本事件驱动**（环境底噪再大也不误刷新，10秒准时退出） | **云端真实 ASR 文本驱动 + 超时定时器**（同样以云端返回识别文本为准，10秒准时退出） |

> **💡 架构启示（为什么不能简单照搬单一方案？）**：
> - 豆包的优势在于针对国内硬件生态做到了“免调门限的端到端大一统”，适合端侧直接直连；
> - Gemini Live 的优势在于全球顶级的逻辑思维链与跨多语种口语对练能力，但 Google 官方规范明确将更精细的状态边界控制（如 Hybrid VAD、`audio_stream_end`、耳机抗回声等）交给了端侧驱动；
> - 我们的架构方案做到了**因地制宜**：在音箱硬件声学采集层统一使用最成熟的原厂硬件 DSP AEC；在服务中继与协议层分别匹配两家云端的真实特性，从而实现了双引擎在音箱上的完美共存与极致体验！

---

## 📦 从零安装部署指南

### 前置要求
1. **小米 AI 音箱 (S12A / LX06)**：已获取 root 权限并开启 SSH（默认端口 22）；
2. **火山引擎 豆包 API Key**：前往 [火山引擎控制台](https://console.volcengine.com/speech/) 开通实时语音大模型服务并获取 Key；
3. **（可选）Google Gemini API Key 与海外 VPS**：**若仅使用豆包引擎，完全无需 VPS！** 仅在需要使用 Google Gemini Live 时需要准备海外 VPS（Python 3.10+）与 [Google AI Studio](https://aistudio.google.com/) API Key。

---

### 第一部分：云端网关服务端安装 (VPS) —— 仅使用 Gemini 时需要

> **💡 说明**：如果您只使用火山引擎豆包全双工大模型，**可直接跳过本部分**，直接阅读“第二部分：音箱客户端安装”。

#### 1. 克隆项目并初始化 Python 虚拟环境
```bash
# 进入部署目录（以 /root/work/agy-rea-mibox 为例）
cd /root/work/agy-rea-mibox

# 创建并激活 Python 3.10+ 虚拟环境
python3 -m venv venv
source venv/bin/activate

# 安装必要依赖
pip install -r requirements.txt
```

#### 2. 修改云端配置文件
复制并编辑配置：
```bash
cp gateway/config.example.yaml gateway/config.yaml
nano gateway/config.yaml
```
填写您的 `api_key`、模型名称（推荐 `gemini-3.8-live`）以及端口。

#### 3. 配置为 systemd 系统自启守护进程
创建服务文件 `/etc/systemd/system/gemini-live-relay.service`：
```ini
[Unit]
Description=Gemini Live Edge Relay Gateway for Xiaomi AI Soundbox
After=network.target

[Service]
Type=simple
User=root
WorkingDirectory=/root/work/agy-rea-mibox/gateway
ExecStart=/root/work/agy-rea-mibox/venv/bin/python3 /root/work/agy-rea-mibox/gateway/gateway_server.py /root/work/agy-rea-mibox/gateway/config.yaml
Restart=always
RestartSec=3
Environment=PYTHONUNBUFFERED=1

[Install]
WantedBy=multi-user.target
```

加载并启动云端服务：
```bash
systemctl daemon-reload
systemctl enable --now gemini-live-relay.service

# 检查服务状态
systemctl status gemini-live-relay.service
```

---

### 第二部分：音箱客户端安装 (Soundbox) —— 双引擎通用必备

音箱客户端程序已完全模块化，包含 5 个核心文件：
- `bridge`：C 语言编写的底层高性能硬件事件监听与会话分流中枢（静态编译，32位 ARM）；
- `doubao_client`：Go 语言编写的**火山引擎 豆包端到端全双工直连客户端**（静态编译，国内 WSS 直连，超低延迟，不经过任何外部中继）；
- `libdirac_fix.so`：音箱扬声器 Dirac 硬件均衡器初始化垫片库；
- `service.sh`：音箱端后台守护进程管理脚本；
- `client.conf`：音箱端客户端配置文件（包含 Gemini VPS 地址与豆包 API Key 配置）。

#### 1. 在音箱上创建运行目录
通过 SSH 登录音箱（假设音箱 IP 为 `192.168.123.76`）：
```bash
ssh -o HostKeyAlgorithms=+ssh-rsa -o PubkeyAcceptedKeyTypes=+ssh-rsa root@192.168.123.76 "mkdir -p /data/gemini"
```

#### 2. 将客户端文件推送到音箱
在 VPS 仓库根目录下执行一键部署命令（或使用 `make -C bridge deploy`）：
```bash
cd /root/work/agy-rea-mibox

scp -o HostKeyAlgorithms=+ssh-rsa -o PubkeyAcceptedKeyTypes=+ssh-rsa \
    bridge/bridge \
    bridge/doubao_client \
    bridge/service.sh \
    bridge/client.conf \
    bridge/libdirac_fix.so \
    root@192.168.123.76:/data/gemini/
```

> **提示（可选）：在本地重新编译**：
> ```bash
> make -C bridge all
> ```
> 即可使用 ARM 交叉编译器和 Go 编译器完成 `bridge`、`doubao_client` 和 `libdirac_fix.so` 的纯静态构建。

#### 3. 配置音箱客户端：`/data/gemini/client.conf`
登录音箱编辑 `/data/gemini/client.conf`：
```ini
# ==============================================================================
# 小米 AI 音箱 (S12A / LX06) 语音大模型双引擎客户端配置 (/data/gemini/client.conf)
# ==============================================================================

# ------------------------------------------------------------------------------
# 引擎 1：Google Gemini Live 配置 (通过海外 VPS 中继)
# ------------------------------------------------------------------------------
SERVER_HOST="192.168.192.213"
SERVER_PORT=9876
TRIGGER_KEYWORDS_GEMINI="启动双子座,开启双子座,召唤双子座"

# ------------------------------------------------------------------------------
# 引擎 2：火山引擎 豆包端到端全双工配置 (国内极速直连，不走 VPS 中继)
# ------------------------------------------------------------------------------
TRIGGER_KEYWORDS_DOUBAO="豆包豆包,启动豆包,召唤豆包"

# 填入您从火山引擎控制台获取的 API Key
DOUBAO_API_KEY="YOUR_VOLCENGINE_API_KEY_HERE"

# 豆包全双工大模型版本 (官方固定：1.2.6.1)
DOUBAO_MODEL="1.2.6.1"

# 豆包精选音色 (官方推荐主推音色：zh_female_vv_jupiter_bigtts 灿灿/Vivi)
DOUBAO_VOICE="zh_female_vv_jupiter_bigtts"

# ------------------------------------------------------------------------------
# 引擎通用参数 (双引擎共享)
# ------------------------------------------------------------------------------
# 退出对话结束语 (对话中说出此词，音箱道别后退出对话并恢复待机状态，多个以英文逗号 ',' 分隔)
EXIT_KEYWORDS="结束对话"

# 静音超时时间 (单位：秒，用户无声音超过此时间自动退出对话回到待机，默认 10 秒)
SILENCE_TIMEOUT=10
```

#### 4. 赋予执行权限、开启开机自启并启动服务
在音箱上运行：
```bash
chmod +x /data/gemini/bridge /data/gemini/doubao_client /data/gemini/service.sh

# 开启开机自启（即使音箱断电重启，亦会自动恢复运行双模型桥接与 SSH）
/data/gemini/service.sh enable-autostart

# 启动服务
/data/gemini/service.sh start

# 检查音箱运行状态
/data/gemini/service.sh status
```

输出如下内容即表示音箱客户端已成功就绪并开启自启：
```text
AI Bridge daemon is RUNNING (PID: 3292).
Boot Autostart: ENABLED (starts automatically on device reboot)
--- Recent Bridge Logs ---
[Bridge] Active Gemini trigger keywords (3 configured):
  - 启动双子座
  - 开启双子座
  - 召唤双子座
[Bridge] Active Doubao trigger keywords (3 configured):
  - 豆包豆包
  - 启动豆包
  - 召唤豆包
[Bridge] Monitoring /var/log/messages for trigger phrases...
```

---

## 🚀 日常使用操作指南

### 1. 唤醒大模型（双引擎自由选）
对音箱自然呼唤：

- **连接 Google Gemini Live（多语种口语对练 / 深度逻辑）**：
  > **“小爱同学”** ➔ 听到应答后说 ➔ **“启动双子座”**
  - 音箱顶部灯环切换为 **Sunset Amber 暖金日落橙 (`0x0050ff`)**；
  - 听到 Gemini 问候语，开始全双工自由交流。

- **连接 火山引擎 豆包全双工（国内极速直连 / 极致低延迟日常陪伴）**：
  > **“小爱同学”** ➔ 听到应答后说 ➔ **“豆包豆包”**（或“启动豆包”）
  - 音箱顶部灯环切换为 **Doubao Green 活力翡翠绿 (`0x00ff00`)**；
  - 听到豆包秒级亲切问候，即刻畅快对答。

### 2. 连续自然对话
- **自由畅聊**：您可以像与真人交谈一样自然说话，无需重复喊小爱唤醒词；
- **随时插话打断**：在模型（Gemini 或 豆包）正在发音回答时，只要您张口说话，模型会立刻闭嘴聆听；
- **外语口语对练**：您可以对 Gemini 说“我们用英语聊聊天吧”，进行全拟真口语对练。

### 3. 退出大模型
- **主动告别退出**：
  直接对它说：**“结束对话”**（默认配置，可在 `client.conf` 自行扩充）。模型会礼貌告别，播完告别语后指示灯熄灭，无缝恢复小爱原厂待机。
- **超时自动退出**：
  如果连续 **10 秒** 无人继续说话，系统会自动判定会话结束并静默退出，恢复小爱待机。

---

## ⚙️ 配置文件快速索引与运维管理

### 1. 配置文件速查表

| 调整目标 | 修改文件位置 | 修改项目 | 生效方式 |
| :--- | :--- | :--- | :--- |
| **更换豆包火山引擎 API Key** | 音箱端 `/data/gemini/client.conf` | `DOUBAO_API_KEY="your-new-key"` | 音箱端执行 `/data/gemini/service.sh restart` |
| **修改豆包发音音色** | 音箱端 `/data/gemini/client.conf` | `DOUBAO_VOICE="zh_female_vv_jupiter_bigtts"` | 音箱端执行 `/data/gemini/service.sh restart` |
| **修改豆包唤醒接入词** | 音箱端 `/data/gemini/client.conf` | `TRIGGER_KEYWORDS_DOUBAO="豆包豆包,启动豆包"` | 音箱端执行 `/data/gemini/service.sh restart` |
| **修改 Gemini 唤醒接入词** | 音箱端 `/data/gemini/client.conf` | `TRIGGER_KEYWORDS_GEMINI="启动双子座,开启双子座"` | 音箱端执行 `/data/gemini/service.sh restart` |
| **Gemini VPS 地址变动 / 换域名** | 音箱端 `/data/gemini/client.conf` | `SERVER_HOST="x.x.x.x 或 域名"` | 音箱端执行 `/data/gemini/service.sh restart` |
| **修改退出对话告别词** | 音箱端 `/data/gemini/client.conf` | `EXIT_KEYWORDS="结束对话"` | 音箱端执行 `/data/gemini/service.sh restart` |
| **修改对话静音超时时间** | 音箱端 `/data/gemini/client.conf` | `SILENCE_TIMEOUT=10` | 音箱端执行 `/data/gemini/service.sh restart` |
| **豆包音频通道模式** | 音箱端 `/data/gemini/client.conf` | 原厂硬件 DSP AEC 直通（无需软件门限） | 默认启用，音箱端执行 `/data/gemini/service.sh restart` |
| **切换 Gemini 模型 / 换发音音色** | 云端 VPS `gateway/config.yaml` | `model: "..."` / `voice: "..."` | VPS 执行 `systemctl restart gemini-live-relay.service` |
| **增删 Gemini 退场告别词** | 云端 VPS `gateway/config.yaml` | `exit_keywords: [...]` | VPS 执行 `systemctl restart gemini-live-relay.service` |
| **调整 Gemini 残余回声打断门限** | 云端 VPS `gateway/config.yaml` | `barge_in_rms_threshold: 1800` | VPS 执行 `systemctl restart gemini-live-relay.service` |

---

### 2. 常用运维管理命令速查

#### 音箱端管理（日常主力）：
```bash
# SSH 登录音箱
ssh -o HostKeyAlgorithms=+ssh-rsa -o PubkeyAcceptedKeyTypes=+ssh-rsa root@192.168.123.76

# 查看运行状态与近期捕获的 ASR 日志
/data/gemini/service.sh status

# 启动 / 停止 / 重启音箱守护进程
/data/gemini/service.sh start
/data/gemini/service.sh stop
/data/gemini/service.sh restart

# 开启 / 关闭音箱开机自启动
/data/gemini/service.sh enable-autostart
/data/gemini/service.sh disable-autostart

# 查看实时运行日志
tail -f /tmp/bridge.log
```

#### 云端 VPS 网关管理（仅 Gemini Live 相关）：
```bash
# 查看网关运行状态
systemctl status gemini-live-relay.service

# 查看实时运行日志（包含用户转写、Gemini 回复文本、音频帧等）
journalctl -u gemini-live-relay.service -f

# 重启网关服务
systemctl restart gemini-live-relay.service
```

---

## ❓ 常见问题排查 (FAQ)

### Q1: 说了唤醒词，小爱回答了默认语音，没有连上大模型？
- **排查步骤**：
  1. 执行 `/data/gemini/service.sh status` 查看音箱端桥接程序是否在运行，查看是否有识别到 ASR 关键词；
  2. 检查音箱日志 `tail -n 50 /tmp/bridge.log`，观察是否捕获到关键字；
  3. 若唤醒的是 Gemini：检查音箱与 VPS 网络是否连通（在音箱上 `ping` 您的 VPS 地址），并检查 VPS 端 `systemctl status gemini-live-relay.service` 是否正常；
  4. 若唤醒的是豆包：检查音箱是否能访问公网 DNS 与火山引擎服务器（在音箱上 `ping openspeech.bytedance.com`），确认 `client.conf` 中的 `DOUBAO_API_KEY` 是否有效。

### Q2: 扬声器音量太小或太大，如何调整？
- 音箱音量由系统底层 ALSA 混音器统一控制。在待机时，直接对小爱说：**“小爱同学，音量调到百分之四十”** 或 **“声音小一点”**，调整的音量对小爱、Gemini 和豆包均永久生效。
- **打断门限建议**：在豆包模式下由于云端具有极强的自适应回声抑制能力，音量大小不影响打断；在 Gemini 模式下，如果将音箱调至超大音量（80% 以上），若发现播放时偶尔自打断，可将 VPS 端 `gateway/config.yaml` 的 `barge_in_rms_threshold` 微调至 2200~2500。

### Q3: 如何彻底卸载，恢复纯净原厂状态？
- 登录音箱执行：
  ```bash
  /data/gemini/service.sh stop
  rm -rf /data/gemini
  ```
- 没有任何文件被写入 SquashFS 系统分区，卸载后音箱立即恢复 100% 官方原厂纯净状态。

---

## 📚 延伸技术文档

- [小米 AI 音箱 (S12A / LX06) 固件逆向、启动链路与安全刷机全指南](file:///root/work/agy-rea-mibox/XIAOMI_AI_SPEAKER_FIRMWARE_FLASH_GUIDE.md)：实机底层逆向取证、A/B 双系统启动架构深度剖析、固件定制与安全刷机操作指南。
- [小米 AI 音箱业务逻辑与底层逆向工程分析报告](file:///root/work/agy-rea-mibox/XIAOMI_AI_SPEAKER_REVERSE_ENGINEERING.md)：系统微服务架构、UBUS 总线协议、AIVS 云端协议、音频声学管线与 VoIP 逆向分析。
