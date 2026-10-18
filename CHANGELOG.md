# 变更日志 (CHANGELOG)

本项目遵循 [Semantic Versioning (语义化版本规范)](https://semver.org/lang/zh-CN/)。

---

## [v1.1.0] - 2026-10-18 (双引擎融合与声学架构重构版 Dual Engine & Acoustic Evolution)

### 🌟 核心功能与亮点
- **深度集成火山引擎 豆包端到端全双工大模型 (1.2.6.1 / Seeduplex)**：
  - 音箱端静态编译 Go 客户端 (`doubao_client`)，国内边缘 WebSocket 直接建连，物理延迟仅 10~30ms；
  - 专属双触发词接入：“小爱同学，豆包豆包” / “小爱同学，启动豆包”；
  - 专属视觉指示：点亮 **Doubao Green 活力翡翠绿光环 (`0x00ff00`)**。
- **声学架构重大重构（从“软件门限与伪静音”转变为“原厂硬件AEC+云端原生VAD直通”）**：
  - **彻底废除端侧 RMS 门限剪裁**：移除所有人为计算的 RMS 音量判断和播放期间的数字静音帧（`0x00`）填充逻辑，解决用户插话时弱读辅音被截断引发的“话没说完云端就抢答”与“吞字卡顿”问题；
  - **100% 信任原厂 DSP 硬件回声消除**：完全复用 `mipns-xiaomi` VoIP 模式 2 硬件参考环路（消回音能力达 -35dB~-40dB），保持 20ms PCM 帧的原汁原味连续上推；
  - **云端原生语义 VAD 接管打断**：依据云端下发的首字识别事件（`input_audio_transcription.started`）实时清空本地音频播放缓冲，实现最自然的拟真人插话打断；
  - **云端 ASR 文本驱动静音超时**：10 秒静音倒计时看门狗与云端下发的真实用户转写文本深度对齐，彻底免疫室内空调、车流等 500~800 RMS 的环境底噪干扰，无声 10 秒精准退出。
- **双引擎统一配置管理 (`/data/gemini/client.conf`)**：
  - 支持双引擎独立唤醒词配置（`TRIGGER_KEYWORDS_GEMINI` 与 `TRIGGER_KEYWORDS_DOUBAO`）；
  - 统一支持通用结束语（`EXIT_KEYWORDS="结束对话"`）与统一静音超时（`SILENCE_TIMEOUT=10`）。

---

## [v1.0.0] - 2026-10-16 (里程碑稳定版 Milestone Release)

### 🌟 核心功能与亮点
- **零刷机原生双全工接入**：保留小爱音箱（S12A / LX06）100% 原厂功能（米家控制、VoIP 通话、闹钟、天气等），改造仅存放于 `/data/gemini/` 可写分区，只读 SquashFS 零改动。
- **Google Gemini Live 实时语音双向流 (`bidiGenerateContent`)**：毫秒级响应，支持低延迟全双工双向音频通话。
- **原生硬件 AEC 回声消除**：复用联发科 `mipns-xiaomi` 硬件声学引擎，杜绝扬声器自激回声，实现自然流畅的随时插话打断（Barge-in）。
- **Dirac 硬件调音修复垫片 (`libdirac_fix.so`)**：通过 LD_PRELOAD 解决只读分区缺少 Dirac 硬件 EQ 调音配置导致的音频丢弃与破音问题。
- **跨网抗抖动自适应缓存**：ALSA notify 虚拟设备配置 500ms 环形硬件缓冲区与 250ms 启动预加载缓冲，平滑吸收 300ms+ WAN 网络延迟抖动。
- **独占 Sunset Amber（暖金日落橙）状态光环**：会话接入时点亮暖金色专属光环，待机恢复原厂冰蓝光环。
- **Google 官方浮动别名追踪与 1008 异常自愈（Auto-Fallback）**：
  - 生产旗舰优先使用 `gemini-3.8-live`；
  - 支持官方 Native Audio 活体长效别名 `gemini-2.5-flash-native-audio-latest`；
  - 遇到模型弃用或不存在（1008 错误）时，网关在毫秒级自动切换长效浮动别名重连，无缝自愈。
- **断电开机自启动与永久 SSH 激活**：
  - 发现并利用原厂 `/etc/init.d/mibt_mesh` 插件扩展切入点（`/data/miio_mpkg/bin/mibt_mesh`），无需刷机实现开机自动恢复运行；
  - 写入 `/data/ssh_en` 固化 Dropbear SSH 远程访问权限，断电重启永不失联。
- **客户端与网关完全解耦**：
  - 音箱端通过 `/data/gemini/client.conf` 配置 VPS 地址（支持局域网、ZeroTier、公网 IP 或动态域名）与唤醒接入词（`启动双子座`、`开启双子座`、`召唤双子座`）；
  - 退场词收敛为唯一指令 `结束对话`，杜绝外语口语练习或日常闲聊误退出。
- **麦克风数据流连续自愈看门狗**：毫秒级实时监测数据流，遇管道假死 500ms 自动重拉 VoIP 采集。

---

## [v0.9.0] - 2026-10-15 (内测验证版)
- 完成 S12A 固件全面逆向分析与通信协议逆向；
- 突破 MediaTek MT8516 VoIP 桥接协议；
- 实现 Python 网关全双工音频流中继。
