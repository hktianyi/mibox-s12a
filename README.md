# 小米 AI 音箱 (S12A / LX06) 接入 Google Gemini Live 语音助手

本项目实现了将**小米 AI 音箱（小爱音箱 S12A / LX06）**与 **Google Gemini Live 全双工实时多模态大模型**无缝对接，实现如同真人交谈般流畅、随叫随到、支持随时插话打断、多语种口语对练的次世代 AI 语音助手体验。

---

## 🌟 核心设计原则与特性

1. **100% 保护原厂与零刷机风险**：
   - 绝不修改音箱只读分区（SquashFS），所有改造程序与配置均纯净存放在可读写的 `/data/gemini/` 目录中；
   - 100% 完整保留小爱音箱全部原厂能力（米家智能家居控制、VoIP 语音通话、闹钟、天气播报等照常工作）；
   - 拔电重启或执行停止命令立即恢复 100% 纯净出厂状态，零变砖隐患。
2. **网络环境完全解耦，告别硬编码**：
   - 音箱客户端通过 `/data/gemini/client.conf` 自由配置服务器地址，**支持 ZeroTier 虚拟内网、局域网 LAN、公网固定 IP 或 DDNS 动态域名**；无论网络环境如何变动，只需修改一行配置即可迁移。
3. **唤醒词本地轻量配置**：
   - 唤醒接入词直接在音箱本地配置文件设定，无需复杂的网络同步，简单透明、启动即用、永不崩溃。
4. **专属物理状态指示**：
   - **冷色冰蓝光环**：小爱原厂待机与交互模式；
   - **暖金橙色光环（Amber Ring）**：Gemini Live 大模型专属接管状态，一目了然。
5. **原生硬件级 AEC 回声消除全双工**：
   - 复用联发科原生声学引擎 `mipns-xiaomi` 硬件 VoIP 通道，彻底消除扬声器自激回声；
   - 毫秒级打断（Barge-in）：Gemini 说话时，用户随时张口即可打断并切换下一轮对话。
6. **广域网抗抖动自适应**：
   - ALSA 底层配置 500ms 环形硬件缓冲区与 250ms 启动预加载缓冲，平滑吸收跨网 300ms+ 的网络延迟与抖动，杜绝破音卡顿。

---

## 📦 从零安装部署指南

### 前置要求
1. **小米 AI 音箱 (S12A / LX06)**：已获取 root 权限并开启 SSH（默认端口 22）；
2. **云端 VPS 服务器**：Linux (Ubuntu 20.04/22.04/Debian 11+ 等)，拥有 Python 3.10+ 环境；
3. **Google Gemini API Key**：从 [Google AI Studio](https://aistudio.google.com/) 免费申请。

---

### 第一部分：云端网关服务端安装 (VPS)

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
编辑 [`gateway/config.yaml`](gateway/config.yaml)：
```yaml
gemini:
  # 填入您的 Google AI Studio API Key
  api_key: "AIzaSy..."

  # 模型选择 (推荐生产旗舰全双工语音模型)
  model: "gemini-3.8-live"

  # 精选音色 (Kore 柔美女声 / Aoede 自然女声 / Charon 磁性男声 / Fenrir 活力男声)
  voice: "Kore"

  # 连续对话静音等待超时 (秒)
  silence_timeout_seconds: 10

  # 回声屏蔽与插话打断能量门限 (调小音箱音量后实测设为 1800 最佳)
  barge_in_rms_threshold: 1800

server:
  host: "0.0.0.0"
  port: 9876
```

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

### 第二部分：音箱客户端安装 (Soundbox)

音箱客户端程序已完全模块化，包含 4 个核心文件：
- `bridge`：C 语言编写的底层高性能硬件事件与 VoIP 音频桥接程序；
- `libdirac_fix.so`：音箱扬声器 Dirac 硬件均衡器初始化垫片库；
- `service.sh`：音箱端后台守护进程管理脚本；
- `client.conf`：音箱端客户端配置文件（配置 VPS 地址与唤醒词）。

#### 1. 在音箱上创建运行目录
通过 SSH 登录音箱（假设音箱 IP 为 `192.168.123.76`）：
```bash
ssh -o HostKeyAlgorithms=+ssh-rsa -o PubkeyAcceptedKeyTypes=+ssh-rsa root@192.168.123.76 "mkdir -p /data/gemini"
```

#### 2. 将客户端文件推送到音箱
在 VPS 仓库根目录下执行传输命令：
```bash
cd /root/work/agy-rea-mibox

scp -o HostKeyAlgorithms=+ssh-rsa -o PubkeyAcceptedKeyTypes=+ssh-rsa \
    bridge/bridge \
    bridge/service.sh \
    bridge/client.conf \
    bridge/libdirac_fix.so \
    root@192.168.123.76:/data/gemini/
```

> **提示（可选）：自己重新编译 `bridge` 源码**：
> 如果您对 `bridge/bridge.c` 源码做了二次开发，可在 VPS 上执行静态交叉编译：
> ```bash
> arm-linux-gnueabihf-gcc -static -O2 bridge/bridge.c -o bridge/bridge -lpthread
> ```

#### 3. 配置音箱客户端：`/data/gemini/client.conf`
登录音箱或直接编辑推送上去的 `/data/gemini/client.conf`：
```ini
# ==============================================================================
# 小米 AI 音箱 (S12A) -> Gemini Live 客户端配置文件 (/data/gemini/client.conf)
# ==============================================================================
#
# 【快捷操作指引】(修改本文件后，在音箱终端执行相应命令即可):
#   - 重启生效:     /data/gemini/service.sh restart
#   - 查看运行状态: /data/gemini/service.sh status
#   - 停止服务:     /data/gemini/service.sh stop
#   - 启动服务:     /data/gemini/service.sh start
#   - 实时日志查看: tail -f /tmp/bridge.log
#
# ==============================================================================

# 1. 云端中继网关服务器地址 (支持 IPv4 地址或公网域名):
# 示例：
# - 内网/ZeroTier: "192.168.192.213"
# - 局域网: "192.168.123.100"
# - 公网或动态域名: "gemini.yourdomain.com" 或 "123.45.67.89"
SERVER_HOST="192.168.192.213"

# 2. 云端中继网关服务器端口:
SERVER_PORT=9876

# 3. 语音唤醒接管触发词列表 (多个词用英文逗号分隔):
TRIGGER_KEYWORDS="启动双子座,开启双子座,召唤双子座"
```

#### 4. 赋予执行权限、开启开机自启并启动服务
在音箱上运行：
```bash
chmod +x /data/gemini/bridge /data/gemini/service.sh

# 开启开机自启（即使音箱断电重启，亦会自动恢复运行 Gemini 桥接与 SSH）
/data/gemini/service.sh enable-autostart

# 启动服务
/data/gemini/service.sh start

# 检查音箱运行状态
/data/gemini/service.sh status
```

输出如下内容即表示音箱客户端已成功就绪并开启自启：
```text
Gemini Bridge is RUNNING (PID: 2987).
Boot Autostart: ENABLED (starts automatically on device reboot)
--- Recent Bridge Logs ---
[Bridge] Active trigger keywords (3 configured):
  - 启动双子座
  - 开启双子座
  - 召唤双子座
[Bridge] Monitoring /var/log/messages for trigger phrases...
```

---

## 🚀 日常使用操作指南

### 1. 唤醒大模型
对音箱自然呼唤：
> **“小爱同学”** ➔ 听到应答后说 ➔ **“启动双子座”**（或“开启双子座”、“召唤双子座”）

音箱顶部灯环将切换为**暖金橙色光环**，随即听到 Gemini 亲切温和的问候语，即代表已进入全双工大模型会话状态。

### 2. 连续自然对话
- **自由畅聊**：您可以像与真人交谈一样自然说话，无需重复喊小爱唤醒词；
- **随时插话打断**：在 Gemini 正在发音回答时，只要您张口说话，Gemini 会立刻闭嘴聆听；
- **外语口语对练**：您可以对它说“我们用英语聊聊天吧”或直接说外语，Gemini 会流利地使用外语陪练，并在需要时用中文提供发音与语法指导。

### 3. 退出大模型
- **主动告别退出**：
  直接对它说：**“结束对话”**。Gemini 会礼貌告别，播完告别语后指示灯熄灭，无缝恢复小爱原厂待机。（默认采用明确的“结束对话”作为退出词，彻底避免日常闲聊或外语练习中谈及“再见”时被误触发退出）。
- **超时自动退出**：
  如果连续 **10 秒** 无人继续说话，系统会自动判定会话结束并静默退出，恢复小爱待机。

---

## ⚙️ 配置文件快速索引

| 调整目标 | 修改文件位置 | 修改项目 | 生效方式 |
| :--- | :--- | :--- | :--- |
| **服务器地址变动 / 换公网或域名** | 音箱端 `/data/gemini/client.conf` | `SERVER_HOST="x.x.x.x 或 域名"` | 音箱端执行 `/data/gemini/service.sh restart` |
| **修改音箱唤醒接入词** | 音箱端 `/data/gemini/client.conf` | `TRIGGER_KEYWORDS="词1,词2"` | 音箱端执行 `/data/gemini/service.sh restart` |
| **切换 Gemini 模型 / 换发音音色** | 云端 VPS `gateway/config.yaml` | `model: "..."` / `voice: "..."` | VPS 执行 `systemctl restart gemini-live-relay.service` |
| **增删退场告别词** | 云端 VPS `gateway/config.yaml` | `exit_keywords: [...]` | VPS 执行 `systemctl restart gemini-live-relay.service` |
| **调整打断灵敏度** | 云端 VPS `gateway/config.yaml` | `barge_in_rms_threshold: 1800` | VPS 执行 `systemctl restart gemini-live-relay.service` |
| **修改人设 / 外语对练提示词** | 云端 VPS `gateway/config.yaml` | `system_instruction: "..."` | VPS 执行 `systemctl restart gemini-live-relay.service` |

---

## 🛠️ 常用运维管理命令

### 云端 VPS 网关管理：
```bash
# 查看网关运行状态
systemctl status gemini-live-relay.service

# 查看实时运行日志（包含用户转写、Gemini 回复文本、音频帧等）
journalctl -u gemini-live-relay.service -f

# 重启网关服务
systemctl restart gemini-live-relay.service
```

### 音箱端管理：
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
```

---

## ❓ 常见问题排查 (FAQ)

### Q1: 说了“启动双子座”，小爱回答了默认语音，没有连上 Gemini？
- **排查步骤**：
  1. 检查音箱与 VPS 网络是否连通（在音箱上 `ping` 您的 VPS 地址）；
  2. 执行 `/data/gemini/service.sh status` 查看音箱端桥接程序是否在运行，查看是否有识别到 ASR 关键词；
  3. 检查 VPS 端 `systemctl status gemini-live-relay.service` 是否正常；
  4. 查看 VPS 日志 `journalctl -u gemini-live-relay.service -n 30` 确认是否有 Google API 报错。

### Q2: 扬声器音量太小或太大，如何调整？
- 音箱音量由系统底层 ALSA 混音器统一控制。在待机时，直接对小爱说：**“小爱同学，音量调到百分之四十”** 或 **“声音小一点”**，调整的音量对小爱和 Gemini 均永久生效。
- **打断门限建议**：小音量下扬声器残余回声仅为 85~550 RMS，`gateway/config.yaml` 默认设定的 `1800` 极为完美。如果您将音箱调至超大音量（80% 以上），若发现播放时偶尔自打断，可将门限微调至 2200~2500。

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

