# 上游仓库研究报告：`leommxj/dji-agras-radar` 与 `qiaoen_python/RD2484R`

> 调研日期：2026-12-28（Asia/Shanghai）；整理：2026-12-29  
> 方法：**只读**源码、文档、网表、日志与随仓库发布的测试夹具；**未执行任何上游脚本、二进制或固件，未操作硬件**。  
> 引用约定：`R/<path>:<lines>` 指仓库 [leommxj/dji-agras-radar](https://github.com/leommxj/dji-agras-radar)（本地克隆 `research/upstream/dji-agras-radar`）；`Q/<path>:<lines>` 指仓库 [qiaoen_python/RD2484R](https://gitcode.com/qiaoen_python/RD2484R)（本地克隆 `research/upstream/RD2484R`）。行号以本文核对时的工作树为准。
>
> 相关文档：[hardware.md](hardware.md) · [procurement_checklist.md](procurement_checklist.md) · [feasibility_report.md](feasibility_report.md)

## 0. 结论摘要

1. **R 是开路人，但不是可直接复用的离线软件。** 它公开了主机侧 AR1021x `ath6kl` 补丁、`radar_streamer` 内存导出器、`radar_viewer` 顶/侧面视图、`radar_min_client`（带主动门控的飞控替身）与协议逆向笔记。**仓库没有任何抓包、测试夹具或离线入口**；自述协议笔记“没有完全验证，可能且大概率存在错误”。克隆中未见 LICENSE 文件，本项目只复用其可独立验证的协议事实，不复制其代码。
2. **Q 是当前最有价值的实证与数据来源。** 它给出了 0x00F0 的 19 B 头 + N×12 B 记录格式（`blackbox_over_net_v2`）、经真实夹具验证的解码器、T40R 桥协议、顶/侧面内存流分析，以及 60 帧**真实抓包夹具**（MIT 许可、随仓库发布）。但它的多数统计（3665 帧、916,543 点等）与私有抓包不在仓库内，无法独立复算；其代码与控制路径是主动的，不能直接作为只读驱动。
3. **唯一可独立复算的真实数据是 60 帧 0x00F0 夹具。** 本项目独立解析确认：60/60 外层 DUML v2 校验通过、内层两层 sum8 通过、序号 37960–38019 连续、共 **15,418 点**、每帧 **230–281 点**；方位 59.07°–298.17°（约 121° 无数据）、俯仰 −1.0342…+0.9208 rad、斜距 1.308–62.691 m。它是“真实硬件抓包”属上游陈述，未公开的 pcap 无法再核验；但字节内容的协议自洽性与统计可被独立验证。
4. **两仓库存在关键矛盾**：0x00F0 是否分片 + CRC32（R 猜测 vs Q 实测）；`c4` 是否 SNR（Q 早期/桥 README vs Q 后期明确撤回）；1E61 帧率相差约 10 倍；顶面数据是否不依赖 CAN；驱动固件文件名/版本；连接器 A/B 行；SLCAN `-s6`/`-s8` 等。本项目对每一项给出采用口径（§5）。
5. **本项目采用**：`DUML v2 + 0x00F0` 作为唯一真实数据源；Q 的 60 帧夹具做回归；T40R 桥仅作为**只读客户端**（HEARTBEAT 保活 + 监听 `RADAR_UDP(40204)`）；UDP 40204 直接被动监听作为另一入口；仿真/RViz2/rosbag2 均可离线完成。**不采用**上游任何主动控制路径、内存读取/修改、顶/侧面 OMNI 内存流、1E61/1E62/1EFD 语义、驱动自动安装。
6. **修正口径**：`feasibility_report.md` 中两处“每帧 230–272 点”有误；夹具逐帧复核为 **230–281 点**（序号 37990、37993 为 281 点），其余计数（60 帧、15,418 点）与本文一致。主报告待同步。

## 1. 研究对象与精确获取方式

### 1.1 仓库快照

| 项 | R：`leommxj/dji-agras-radar` | Q：`qiaoen_python/RD2484R` |
|---|---|---|
| 上游地址 | <https://github.com/leommxj/dji-agras-radar> | <https://gitcode.com/qiaoen_python/RD2484R>（不是 GitHub） |
| HEAD commit | `45f38c1b5d0649c9d0f9f5d35ac556be0f49e8b8` | `97deb071503e619d7f9c81a08d4ce0da5e77aef9` |
| 提交时间/主题 | 2026-04-22 23:49:05 +08:00，`upload` | 2026-12-17 20:02:57 +08:00，`docs(can): 补充转接板 CAN_H–CAN_L 高阻读数的解读` |
| 本地克隆 | `research/upstream/dji-agras-radar` | `research/upstream/RD2484R` |
| 跟踪文件数 | 60（单一上传提交；无抓包、无测试） | 203（本地为 `--depth 1` 浅克隆、仅 HEAD，历史不可见） |
| 许可 | 克隆中**未见 LICENSE**，README 无许可声明 → 不复制代码 | **MIT**（`Q/LICENSE`）；夹具按 MIT 随仓库再分发并保留声明 |
| 作者自述 | 基于自有硬件与固件；README:11 明确“没有完全验证，可能且大概率存在错误” | 基于自有硬件实测与固件反汇编；README:8 声明与 DJI 无关、仅供互操作研究 |
| 博客/日期 | <https://www.leommxj.com/2026/04/20/dji-t40-RD2484R-radar-reverse-engineering/>（2026-04-20；Q 本地副本 `Q/reference/blog_leommxj.txt`） | 无单篇博客，文档与实测日志在仓库内 |

### 1.2 可复现的获取命令（本项目未重新克隆）

```bash
# R
git clone https://github.com/leommxj/dji-agras-radar.git research/upstream/dji-agras-radar
git -C research/upstream/dji-agras-radar checkout 45f38c1b5d0649c9d0f9f5d35ac556be0f49e8b8

# Q
git clone https://gitcode.com/qiaoen_python/RD2484R.git research/upstream/RD2484R
git -C research/upstream/RD2484R checkout 97deb071503e619d7f9c81a08d4ce0da5e77aef9
```

> 说明：上述命令是从上游 URL 重建同样快照的方式；本项目工作区内的克隆于调研期间取得并固定到以上 commit。Q 的原始抓包不在任何公开分支内，见 §7。

### 1.3 证据等级

- **[A] 直接来自仓库**：源码、二进制夹具、网表、照片、原始日志（本项目可读/可算）。
- **[B] 上游报告的作者实测**：文档给出数值与结论，但原始抓包/日志未公开，无法复算。
- **[C] 上游推断/静态分析**：来自固件反汇编、内存快照或第三方拆解，非独立验证。
- **[D] 未知或自相矛盾**。

对应当前项目状态：夹具离线复核 = **LOCAL-VERIFIED / TESTED（数据级）**；协议格式与代码阅读 = **RESEARCHED**；上游实测但未复现 = **UPSTREAM-REPORTED（UNVERIFIED）**；硬件在线 = **BLOCKED / UNVERIFIED**。

## 2. R 仓库：`leommxj/dji-agras-radar`

### 2.1 内容清单

| 路径 | 作用 | 备注 |
|---|---|---|
| `R/ar1021x_driver/` | 主机侧 `ath6kl` 补丁驱动（相对 v6.17 的 6 处修改，跨 5 个文件） | R README 称测试环境 Ubuntu 24.04、内核 `6.17.0-20-generic`；`Makefile` 的 `make load` 含 `rmmod`，Q 明确警告不可用 |
| `R/setup/` | `start_ap.sh`、`hostapd.conf`、`start_can.sh` | 硬编码网卡名、`airmon-ng check kill`；`ap_max_inactivity=5`（Q 后来要求 600） |
| `R/radar_client/radar_streamer.c` + 预编译 `radar_streamer`（45,480 B，ARM 32-bit） | 在雷达上层板读 `/proc/PID/mem`，经 UDP 9876/9877 导出顶/侧面缓冲 | 本项目**不运行** |
| `R/radar_client/radar_viewer.py` | top/side 双面板可视化（matplotlib）；`--deploy` 经 SSH 上传并启动 streamer | 只实时，不支持离线文件；依赖 live UDP |
| `R/radar_client/radar_min_client.py`（3,029 行） | “飞控替身”：周期发 V1 控制包、桥接 CAN、解 1E61/1E62/1EFD、抓包；可选 `--sim-esc`/`--replay-esc` | **默认会发送控制报文**；无离线文件解码入口 |
| `R/radar_client/duml_can_tool.py`（1,292 行） | SocketCAN/DUML v1 命令行 + TUI；电机转速/启停/使能、原始 CAN/DUML 等 | `monitor`/`shell` 默认自动回复 activation/echo/heartbeat；`motor-speed` 无上限钳制 |
| `R/radar_client/radar_mem_poke.c` + 预编译 `radar_mem_poke`（57,152 B）与 `.py` | `ptrace(PTRACE_POKEDATA)` 改 `app.elf` 内存；封装部署到雷达 | 研究工具，**绝不用于本项目** |
| `R/radar_client/radar_link_protocols.md`、`DUML_V1_Protocol.md`、`re_notes.md`、`CLAUDE.md` | 协议、DUML、静态逆向与工作笔记 | 自述未完全验证；含与代码不一致处 |
| `R/radar_client/requirements.txt` | numpy、paramiko、prompt_toolkit、python-can、matplotlib | 无测试依赖清单 |

**不存在的东西**：没有 pcap、JSONL、二进制帧样本、单元测试、离线解码 CLI、`tools/verify_decoder.py`（Q 的 `RadarDecoder.kt:7` 提到它，但两边仓库都没有）。`cap1` 仅指作者 2026-04-17 的私有抓包。

### 2.2 主机侧 AR1021x 驱动要点

- 目标：`0cf3:1022`（AR6004 hw3.0，ath6kl FullMAC），让主机侧 AR1021x 以 AP 模式起 `radar_wifi`（5 GHz ch48、开放、802.11a legacy、无 HT）；雷达自身 AR1021x 作为 STA 关联。
- R README 列出的修改：`usb.c` 加 USB ID；`wmi.h` 修正 AP 模式 `wmi_connect_event` 的 `phymode`/`aid` 顺序；`core.h` + `init.c` 增加 `ATH6KL_HW_SINGLE_PIPE_SCHED`、`ATH6KL_HW_USB_FLOWCTRL` 并禁用 HTC credit flow control；`init.c` USB 断开路径去掉 `wiphy_lock`；`cfg80211.c` 改用 `unregister_netdevice`。细节见 `R/ar1021x_driver/README.md:29-113`、`ath6kl/usb.c:1225-1228`、`ath6kl/wmi.h:1529-1536`、`ath6kl/init.c:167-190,331-332`、`ath6kl/cfg80211.c:3657-3670`。
- 驱动源码要求固件路径 `/lib/firmware/ath6k/AR6004/hw3.0/` 下 `fw.ram.bin` + `bdata.bin`（`R/ath6kl/core.h:239-247`）；**仓库不含固件二进制**。Q 文档却写 `bdata.bin` + `fw-5.bin`（§5）。
- 本项目不包含该驱动或任何固件；`docs/hardware.md` 将其列为上游参考实现。

### 2.3 获取路径与线协议（R 视角）

**端口角色：**

| 路径 | 方向/角色 | 线协议 |
|---|---|---|
| UDP 50007 | 雷达 `192.168.8.2:50007`，V1 控制/结果面；R 文档称对端从入站包学习；客户端绑 `192.168.8.1:50007` 并向雷达发送 | DUML v1（`radar_link_protocols.md:10-18,112-131`；`radar_min_client.py:1866-1871,2190`） |
| UDP 40204 | 雷达→主机 V2 数据面；客户端只收 | DUML v2（`radar_link_protocols.md:14-20,24-35`；`radar_min_client.py:195,2736-2762`） |
| CAN | SocketCAN，1 Mbps，8 字节切片；主机发 `0x0A2`，ESC 发 `0x0A3` | DUML v1 over CAN（`setup/start_can.sh:1-4`、`duml_can_tool.py:18-32,85-89`） |
| UDP 9876/9877 | 作者自制的 `radar_streamer` 内存导出（顶/侧）→ viewer | 私有帧，见 §2.5 |

**DUML v1 帧（UDP 50007 与 CAN）：** 总长 13–1023 B；`0x55`、`total_len` 低 8 位、`(len>>8&0x03)|0x04`、CRC8、sender、receiver、`seq u16 LE`、flags、cmd_set、cmd_id、payload、CRC16 LE。CRC8：init `0x77`、反射 poly `0x8C`（查表等价 poly `0x5E`）；CRC16：init `0x3692`、反射 poly `0x8408`（等价 `0x1189`）。flag 位的文档描述与代码不一致（代码把 bit7 当响应/ACK）。来源：`R/radar_client/DUML_V1_Protocol.md:9-86`、`duml_gen.py:8-90,142-210`、`radar_min_client.py:86-107,259-298`。

**DUML v2 帧（UDP 40204）：** `+0 0x55`，`+1 (b&0x3F)==0x18`，`+2 (b&0xFC)==0x08`，`+3..4 total_len u16 LE`，`+7..10 seq u32 LE`，`+12..13 sender`，`+18..19 receiver`，`+23` 头 CRC8，`+24..25` msg_id（Big-endian），`+27..` payload，`-2..-1` CRC16 LE。`radar_min_client.py:301-325`、`radar_link_protocols.md:37-62`。文档/代码用 `0xF000` 或 `0x00F0` 指同一黑盒消息（线上 `msg_id` 为 `0x00F0`）；R 的客户端**不解析**它，只记录 `payload_len` 与末尾 u32 提示保存原始 chunk（`radar_min_client.py:743-747,2758-2760`）。

**CAN 切片：** 虚拟 link id `0x520518A2` → `bus=0, dev_tx=0x0A3, dev_rx=0x0A2`；DUML 帧字节按序切成至多 8 B/帧发送；接收端拼接后交给 `DumlStreamParser`（`duml_can_tool.py:25,85-89,242-276,279-311`、`DUML_V1_Protocol.md:350-387`）。

**R 客户端默认行为（重要安全事实）：**

- `RadarClient` 启动后按 20 Hz 发 `0x1E21 flight_pos`（66 B；前 3 s 用 `flight_mode=1`，之后 `2`，以推动 power-mode FSM 1→2）、2 Hz 发 `0x1E25 flight_debug`、10 Hz 发 `0x1E27 time_sync`（`radar_min_client.py:190-256,333-377,2122-2162,2222-2259`）。
- `--send-motor-start` 发 `0x1E22 flight_ctrl`（7 B，payload `[sub_id,0,0,1,0,0,0]`）；`--can-bridge` 把雷达经 50007 下发、`cmd_set=0x1E` 且 cmd_id 属于电机集合的报文切 8 B 转发到 CAN `0x0A2`，并把 CAN `0x0A3` 重组回传 UDP 50007（`radar_min_client.py:40-41,62-72,203-210,2279-2281,2458-2481,2539-2578`）。
- 退出（Ctrl-C/SIGTERM）尽力发 `0x1E22` 停 + CAN `0x1E80` 速度 0；SIGKILL/断线不保证。`--sim-esc` 只伪造 ESC 遥测/ACK，可推进应用状态，但**不能产生感知数据**（编码器是进入 FPGA 的物理线）；`--replay-esc` 仍需真实雷达在线（`radar_min_client.py:140-174,1911-1950,2408-2456,2485-2530`；`CLAUDE.md:80-88`）。
- 结论：R 的采集链路**不是只读**。本项目不采用其主循环，只参考线格式。

### 2.4 消息语义（R 的研究结论）

**`0x1E61 perception_v2`（UDP 40204）**

- 负载 = 69 B 头 + N×16 B 记录，`N=(len-69)/16`；代码只读 `payload[65]` 为 subtype（u8；文档写 u16），不解读其余头、无时间戳；`id/metric` 语义不明。
- 记录 `struct <HfffH>`：`id u16`、`x f32`（机体前向，m）、`y f32`（右，m）、`z f32`（上，m）、`metric u16`（原始强度，不缩放）。
- subtype：0 `ground_points`、1 `wire_candidates`、2 `pcla_obstacle_candidates`。R 文档/工作笔记称三者均来自侧面旋转 12×6 阵列（`radar_link_protocols.md:64-101`；`CLAUDE.md:175-209`）；这是作者对其私有 `cap1` 的观察，**不是线格式可证明的语义**。
- R 的 `cap1` 统计（241 s，未公开原始数据）：689 帧 1E61，subtype 0/1/2 = 385/41/263 帧；平均 1.6/0.17/1.1 Hz（总计约 2.86 帧/s）；作者称 wire `id` 是复用槽位、pcla `id` 1..22 是方位扇区号而非类别。见 `CLAUDE.md:175-209,310-312`。

**`0x1E62`/`0x1E32 avoidance_result`（V1 → 飞控，116 B）**

- R 文档与解码器：`[0] type`、`[1] version`、`[2..3] flags`、`[4..5] btm_avoid_dis_cm`、`[6..7] up_avoid_dis_cm`、`[8..103]` 16×6 B 扇区、`[104..115]` 尾部（滚动计数、`height_kalman_cm`、`height_filtered_cm`、`height_conf`）。作者称每 6 次 fusion 回调（约 60 s）发一次，未在线验证。
- 风险：扇区距离解码（`radar_min_client.py:809-826`）与其自述布局不一致，疑似有 bug；尾部 `height_confidence` 是该路径唯一明确的“置信度”，且仅针对高度。本项目不采用（`radar_link_protocols.md:241-278`；`radar_min_client.py:750-862`）。

**`0x1EFD data_transfer_reply` / `0x1EFC request`：** 请求 `0x1EFC` 7 B；回复普通包 781 B 载荷（`frame_index`、`pkg_index`、`block_shift`、`chirp_count`、`col_count`、`row_count`、`data_valid_num`、`pkg_num`、数据），末包 21 B 含 `frame_crc32`（代码不校验）。RTI 图把重组数据当 ≤256 个 u32 做 `20*log10`，物理轴未证实。研究性接口，本项目不采用（`radar_link_protocols.md:325-377`；`radar_min_client.py:472-614,2644-2734`）。

**电机/ESC 消息（通过 50007 与 CAN）：** `0x1E09` 使能、`0x1E0A` 禁能、`0x1E80` 转速（u16 LE rpm）、`0x1E82` 停转、`0x1E83 hms_switch`、`0x1E81` 位置、`0x1E0F` bottom_pack（44 B）、`0x1E0B` IMU（26 B）等（`CLAUDE.md:213-242`、`DUML_V1_Protocol.md:237-268`）。字段命名多为静态推断，1E0F 的不同实现字段解释甚至互相冲突。

**0x00F0：** R 仅有猜测性描述：`blackbox_over_net_v2` 分片、末片附 `frame_crc32`、每片最多约 5000 点 × 12 B（`radar_link_protocols.md:103-108`，且自评 medium/open，433-450 行）；代码只保存原始 payload。Q 后期实测推翻该假设（§5）。

### 2.5 `radar_streamer` 与 `radar_viewer`（R 的内存路径）

- `R/radar_client/radar_streamer.c`：在雷达上层板运行，打开 `/proc/<pid>/mem`（只读、按页 `lseek`），读三块运行时缓冲后发 UDP；默认 `top` 端口 9876、`side` 9877、间隔 20000 µs；任意客户端先发一个 UDP 包完成“注册”，之后只发给该客户端；无认证、无序号头（top）、无锁/无快照一致性；≥50 次连续读错误后退出（`radar_streamer.c:8-19,137-152,208-328`）。
- **TOP 8908 B**：`0..8191` 为 `32×64 f32 LE` 热力图（行=距离 0.73 m/bin → 0–22.63 m；列=多普勒推导的横向 0.2296 m/bin、列 32 为零 → ±7.35 m；有效窗行 1–31、列 12–52）；`8192..8739` 为 548 B `fixed_height` 快照；`8740..8907` 为 168 B 峰值表。查看器（`radar_viewer.py:289-343`）把快照解为 `distance f32@0`（valid@544、present@545、lateral_a@256、lateral_b@384），把峰值解为 `valid@160/count@161/avg_power@164` 及最多 8 条 20 B 记录（`range_bin u16@0, angle_bin u16@2, strength f32@4, threshold f32@8, range_m f32@12, lateral_m f32@16`）。Q 后来的解码与此不一致（§4.3），且 R 内部对 `+0x64` 等字段说法也不完全一致。
- **SIDE 60632 B**：32 B 头（`OMNI`、version 2、n_export、export_busy、16 B 旋转状态、u16 point_count、u16 frame_token、cfar_error、pad）+ 360×160 B 扇区（各扇区从 `0x0C140DD8+i*2515` 读） + 250×12 B `body_xyz`。查看器 `SideFrame`/`compute_body_xyz`（`radar_viewer.py:348-483`）**忽略固件 body_xyz 尾**，从扇区重算：`az = -radians(slot_idx) + offset`（默认 180°）、`el = f32(table_lookup XOR 0x80000000)`（非有限或 |el|>π 时**钳到 0**，作者承认是猜测）、`x=cos(el)·r·cos(az)` 等；滤波：默认滑窗 16 帧、命中 ≥6、容差 10°×1.0 m、EMA α=0.3（`PersistenceFilter`，`radar_viewer.py:487-594`）。
- **已识别缺陷**：`--show-sectors` 的原始扇区叠加用 `+slot+offset`，而重算点用 `-slot+offset`，两者未对齐（`radar_viewer.py:956-967` 与 `424-435` 对照）；R 文档称 body_xyz 被截断/偏置，所以查看器不用它，但 streamer 仍发送。
- `radar_viewer.py` 无文件输入；`--dump` 仍读实时 UDP；`main()` 只在 `--help` 时无硬件。`--deploy` 通过 SSH `root@192.168.8.2:107`（默认密码 `root`）上传并 `kill` 旧 streamer 后启动（`radar_viewer.py:103-226,1090-1223`）。

### 2.6 R 的测试/抓包现状

- **无**单元测试、pytest、抓包、样本数据；预编译 ELF 为已提交工件，但 `radar_streamer` 二进制与本地 `.c` 是否逐字节对应未验证。
- `cap1`、689 帧、900 rpm、RTI 等均为文档中作者报告，原始数据缺失。
- 只有 `radar_min_client.py --sim-esc` 是合成模式，且需真实雷达在线、不能产生感知数据；不是离线模拟器。

## 3. Q 仓库：`qiaoen_python/RD2484R`

### 3.1 内容清单与定位

Q 在 R 的驱动/streamer 思路上继续，重心转向 **Raspberry Pi / 独立桥接板（XCZU3EG、FZ3B）+ Android/PC 点云查看**，并做了大量固件反汇编与走廊实测。主要目录：

| 路径 | 内容 | 本项目采用情况 |
|---|---|---|
| `Q/README.md`、`docs/`（`REVERSE.md`、`DEPLOY.md`、`CAN.md`、`TROUBLESHOOT.md`、`IMPROVEMENTS.md`、`OPS.md`、`TOP_RADAR_GUIDE.md`） | 拓扑、实测、驱动/AP/电源/上位机运维、CAN、故障与改进 | 作为硬件与软件风险的**研究依据**，不直接执行其中命令 |
| `Q/board/radar_streamer.c` + `.bin` | 统一 top/side 内存 streamer（地址绑定该固件） | 不使用（不部署、不读内存） |
| `Q/pi/`（config、systemd、watchdog、webdemo、usb-guard 等） | Pi 侧 AP/看门狗/顶面 webdemo 与诊断 | 不采用（仅研究风险） |
| `Q/bridge/host/t40_cloud_view.py` | PySide6+pyqtgraph 实时点云 PPI，多数据源（tcp/udp/pcap/demo），含解码/投影/转速反推 | **复用其线格式结果**（已自行实现）；不复制代码/不做 GUI |
| `Q/bridge/host/duml_v2.py`、`radar_min.py`、`t40_gui.py` | V2 解包、门控 + CAN 桥、控制台 | 仅作协议参考；`radar_min.py` 的主动发送**不采用** |
| `Q/bridge/bridge/t40_bridge.py` + `Q/bridge/protocol/PROTOCOL.md` | T40R 桥实现与协议（v1.0，2026-11-02） | 协议与只读客户端语义采用；桥代码不复制、不运行 |
| `Q/bridge/android/` | Kotlin 解码器、PPI、T40Client、预编译 APK（710,141 B）与 JUnit 测试/夹具 | 夹具（MIT）被本项目采用；Android 应用不采用 |
| `Q/bridge/skills/t40-radar-reverse/SKILL.md` 与 `references/` 下 4 份 2026-11-10 专题笔记 | 0x00F0 逆向方法、3665 帧/180 s 统计、字段来源 | 作为上游实测报告引用（原始抓包缺失） |
| `Q/tools/analysis/`、`tools/diagnostics/`、`tools/serial/` | 探针/分析/诊断/串口救砖脚本 | 不使用、不运行 |
| `Q/hardware/Netlist_PCB1_2026-12-15.net`、`Q/reference/` | 转接板网表、照片、博客副本、USB/IRQ 原始日志、FCC README | 作为硬件冲突/日志证据引用（网表在硬件文档中讨论） |

### 3.2 硬件与系统（Q 的报告）

- 上层 Digital：Zynq XC7Z020（BusyBox 1.22）+ `app.elf`；IP `192.168.8.2`，SSH TCP 107；顶面固定 4×4（SG24TR12）、侧面旋转 12×6（A1024/TW7112）；靠线圈从下层取电，Wi-Fi STA（`Q/README.md:22-59`、`docs/REVERSE.md:21-43`）。
- 下层 ESC：GD32F305RCT7 + MP6536 + AR1021x USB Wi-Fi（`0cf3:1022`，AR6004 hw3.0，Q 记录固件 `3.5.0.349-1 api 5`）+ CAN 收发器；非标 Type-C 暴露 15 V、GND、USB D+/D−、CAN、RS485（`Q/README.md:36-41`、`docs/REVERSE.md:26-33`）。主机用另一颗 AR1021x 起 `radar_wifi` AP（5 GHz ch48=5240 MHz、802.11a legacy 20 MHz、开放、`ap_max_inactivity=600`）；主机 `192.168.8.1`，雷达 `192.168.8.2`。仓库同时给出主机=Pi 3B/5 与主机=独立 XCZU3EG/FZ3B 桥板两种部署（后者通过第二块 MT7612U 起 `t40_link` 2.4 GHz AP 给 PC/手机，默认 `192.168.9.1`；`Q/bridge/README.md:1-18,42-58,221-231`）。
- 供电：15 V 轨与电机驱动共用；上游报告台架长线 ±20 V 尖峰，USB 周期性 `-110` 断连在输入端并联 2×470 µF/50 V 后消失（2600 s+ 零断连）；SMBJ16A TVS；载板仅约 32 µF、PTC 1.5 A（仍在网表）；博客/上游建议重打板前把 2×470 µF 纳入并考虑保险丝 2 A（`docs/TROUBLESHOOT.md:56-83`、`docs/OPS.md:163-178`、`docs/IMPROVEMENTS.md:251-255`）。
- 电机：博客报告上电默认 60 rpm、0 停、GD32 固件参数上限 1800 rpm、台架 1800 rpm 飞车险情；Q 桥 `start_all.sh` 默认目标 1200 rpm（`Q/reference/blog_leommxj.txt:1021-1028`；`Q/bridge/README.md:221-231`）。
- 审计记录：Q 的固定链为 AP + `radar_min.py`（flight_pos + CAN 桥）+ `t40_bridge.py`；不修改雷达固件，但会写 `flight_pos`、转发电机命令、可选调速。上层 `/etc` 在 initramfs 重启即失；不要 kill 板端网络进程；不要 `rmmod ath6kl_usb`（`docs/IMPROVEMENTS.md:272-324`、`docs/DEPLOY.md:154-157`、`docs/REVERSE.md:249`）。

### 3.3 四条易混的“数据路径”

Q 明确区分（`SKILL.md`、`docs/REVERSE.md`、`board/radar_streamer.c`）：

| 路径 | 取得方式 | 内容/格式 | 证据强度 | 本项目 |
|---|---|---|---|---|
| **A. UDP 40204 → `0x00F0`** | 雷达经 Wi-Fi 主动发出（需门控，§3.6） | DUML v2；19 B 头 + N×12 B 点记录；一帧≈一圈 | 固件反汇编 + 3665 帧报告 + 60 帧公开夹具；**最强** | **采用（真实数据源）** |
| B. UDP 40204 → `0x1E61` | 同上 | 65 B 未解头 + subtype + N×16 B（id, x,y,z 米, metric） | 记录布局有抓包/代码；头部、`metric`、subtype 语义为作者断言；无公开样本 | 仅记录、不解码 |
| C. `radar_streamer top` → UDP 9876 | 在雷达上运行 ARM binary（root SSH）读 `/proc/PID/mem` | 固定 8908 B：32×64 f32 热力图 + 548 B 快照 + 168 B 峰值 | 上游报告 + 代码；顶部字段多处未定/矛盾；无公开帧样本 | 不采用 |
| D. `radar_streamer side` → UDP 9877 | 同上 | 固定 60632 B：32 B 头 + 360×160 B 扇区 + 250×12 B body_xyz | **仅 C 注释；无解码器/测试/抓包；两处脚本与注释冲突** | 不采用 |
| （控制/桥） | UDP 50007、CAN、TCP 46000 | `flight_pos`/电机命令/遥测；T40R 转发 | 代码 + 部分抓包报告；CAN 原始未公开 | 仅 T40R 只读客户端 |

### 3.4 `0x00F0`：容器、记录与含义

**外层 DUML v2**：与 §2.3 相同，解析见 `Q/bridge/host/duml_v2.py:6-24,69-107`；`0x00F0` 的 V2 外层 `msg_id` 在字节 24–25 为大端。外层有头 CRC8（字节 23）与尾 CRC16 LE（最后 2 字节）。`mask`/`sender`/`receiver` 在 0x00F0 上的语义未定，按位置解析即可。

**内层 0x00F0 帧**（代码 `t40_cloud_view.py:146-167`、`RadarDecoder.kt:43-78`；公开夹具核对）：

| 内层偏移 | 长度 | 字段 | 说明/置信度 |
|---|---:|---|---|
| 0–2 | 3 | magic `03 10 07` | [A] 夹具 60/60；就在 V2 头后（夹具内层相对负载偏移 27） |
| 3–4 | 2 | frame `seq` u16 LE | [A] 夹具 37960–38019 连续；上游称 2765/2765、3665/3665 连续 [B] |
| 5–8 | 4 | timestamp A u32 LE，µs | [A/B] 雷达本地 1 MHz 计数器；与 B 恒差约 2.93 s；绝对纪元未知 |
| 9–12 | 4 | timestamp B u32 LE，µs | [A/B] 另一计数器；其低 16 位是 c5 的基准 |
| 13–14 | 2 | `record_bytes = N×12` u16 LE | [A] 唯一长度真值；夹具 = 19+N×12+2(外层尾) 的 12 的倍数关系 |
| 15 | 1 | batch/ring 字段 | 常态 `0x01`；名称未定（“ring head/批数/批索引”多种叫法） [D] |
| 16 | 1 | batch 字段 | 常态 `0x01`；上游称 `ceil(points/5000)` [B] |
| 17 | 1 | `sum8(record area) & 0xFF` | [A] 夹具与 3665 帧均通过 |
| 18 | 1 | `sum8(body[1:18]) & 0xFF` | [A] 头字节 1..17 之和 |
| 19… | N×12 | 记录区 | 每记录 6×u16 LE；末 2 B 为外层 CRC16（不属于记录区） |

> `SKILL.md:31-48` 的容器表在前 3 个偏移上的字面描述与代码/夹具不一致；以 `decode_00f0` 实现与夹具为准：内层偏移 0–2 是 `03 10 07`，seq 在 +3，`nbytes` 在 +13。R 所猜测的“分片 + 尾 `frame_crc32`”与 Q 实测不符；**本项目不实现分片/CRC32**。

**记录字段（每记录 12 B = 6×u16 LE）**，固件写入函数 `0x4CBF8`，反汇编公式见 `SKILL.md:76-99`；源数组在雷达进程内存（仅该固件）：索引表 `0x0C451A30`、A（角/角/距）`0x0C456850`、B（幅度类）`0x0C473D10`、C（µs）`0x0C4911D0`、计数 `0x0C451A2C`、body `0x0C442F90+0x28`。

| 字段 | 存储语义/解码 | 单位与量化 | 本项目结论与未决 |
|---|---|---|---|
| `c0` | 方位角；`az = c0/1000` rad | mrad；约 268 格/圈，步长 23.4438 mrad；夹具仅 178 个不同值 | 采用。夹具 1.031–5.204 rad = 59.07°–298.17°；无数据约 121°，对称于 `az=0`；原因未知；跨 0 未在数据中出现 |
| `c1` | 俯仰角，存 `(el + 2π)`；`el = c1/1000 − 6.28319` rad | mrad；量化为 `sin(el)=k/64`（64 元 DBF 格）；夹具 107 个不同值 | 采用。夹具 −1.0342…+0.9208 rad；以水平面为 0、向上为正（与上游显示与公式一致） |
| `c2` | 斜距（slant range）；`r = c2/1000` m | mm；u16 在 65.536 m 回绕；有效步进约 39.70 mm（上游推断与带宽推导见下） | 采用为斜距；`>65.535 m` 回绕无法从 u16 消歧；夹具 1.308–62.691 m |
| `c3` | 幅度类原始量（固件源 float ÷100 截断取整） | 原始 u16；“0.01”仅相对内部 float；物理单位/名称未知 | 作为未标定 `intensity` 原值；**不是置信度**；夹具 28–6978（中位 106） |
| `c4` | 次级幅度类原始量（另一 float ÷100） | 同 c3 | 作为未标定 `secondary_metric`；**不得称为 SNR/置信度**；夹具 4–652（中位 34） |
| `c5` | 帧内探测时刻；`(C[tv] − low16(timestamp_B)) & 0xFFFF` | µs；65.536 ms 回绕；帧内单调不减、同波束共享 | 作为 `source_time_us`；对 c0 的斜率可反推转速（见下） |

**几何**：显示/计算采用 `x = r·cos(el)·cos(az)`、`y = r·cos(el)·sin(az)`、`z = r·sin(el)`（`t40_cloud_view.py:170-181`、`RadarDecoder.kt:84-98`；固件的极坐标形式等价）。`c0=0` 经走廊壁面锚定指向雷达正前方；`az` 增大方向（CW/CCW）**是显示约定而非硬件确证**：Q 默认整幅画面逆时针转 180° 且方位逆时针（`ROT_DEFAULT=180`、`CCW_DEFAULT=True`，`t40_cloud_view.py:61-67`），视图可切换。1E61 的 x/y 与 0x00F0 原始方位约差 180°（加 π 后最近邻残差 p50≈0.142 m，上游报告）。本项目采用 FLU（+x 前/+y 左/+z 上）作为**软件坐标约定**，但设备零位/手性/安装偏置仍需硬件标定（`hardware.md` §4.2 U9）。

**带宽推断冲突**：Q 由 `c2` 步进 39.70 mm 反推 `B≈3.78 GHz`，与官方 24.05–24.25 GHz（200 MHz 量级）矛盾；顶面 0.73 m/bin 又对应约 205 MHz。两者都是推断，**本项目不采用任何带宽/RF 波形结论**。

**帧率/时序（上游报告，原始抓包未公开）**：

- 一帧≈一圈；≥900 rpm 时约 1.02 帧/圈；600 rpm 时约 0.52 帧/圈（推断存在约 190 ms 的最小节拍）。905 rpm 下 180 s 抓包 2766 帧、均值 15.36 帧/s，周期约 65.09 ms，呈“3 短 + 1 长”超周期；每个 260 ms 周期约 2×1E61 + 1×0x00F0（`SKILL.md:146-151` 及 `references/` 专题笔记，未公开）。
- 转速扫描（设定/实测 rpm → 0x00F0 fps）：600/601→5.21；900/905→15.35；1200/1198→20.45；1500/1501→25.56；1800/1800→30.63。
- 3×60 s 走廊抓包报告：3665 帧、916,543 条记录、每帧 111–290 条（p50 255）、校验 3665/3665 通过；同时 7961 帧 1E61。**该统计不可在本仓库复算**；公开夹具的 60 帧（230–281 条/帧，均值 256.97）与其量级一致。
- `Q/bridge/README.md:254-277` 另有独立转速表（300–1800 rpm），只作旁证；默认转速选 1200 rpm 是上游运维选择，不是本项目建议。

**c5 反推转速公式**：`rpm = 60e6 / (slope[µs per mrad] × 6283.19)`（`t40_cloud_view.py:184-209`、`RadarDecoder.kt:104-153`、`SKILL.md:108-118`）。夹具 60 帧得 1235.52–1235.63 rpm；上游称其与 CAN `0x1E0F` 实测常差约 2.3–3%（如 1235.6 vs 1200），原因未明。因此 c5 转速仅是估计，**不宣称与 ESC 实际转速一致**。

### 3.5 `0x1E61`、`0x1E62/0x1E32`、`0x1EFD`、CAN 遥测（Q 视角）

- **1E61**：`duml_v2.py:26-36,48-56,110-124`；`PERCEPTION_HDR_LEN=69`、`SUBTYPE_OFF=65`；记录 `<HfffH>`。`x/y/z` 以米为单位、x 前向/y 右/z 上；加 π 后与 0x00F0 点云最近邻残差 p50 0.142 m（上游报告，走廊复核）；`id`、`metric`、65 B 头、66–68 B 含义未明；无时间戳；无公开样本帧。子类型名（0 ground / 1 wire / 2 pcla）是固件内部命名，且 1E61 与 0x00F0 相差约 180°，不能当语义真值直接叠到 FLU 坐标。
- **1E62/1E32**：Q 的 `tools/analysis/decode_height.py:2-9,44-82,88,109-121` 沿用同一 116 B 布局（参考客户端），脚本绑本地 UDP 50008（原因未说明）；低置信；仅 `height_confidence`（高度）不是障碍置信度。本项目不实现。
- **1EFD/1EFC** 与 **CAN 遥测**：见 R 部分；Q 的 `bridge/README.md:303-313` 与 `t40_gui.py:483-491` 用 `0x1E0F payload[29:31]` 读转速，`0x1E0B payload[14:26]` 读三个 f32。原始 CAN 日志未公开。

### 3.6 门控（Gating）：为什么“只读”不能冷启动

Q 的结论（`SKILL.md:17-29`、`bridge/host/radar_min.py:3-11,155-188`、`bridge/README.md:317-319`）：雷达上电后不会自动输出 0x00F0/1E61，必须：

1. 雷达 STA 关联到由另一颗 AR1021x 起的 `radar_wifi` AP（开放/5 GHz ch48/802.11a legacy；STA 被动扫描，不接受其他 AP）；
2. 主机向 `192.168.8.2:50007` 周期发 `0x1E21 flight_pos`（`mode=2`；`radar_min.py` 默认 50 Hz，早期 10 Hz）；
3. 在雷达 UDP 50007 与 CAN `0x0A2/0x0A3` 间双向桥接电机 DUML，使电机 FSM 前进并旋转；否则 1E61 恒为 69 B 空包、0x00F0 也不出。

R 的 `radar_min_client.py` 以自身方式做同样的事（周期发送 + `--can-bridge`）。**因此任何“严格被动”的接收端都无法让冷机开火**；本项目只读客户端只能在外部既有上游栈（或人工）完成门控后观察数据。这是软件定位与验收的关键限制，也是本项目不把“在线模式”标为已验证的原因之一。

### 3.7 顶面/侧面内存流（Q 的 `radar_streamer`）

- `Q/board/radar_streamer.c` 与 R 的 streamer 同源但内容更多（地址/布局见 `Q/board/radar_streamer.c:21-84,102-131,146-198`）；本项目均不使用。
- **TOP 8908 B**（UDP 9876）：`0..8191` 32×64 f32；`8192..8739` 548 B `fixed_height` 快照；`8740..8907` 168 B 峰值表。上游部分解码（`docs/REVERSE.md:53-55,77-101,136-161,165-198`）：
  - 行=距离 0.73 m/bin（0–22.63 m）；列=“固定高度/速度假设下的多普勒横向” 0.2296 m/bin（列 32 为零 → ±7.35 m）；有效窗行 1–31、列 12–52；**列不是真实方位角**，静止时能量塌到列 32。热力图是未定标的幅度类值（观看器色标 0–60000），不是米、不是检测置信度。
  - 548 B 快照：Q 仅称“fixed_height snapshot（16 sectors）”，无可信字段表；`layout_probe.py` 的假设自标“若为同样布局”。本项目视为不透明。
  - 168 B 峰值表：仅少数偏移被报告——`+0x48` f32 ≈ π、`+0x4C` ≈ 0.0524、`+0x64`（上游称 CFAR 峰幅度）、`+0x68`（次幅度/SNR 暂名）、`+0x6C` **顶面实测高度（m）**、`+0x70` 微小修正（未证实）。其中 `+0x6C` 最可靠：棚顶 1.54–1.58 m vs 手工 1.55 m（约 1%）；台架 1.43–2.68 m（均值 1.68）对 1.55 m。`+0x64` 与热力图最大值是否同源在 Q 文档间矛盾（`docs/REVERSE.md:92-93` 称不同源、实测 31380 vs 95981；`docs/TOP_RADAR_GUIDE.md:230` 与 `pi/webdemo/top_live.py:50` 称同源；`top_live.py:112-116` 又说指纹分别覆盖热力图与峰值）——保持两个独立量。
  - 传输与内容更新：streamer 默认每 20 ms（50 Hz）重发同一缓冲；有报告显示内容约每 2.5–7.8 s 才变化（`fixed_height_proc` IRQ 约 1.0–1.1 Hz，多数中断不产出新内容），另有“约 5.8 s”“约 12 s”观测（不同日期/配置）。这些量不能混用；本项目不采用该路径。
- **SIDE OMNI 60632 B**（UDP 9877）：32 B 头 + 360×160 B 扇区（`0x0C140DD8 + i*2515` 起 160 B）+ 250×12 B body_xyz（`0x0C3DEE00`）；帧长/偏移见 `Q/board/radar_streamer.c:27-84,111-131,155-198`。字段（扇区 active/count/mode/angle/field/timestamp/timestamp2/7×20 B 检测槽；`table_lookup XOR 0x80000000` → 俯仰弧度；body_xyz x/y/z）**只来自 C 注释**；仓库中没有解码器/抓包/测试，`tools/analysis/sample_frames.py:30-34` 与 `refresh_rate.py:47-53` 对头字段的 u16 解读还与 C 注释冲突，token 偏移（16 vs 26–27）也不一致。查看器 `t40_cloud_view.py` 用 0x00F0 而非该流。**判定：不可用、不采用。**
- 固件参数块（`0x177578` 起）与 1.6 m 门控（`flight_mode==2 && height<1.6 m → 清避障/扇区`）为静态分析/上游报告，只作背景，不进入本项目。

### 3.8 T40R 桥协议（TCP 46000，上游独立桥板）

来源：`Q/bridge/protocol/PROTOCOL.md`（v1.0，2026-11-02）、`Q/bridge/bridge/t40_bridge.py`、`Q/bridge/README.md:233-240`。

- **传输**：TCP 单连接，默认端口 46000；同一时刻只服务一个客户端，新连接踢掉旧的；两端各每秒发 HEARTBEAT，5 s 收不到即断；`type` 不认识的帧应跳过。
- **帧格式**：24 B 头：`magic "T40R"`(4)、`version=0x01`(1)、`type`(1)、`flags u16 LE`(2)、`seq u32 LE`(4)、`ts_ns u64 LE`(8，桥板 `CLOCK_MONOTONIC` ns)、`length u32 LE`(4，≤65536)；payload(N)；尾部 `CRC32/IEEE`（zlib.crc32，覆盖字节 4 至 payload 末尾）u32 LE。
- **类型**：`0x01 HELLO`（入口：proto_ver u16、fw_ver 串、name 串（如 FZ3B）、caps 位图 bit0 CAN/bit1 RADAR_UDP/bit2 CONTROL_50007）；`0x02 HEARTBEAT`（uptime_ms u32）；`0x10 CAN_FRAME`（can_id u32（bit31=EFF）、dlc u8、flags u8（bit0 RTR）、8 B data，固定 14 B）；`0x20 RADAR_UDP`（`port u16` + 原始 UDP 负载；桥→PC 的 port 是源端口，当前只有 40204；PC→桥则是目的端口）；`0x30 STATUS`（固定 40 B：uptime_ms、can_rx/tx/err、radar_pkts、radar_bytes、dropped、wifi_connected、rssi_dbm、sta_mac[6]、can_state、ap_ready、status_age u16；`status_age` 在桥采集线程卡死时增长）；`0x40 CMD`；`0x41 CMD_ACK`；`0x50 LOG`。
- **CMD op**：`0x01 SET_RPM`、`0x02 STOP`、`0x03 MOTOR_ENABLE`、`0x04 MOTOR_DISABLE`、`0x05 HMS_SWITCH`、`0x06 RAW_CAN`、`0x07 SET_STREAM`、`0x08 PING`、`0x09 RAW_DUML`。这些是**控制写**；本项目只发 HEARTBEAT，不发 CMD（即使 `PING`/`SET_STREAM` 也不发）。上游桥默认 `stream_mask = STREAM_CAN|STREAM_UDP|STREAM_STATUS`（`t40_bridge.py:179`），因此默认无需 `SET_STREAM` 即可收到 `RADAR_UDP`。
- **吞吐/缓冲报告**（上游）：CAN ~70 帧/s；RADAR_UDP ~46 包/s（~9 KB/s，突发可达 ~200 包/s）；总带宽 <100 KB/s；桥发送队列 4096 帧，满则丢最旧（CAN 不丢）；接收缓冲调至 1 MiB。上游报告延迟：队列中位 1 ms/p99 54 ms（2026-11-02 修复后），仅作参考。
- **时间戳**：`ts_ns` 是桥板本地单调时钟，不是 UTC；上位机只能换算到本机单调时基。本项目 ROS `header.stamp` 用接收时刻 `now()`，不声称跨设备 UTC 同步。
- **与本项目关系**：`hardware_bridge` 模式只实现客户端侧：连接 → 发送 HEARTBEAT 保持连接 → 解析 HELLO/HEARTBEAT/STATUS/RADAR_UDP → 提取 port 40204 的原始数据报交给与 UDP 模式相同的 DUML v2 + 0x00F0 解码器。它不会发送 `SET_STREAM`/任何 CMD；若上游桥的 stream mask 被手动改为不含 UDP，或客户端被别的连接踢掉，就收不到数据——这些是外部配置/环境问题，不是本客户端可修的。

### 3.9 可视化与工具（Q）

| 工具 | 路径 | 展示内容 | 数据源/限制 |
|---|---|---|---|
| PC 点云 PPI | `Q/bridge/host/t40_cloud_view.py`（1392 行） | 极坐标 PPI：0x00F0 点云、121° 盲区扇形、距离环、阈值、历史保留、旋转/方位方向开关、c5 反推转速、rpm 下发/电机开关、看门狗、pcap 回放、合成 demo | 源：TCP 桥（默认）、直连 UDP 40204、pcap、demo；默认不连硬件也可 `--src demo`（合成走廊，非真实数据）；默认 1200 rpm 一类的控制/演示参数只属上游 |
| Android App | `Q/bridge/android/`（`RadarDecoder.kt`、`T40Client.kt`、`PpiView.kt`、`MainActivity.kt`；预编译 `t40radar-1.0.apk`） | 原生 Kotlin PPI：量程/阈值/累计圈数/转速显示、盲区、颜色分级、演示模式；CMD 控制电机 | 连接桥 `192.168.9.1:46000` 或演示；`RadarDecoder` 仅解 0x00F0 的 az/el/r/c3/c5（**不含 c4**） |
| 控制台 | `Q/bridge/host/t40_gui.py` | 转速/CAN/链路/延迟、1E61 xyz 点云、DUML 名称 | 走 TCP 46000；偏控制/遥测 |
| 顶面 Web Demo | `Q/pi/webdemo/top_live.py` | 32×64 热力图（米制坐标轴）、argmax 标记、顶面高度、`/api/stats` JSON、MJPEG | 读 UDP 9876（需在雷达上跑 `radar_streamer top`）；`demo` 页文字曾把上视误称“下视”；更新率报告不一致 |
| 顶面脚本 | `Q/tools/analysis/top_view.py`、`top_monitor.py`、`top_longwatch.py`、`layout_probe.py`、`decode_top_fields.py` 等 | 热力图/峰值/更新周期探针 | 交互/探针脚本，无断言；只服务上游顶面路线 |
| 合成演示源 | `t40_cloud_view.py:518-561` 的 `DemoSource`；Android 演示模式 | 合成走廊（3.6 m 墙等） | **明确是合成数据**，不能当真实样本或置信度验证 |

本项目**不复用**以上可视化/GUI 代码；只采用其经过夹具核对的 0x00F0 线格式结论，并以独立 C++20 实现 + ROS 2 标准消息做 RViz2/rosbag2。

### 3.10 Q 的测试、夹具与“离线”能力

- **夹具**：`Q/bridge/android/app/src/test/resources/frames.bin`（188,136 B）与 `expected.txt`（3,929 B）；测试位于 `Q/bridge/android/app/src/test/java/com/t40/radar/RadarDecoderTest.kt`，JUnit 4 个用例：`decodesRealFramesExactlyLikePython`（60 帧逐项比对 n、sumOk、seq、az0/el0/r0、c3[0]、c5[0]、rpm，期望输出“对拍通过：60 帧 / 15418 点”）、`findsDumlMagicAtOffset`、`rejectsGarbage`、`projectionConvention`（见 §6）。
- `Q/bridge/android/tools/make_testdata.py` 从私有 pcap 抽取 60 帧并生成 `expected.txt`；`expected.txt` 是上游 Python 解码器输出，不是独立真值。**pcap 不在仓库**（`.gitignore` 排除 `*.pcap`/captures）。
- `Q/bridge/host/t40_cloud_view.py` 有 `PcapSource`（Ethernet pcap + IPv4 分片重组 + UDP dport 40204 过滤）、`DemoSource` 与 `--selftest`，但其自检需自备 pcap，且**不随仓库提供**。这是两仓库中唯一具备“离线可复现数据入口”的地方，但离线验证对象仍是 0x00F0 解码器，不是雷达。
- 无 Python pytest；`tools/analysis/*` 是探针（无断言）；无顶面/侧面 OMNI/1E61/1E62/1EFD/T40R 桥/CAN 的自动测试；`reference/data/` 的 `usb_timeline.txt`、`irq_*.txt`、`align.csv` 是真实诊断日志但**不是雷达帧**。`board/radar_streamer.bin` 与 `board/radar_streamer.c` 的对应关系未验证。

## 4. 时间戳与坐标（两仓库汇总）

### 4.1 时钟/时间戳

| 数据 | 设备时间戳 | 时钟/单位 | 备注 |
|---|---|---|---|
| 0x00F0 | 头 `+5..8` tsA、`+9..12` tsB；每条记录 `c5` | 雷达本地 1 MHz 计数器（µs）；c5 为帧内偏移、65.536 ms 回绕 | 夹具 tsA 与 tsB 恒差约 2.93 s（B−A ≈ −2.928 s）；两者绝对纪元、与 UTC 的关系未知；c5 与板载 `CLOCK_MONOTONIC` 比例上游报告 0.999992/0.999852 |
| 0x1E61 | 无 | — | 65 B 头未解，不得据此造时间戳 |
| TOP 8908 B（streamer） | 无 | — | 无帧头/序号；上游 `top_live.py` 用热力图+峰值的哈希统计内容更新 |
| SIDE OMNI 60632 B（streamer） | 扇区注释有 `timestamp`/`timestamp2` | 单位/纪元未知 | 无解码/验证 |
| T40R 桥帧 | 头 `ts_ns` | 桥板 `CLOCK_MONOTONIC` ns | 仅桥内部时基；不能当 UTC |
| 直连 UDP/CAN | 无 | — | 接收主机 `time.monotonic_ns()` / 到达时间 |

**本项目口径**：ROS `header.stamp` = 节点收到并解码该帧时的 `now()`（系统时间）；另保留 `source_seq`、`source_time_us`（c5）、`timestamp_a_us`、`timestamp_b_us` 与 `data_age_ms` 等设备相对量；**不声称** UTC 同步、雷达时钟校准或跨传感器对齐。

### 4.2 坐标与语义质量

- `0x00F0`：`az = c0/1000` rad、`el = c1/1000 − 6.28319` rad、`r = c2/1000` m；`x=r·cos(el)·cos(az)`、`y=r·cos(el)·sin(az)`、`z=r·sin(el)`。`az=0` 为雷达正前方（上游走廊锚定），但零位/手性/安装偏置未由本项目硬件标定；121° 无数据扇区对称于 `az=0`（原因未知，不宣称完整 360°）。上游默认显示旋转 180° + 方位逆时针是**显示约定**；本项目 ROS 采用 FLU、`azimuth_offset_rad` 默认 0（直接由公式计算，`az` 正则绕 +z 逆时针），是否与实机手性一致需硬件标定。
- **无类别/置信度**：0x00F0 不含 label、confidence、track ID；`c3/c4` 只是未标定的幅度类量。1E61 的 subtype 名称是固件内部命名，`metric`/`id` 语义未知，且与 0x00F0 方位差约 180°，不能直接当语义分类或置信度。
- TOP：横轴是“多普勒横向”（依赖假设），不是真实方位角；值是无量纲幅度；`+0x6C` 是顶面到反射体的高度（m），不是“离地高度”A高度；不可与侧向点云混合为一个 3D 目标云。

## 5. 两仓库对照、矛盾与采用口径

| # | 议题 | R | Q | 本项目采用/处理 |
|---|---|---|---|---|
| 1 | 0x00F0 是否分片、有无 CRC32 | 猜“分片 + 末片 frame_crc32、每片约 5000 点×12 B”，自评 medium/open；代码不解析 | 实测 19 B 头 + N×12 B 记录，单 UDP 帧完整、无内层 CRC32；两层 sum8；3665 帧校验通过（报告）；60 帧夹具公开 | **采用 Q**：19+12N；不实现分片/CRC32；可能仍受 IP 分片（网络层），抓包/回放需重组 IPv4 分片（见 `t40_cloud_view.py:448-488`） |
| 2 | 0x00F0/0xF000 命名 | 文档 `0x00F0`，代码常量 `0xF000` | 文档/代码 `0x00F0`；线上 msg_id 实测 `0x00F0` | 以线上 `msg_id=0x00F0` 为准 |
| 3 | `c4` 含义 | 未解 | `bridge/README.md:283-290` 标“信噪比 0.01”；`SKILL.md:62-74` 与走廊复核明确撤回：“幅度类，物理名未定，不要断言 SNR”；旧总结中也曾用 SNR | **c4 = 未标定次级幅度类原值（secondary_metric），绝不称 SNR/置信度** |
| 4 | 0x00F0 帧率/点量级 | 未测；仅称 0x00F0 “分片” | 905 rpm：15.36 帧/s、每帧中位约 255 条；600 rpm 减半；3665 帧统计 | 不写死速率；软件按到达速率处理；夹具 230–281 点/帧、均值 256.97；在线速率待实测 |
| 5 | 1E61 速率 | `cap1` 241 s 689 帧≈2.86 帧/s（子类 1.6/0.17/1.1 Hz） | 905 rpm 约 31.84 帧/s；随转速线性（600→1801 rpm: 21.7→61.3/s） | 相差约 10 倍。可能因固件/抓包条件/UDP 丢失/计数口径不同。**两者均不用于设计常数**；本项目首版不解析 1E61 |
| 6 | 顶面数据是否不依赖 CAN | 无明文；`CLAUDE.md:80-88` 称无 CAN 时 encoder→FPGA 断、`record[1]==0`；博客 1191 称不转就不刷新；`radar_streamer top` 本身不 gate | `docs/REVERSE.md:115-117` 称顶面与转速无关、不需要 CAN 即可完整工作 | **未独立证实，按冲突处理**：不承诺“仅 15 V+USB 就有数据”；预算/计划计入 CAN；顶面路径不在本项目范围 |
| 7 | 主机 AR1021x 驱动/固件 | 源码要 `fw.ram.bin` + `bdata.bin`；博客横幅 `fw 3.5.0.601 api 1`；`6.17.0-20-generic`；`make load` 含 `rmmod` | 文档要 `bdata.bin` + `fw-5.bin`；横幅 `fw 3.5.0.349-1 api 5`；Pi 3B 6.12 需 8 处适配，Pi 5 6.18 可编译；**永不 rmmod ath6kl_usb** | 不复制 R Makefile 的 rmmod 流程；不假设两种固件文件名/版本可互换；本项目不装驱动、不提供固件 |
| 8 | 连接器行号 | 博客/拆解图：CAN B2/B3、USB D+/D− B6/B7（插头视角） | `docs/CAN.md:36-43` 重复 B2/B3；同文 45-56 行及网表却为 `USB2-A2/A3`（CAN）、`A6/A7`（USB） | **CONFLICT**，禁用未核实引脚；见 [hardware.md](hardware.md) §4.1 |
| 9 | SLCAN 位率编码 | R `start_can.sh` 用 SocketCAN 1 Mbps，未涉 slcand | `docs/DEPLOY.md:403` 写 `-s6 = 1 Mbps`（错）；`docs/CAN.md:235-240,325` 与 `pi/can/can-up.sh:24-27` 写 `-s8 = 1 Mbps`、`-s6 = 500k` | 以 `-s8`（1 Mbps）为准；本项目完全不配置 CAN |
| 10 | TOP 字段解码 | `radar_viewer.py:289-318` 解 548 B 快照（distance@0、valid@544 等）与峰值表 20 B 记录 | `REVERSE.md:77-101` 只确认少数峰值偏移（高度 +0x6C 等）；`layout_probe.py` 对快照仅作假设；`+0x64` 与热力图 max 是否同源自相矛盾 | **不采用**任何顶面字段进软件；仅在研究记录中标注“上游各说不一” |
| 11 | SIDE OMNI 头解释 | `radar_streamer.c:65-69` 注释说 `+180°` 校正且 body_xyz 首选；`radar_viewer.py:348-483` 反而忽略 body_xyz、从扇区重算（`-slot*1°+offset`），原始叠加却用 `+slot`（镜像不一致）；table_lookup 超出范围时钳到 0（猜） | `board/radar_streamer.c:35-45` 注释 `[rotA,rotB,sectors_decoded,rotC]`、token@26-27；`tools/analysis/sample_frames.py:30-34` 与 `refresh_rate.py:50-53` 读成 `[ra,rb,rc,sdec]`、token@16-19 | **不采用该流**；解码/校验分歧未解，仅记录为未验证上游调试路径 |
| 12 | 1E62/1E32 扇区距离与 1E0F 字段 | `radar_min_client.py:809-826` 与自述布局不符（疑似 bug）；`duml_can_tool.py:501-516` 的 1E0F 字段命名与 `CLAUDE.md:225` 不同 | `decode_height.py` 沿用 R 布局；`t40_gui.py:483-491` 只用 `payload[29:31]` 转速 | 不实现 1E62/1EFD/CAN 解码；仅将上游转速字段视为“未验证参考” |
| 13 | 0x00F0 无数据扇区 | side 算法默认只有前方 ±120°（后 120° 无数据）；查看器默认镜像/旋转 | 原始 c0 实测 1031–5228（或 ..5204）mrad，121° 空档对称于 0°；原因未知 | 软件展示完整圆周 + 明确“无数据”扇区/计数，不填充、不宣称 360° 覆盖 |
| 14 | 节点/主机 | Ubuntu 24.04 x86_64（6.17）；Pi 由用户自备 | Pi 3B/5 + XCZU3EG/FZ3B 桥板 | 本项目目标 Debian 13 amd64 + ROS 2 Lyrical（离线/仿真/CI）；不把上游主机当交付前提 |

**关于 1E61 速率差异**：Q 的测量更晚、方法更明确（180 s、逐帧），但原始抓包未公开；R 的数据更早且同样缺失。不能仅凭时间先后判定谁“对”，可能对应不同固件/场景。本项目不做以帧率为前提的缓存/超时设计；只以“接收到有效帧”为数据有效依据。

## 6. 测试、抓包与离线可复现性对照

| 项目 | R | Q |
|---|---|---|
| 真实 pcap 在仓库 | 无 | 无（`.gitignore` 排除；`make_testdata.py:12-13` 明说开源包不含采集数据） |
| 真实帧样本 | 无 | `bridge/android/app/src/test/resources/frames.bin`（60 帧 0x00F0）+ `expected.txt` |
| 自动测试 | 无 | Kotlin JUnit 4 个（`RadarDecoderTest.kt:58-137`）：60 帧对拍、magic 非零偏移、拒绝垃圾、投影约定。**仅此**；无 Python 测试，无顶面/侧面 OMNI/1E61/1E62/1EFD/桥/CAN 测试 |
| 离线入口 | 无（`--dump/--udp` 仍需实时 streamer；`--replay-esc` 需真雷达） | `t40_cloud_view.py --src pcap:...`、`--src demo`、`--selftest`；但自备 pcap，且对象是 0x00F0 查看器 |
| 合成数据 | `--sim-esc` 仅伪造 ESC 遥测，不产生感知 | `DemoSource`（PC+Android）合成走廊，明确 synthetic |
| 预编译二进制 | `radar_streamer`（45,480 B）、`radar_mem_poke`（57,152 B） | `board/radar_streamer.bin`（45,480 B）、`t40radar-1.0.apk`（710,141 B）；与源码对应关系未验证 |
| 上游统计可复算性 | 无（cap1 等全缺） | 606/689/2765/3665 帧、916,543 点、速率/RPM 表均为文档报告，**不可复算**；仅 60 帧夹具可复算 |
| 本项目自动回归可行性 | 协议帧可用自造字节测试，但无真实数据 | 可用 60 帧夹具做离线回归（已采用）；仍需自建 C++/Python 测试与合成数据 |

## 7. 真实夹具来源与独立复核

### 7.1 来源、派生链与许可

1. 上游 Q 作者在其自有硬件走廊抓包，私有文件 `bridge/captures/collect_run1/06_pcap0.pcap`（不在仓库）。
2. `Q/bridge/android/tools/make_testdata.py`（2026-12 随树发布）：用 `t40_cloud_view.PcapSource._read` 读 Ethernet pcap，`_udp_40204` 做 IPv4 分片重组并过滤 UDP 目的端口 40204；对每个 UDP 负载调用 `decode_00f0`，跳过 `None` 或 0 点的帧，取前 60 帧写 `frames.bin`（重复 `[u32 LE len][payload]`）与 `expected.txt`（`n sumOk seq az0 el0 r0 c30 c50 rpm`，rpm 由 `rpm_from_c5` 计算）。见 `make_testdata.py:1-79`。
3. 上游 `RadarDecoderTest.kt:58-84` 用这 60 帧逐项比对 Kotlin 移植与 `expected.txt`；`Q/bridge/README.md` 称已通过、输出“对拍通过：60 帧 / 15418 点”。
4. 本项目将两文件原样放入 `test/data/`（重命名为 `qiaoen_real_0x00f0_frames.bin`、`qiaoen_real_0x00f0_expected.txt`），保留 MIT 许可与来源说明（`test/data/LICENSE.qiaoen_RD2484R`、`THIRD_PARTY_NOTICES.md`）。SHA-256 与上游文件逐一相同。

| 文件 | 字节数 | SHA-256 |
|---|---:|---|
| `frames.bin`（上游）/ `qiaoen_real_0x00f0_frames.bin`（本项目） | 188,136 | `b25de0c97d16fca45dded0016f32d4e036d9330a58a1de1803f211d55692081a` |
| `expected.txt`（上游）/ `qiaoen_real_0x00f0_expected.txt`（本项目） | 3,929 | `fde3251753ad870105ce467ceea97577b6aad63e0cc6b766e70b3c897a1fed85` |
| `Q/LICENSE` / 本项目 `test/data/LICENSE.qiaoen_RD2484R` | 1,084 | `737a3fae22198766defe326e2ad33a7b169df1c012b0fc62431fff52639661cf` |

**局限**：pcap 未公开，所以“来自真实硬件”只能采信上游陈述（以及 `frames.bin` 与私有 pcap 派生脚本的自洽性）；任何对原始以太网/IP 分片/时间戳的重放都无法由公众复核。字节级协议结构和统计则可独立验证。

### 7.2 本项目独立复核（只读解析，2026-12-28；不调用上游代码）

复核程序为本项目自写的独立脚本（不导入 `t40_cloud_view.py` 或 Kotlin 代码），按 DUML v2 与 0x00F0 结构逐字节解析：

| 指标 | 复核结果 |
|---|---|
| 文件/帧数 | 188,136 B；60 个长度前缀 UDP 负载，末尾无多余字节；负载长 2808–3420 B（负载合计 187,896 B） |
| 外层 DUML v2 | 60/60 `total_len == 实际长度`、头 CRC8 通过、尾 CRC16 通过；`msg_id=0x00F0`；`03 10 07` 均在负载偏移 27；内层 body 长 2781–3393 B，尾部固定多 2 B（外层 CRC16） |
| 内层校验/序号 | 60/60 `sum8(records)` 与 `sum8(header[1:18])` 通过；`seq` 37960–38019 连续；`nbytes % 12 == 0`、无额外分片字段 |
| 记录数 | 每帧 230–281 条（**281 条：seq 37990、37993 两帧**），中位 255，均值 256.97；合计 **15,418** 点 |
| 时间戳 | tsA 1,919,895,359–1,922,779,228 µs；tsB 1,916,966,827–1,919,851,228 µs；B−A = −2,929,017…−2,927,351 µs（约 −2.929…−2.927 s） |
| 方位 `c0/1000` | 1.031–5.204 rad = 59.07°–298.17°；178 个不同 c0 值；无数据区约 120.9°；最小格差 23/24/47 mrad（符合约 23.44 mrad 量化） |
| 俯仰 `c1/1000−6.28319` | −1.0342…+0.9208 rad；c1 原始 5249–7204；107 个不同值（与 64 元 `sin=k/64` 量化一致） |
| 斜距 `c2/1000` | 1.308–62.691 m；1117 个不同原始 c2 值；中位 18.874 m |
| 幅度类 `c3` / `c4` | 28–6978（中位 106）/ 4–652（中位 34）；仅原始量 |
| `c5` | 7610–39863 µs（中位 23012）；60/60 帧内非降（无回绕样本） |
| c5 斜率转速 | 逐帧线性回归：1235.52–1235.63 rpm（均值 1235.56），与 `expected.txt` 的 1235.525–1235.615 一致 |
| 首帧样本 | `seq=37960`，首记录 `(1031, 6314, 1466, 5117, 444, 7610)`；`expected.txt` 逐行首点 60/60 与复核一致 |
| 空档/边界 | 数据里没有 `c0≈0` 附近样本；无跨零/回绕测试样本；`c2` 无 >65.535 m 样本；无类别/置信度/真值 |

**结论**：`frames.bin` 是一组结构自洽、内部可交叉验证的真实格式 0x00F0 帧；`expected.txt` 与其首点字段完全一致。它们能验证“解码器是否按社区格式正确读取字节”，**不能验证**该格式在所有固件上的普适性，也不能验证物理精度、安装坐标、类别或置信度。

### 7.3 对 `feasibility_report.md` 的数值更正

- `feasibility_report.md` §0/§3.3 写“每帧约 230–272 个侧向点”“每帧 230–272 点”。按夹具逐帧复核，**最大值为 281**（序号 37990 与 37993 两帧），最小值 230；60 帧合计 15,418 点不变。建议主报告更正为 230–281。本文与 [hardware.md](hardware.md) 使用 230–281。

## 8. 本项目复用与不复用决策

### 8.1 复用（均以本项目独立实现并加测试为前提）

| 内容 | 来源/依据 | 本项目用法 |
|---|---|---|
| DUML v2 帧格式、CRC8/CRC16 算法与头/尾位置 | R 文档+Q 代码，经 60 帧真实夹具逐字节确认 | `rd2484r_core` 独立 C++20 实现与单元测试 |
| 0x00F0 内层布局、两层 sum8、字段换算 | Q 解码器 + 固件反汇编报告 + 夹具 | 解码为原始字段，再映射到 ROS 消息；保留 `c3/c4/c5/tsA/tsB/seq`；拒绝坏帧并计数 |
| 真实夹具 | Q（MIT） | `test/data/` 未修改副本 + `THIRD_PARTY_NOTICES.md`；GoogleTest/pytest 回归 |
| T40R 协议（帧格式、类型、HELLO/HEARTBEAT/RADAR_UDP/STATUS） | Q `PROTOCOL.md` 与 `t40_bridge.py` | 只读客户端：仅发 HEARTBEAT、解析并提取 port 40204 载荷；**不发 CMD** |
| UDP 40204 被动监听语义 | Q `udp://0.0.0.0:40204` 与 `PcapSource._udp_40204` | 被动 `bind` 接收；IP 分片由内核重组；不回包 |
| 时间戳/几何口径与不确定性清单 | Q 的实测与复核文档；本项目独立统计 | ROS `header.stamp=now()`；原始设备计数器单独保留；FLU 约定 + `azimuth_offset_rad`；无置信度/类别不伪造 |
| 硬件/风险/上游报告 | R/Q 文档、博客、网表、照片 | 用于 [hardware.md](hardware.md) 与 [procurement_checklist.md](procurement_checklist.md)；标注等级与冲突 |
| 仿真/RViz/rosbag2 测试思路 | 本项目自定（参考 ROS 上游） | 合成数据严格标识 `SIMULATION`，不与真实夹具混淆 |

### 8.2 不复用（并给出原因）

| 内容 | 原因 |
|---|---|
| R `radar_min_client.py` 主循环/`--sim-esc`/`--replay-esc`、`duml_can_tool.py` 的写路径与默认回调、`radar_mem_poke.*`、`radar_viewer.py --deploy` | 主动发送控制报文/CAN/内存写、默认自动回复、SSH root 默认口令；非只读；可能驱动电机；有安全与许可风险（R 无 LICENSE） |
| Q `radar_min.py`、`t40_bridge.py` 的命令面、Android/PC 控制按钮、`start_all.sh`、watchdog | 主动门控/调速/CAN 桥；本项目不重建控制面；不复制代码（仅协议参考） |
| `radar_streamer`（R/Q）与 top/side 内存路径（9876/9877） | 需在雷达上运行 root 二进制、读 `/proc/PID/mem`、地址绑定固件/版本；违反只读边界；顶面字段未定、侧面无测试/抓包 |
| 0x1E61 解码、1E62/1E32、1EFD、1E0F 字段、CAN/DUML v1 驱动 | 语义/字段多未验证、无公开样本或需控制路径；首版不需要；记为 RESEARCHED |
| R 的 `ath6kl` 补丁驱动源码/`Makefile`（`rmmod` 流程）、任何固件二进制 | 内核版本/固件名称有冲突；本项目不自动安装驱动、不分发固件；R 无许可证 |
| `c3/c4` 解释为强度 dBm/RCS/SNR/置信度、类别/标签、完整 360° 可达等 | 无证据；明确超出数据能力 |
| Q 的上游统计数字作为设计常数 | 私有抓包缺失、不可复算；仅作背景与范围参考 |

## 9. ROS 2 上游（rclcpp / RViz2 / rosbag2）与 Lyrical 的相关性（高层）

本项目目标为 **ROS 2 Lyrical Luth**（C++20；官方 LTS，支持到 2031-05）；上游两个雷达仓库均与 ROS 无关，不提供 ROS 节点、消息或 tf。

- **`rclcpp`（<https://github.com/ros2/rclcpp>）**：本项目驱动的 C++ 客户端库；使用 Lyrical 的节点/发布者/定时器/参数 API 与 `sensor_msgs`、`visualization_msgs`、`std_msgs`、`geometry_msgs` 等标准消息。核心库 `rd2484r_core` 与 ROS 解耦（可在 Debian 13 上单独编译测试），ROS 包装层只做参数、QoS、话题与时间戳。
- **RViz2（<https://github.com/ros2/rviz>）**：通过标准 `PointCloud2`（`/dji_radar/points`）、`MarkerArray` 与 TF 显示仿真/回放/只读真实点云；不依赖任何上游可视化代码。真实数据下没有类别与置信度，仅能显示 `UNCLASSIFIED` 点与“无数据”标记。
- **rosbag2（<https://github.com/ros2/rosbag2>）**：录制与回放本项目的标准话题（点云/检测数组/状态/诊断），实现离线回归、演示与后续真实只读采集的归档；回放时由可视化节点重建 Marker，不依赖雷达在线或上游 `pcap` 工具。
- **平台事实（不影响本报告结论）**：Debian 13 Trixie amd64 在 Lyrical 中为 **Tier 3**（官方要求从源码构建）；官方 `ros:lyrical` 等二进制镜像基于 Ubuntu 26.04。因此本项目的完整 Lyrical 栈验证在官方镜像/CI 与兼容环境中进行；Debian 13 原生侧验证纯 C++ 核心与工具链。详见 [feasibility_report.md](feasibility_report.md) §5。上游仓库的 Python/Android/Kotlin 工具均不进入 ROS 运行时。

## 10. 未决问题与限制

1. **没有公开原始抓包**：Q 的 pcap 与 R 的 `cap1` 均缺失；3665 帧、916,543 点、1E61 速率、转速表等只能引用报告，不能复算。
2. **0x00F0 的物理与协议未决**：`c2` >65.535 m 回绕、`c0` 跨零/手性/零位/安装偏置、121° 空档原因、`c3/c4` 物理含义与定标、`+15/+16` 字段名、tsA/tsB 时钟域与纪元、c5 回绕；夹具只覆盖 60 帧、无跨零、无 >65.535 m、无地面真值。
3. **固件/硬件版本依赖**：0x00F0 是社区逆向格式，不是 DJI 开放协议；上游地址、字段来源与该版 `app.elf` 绑定。本项目无实物，无法确认目标整机固件是否一致。
4. **无法由只读客户端冷启动**：0x00F0/1E61 需 AP + `flight_pos` + CAN 电机桥接（上游报告）；本项目只做接收端。实机数据是否存在、速率、稳定性均 UNVERIFIED。
5. **顶面/侧面 OMNI 路径**：顶面快照/峰值字段多处未定、`+0x64` 自相矛盾；侧面 OMNI 仅有 C 注释、无解码器/测试/抓包，头字段实现互斥。均不进入软件。
6. **1E61/1E62/1EFD/CAN 语义**：1E61 头部/`metric` 未解、无样本；1E62 扇区距离解码疑似有 bug；1E0F 字段命名冲突；均不进入首版。
7. **驱动/固件矛盾**：`fw.ram.bin` vs `fw-5.bin`、两套固件横幅、内核 6.12/6.17/6.18 差异、`rmmod` 禁令；上游均未提供固件二进制，本项目也不提供。
8. **硬件引脚冲突与安全**：见 [hardware.md](hardware.md) §4、§6；本项目无实物、未上电，所有在线结论为 UNVERIFIED/BLOCKED。
9. **`feasibility_report.md` 点数范围口径错误**：应为 230–281（已在此与 hardware.md 说明；主报告待维护者修正）。
10. **上游自述局限**：R README 明言协议笔记可能有误；Q README 声明仅供互操作研究；两者均非官方文档，任何字段语义在用于决策前都需实物与一手资料复核。

## 11. 引用与证据索引

### 11.1 上游仓库（commit 固定）

- **R**：<https://github.com/leommxj/dji-agras-radar>（`45f38c1b5d0649c9d0f9f5d35ac556be0f49e8b8`）；作者博客：<https://www.leommxj.com/2026/04/20/dji-t40-RD2484R-radar-reverse-engineering/>
- **Q**：<https://gitcode.com/qiaoen_python/RD2484R>（`97deb071503e619d7f9c81a08d4ce0da5e77aef9`）；夹具原始路径：`bridge/android/app/src/test/resources/frames.bin`、`expected.txt`；生成脚本：`bridge/android/tools/make_testdata.py`；测试：`bridge/android/app/src/test/java/com/t40/radar/RadarDecoderTest.kt`

### 11.2 关键源码/文档锚点（行号）

| 主题 | 锚点 |
|---|---|
| R 协议清单与自评 | `R/radar_client/radar_link_protocols.md:8-20,37-62,64-108,112-131,241-278,325-377,433-450` |
| R 活跃客户端与默认发送 | `R/radar_client/radar_min_client.py:26-107,190-256,301-325,633-704,743-747,2122-2162,2198-2259,2279-2281,2408-2456,2458-2530,2644-2762`；`R/radar_client/CLAUDE.md:80-88,175-242` |
| R CAN/电机工具 | `R/radar_client/duml_can_tool.py:18-32,85-89,242-311,314-431,458-546,549-588,889-923,947-1036`；`R/radar_client/DUML_V1_Protocol.md:9-86,162-268,350-387` |
| R 内存流/查看器 | `R/radar_client/radar_streamer.c:8-25,102-198,208-328`；`R/radar_client/radar_viewer.py:230-483,487-594,665-1078,1090-1223`；`R/radar_client/re_notes.md:165-168,575-584` |
| R 驱动/部署 | `R/ar1021x_driver/README.md:1-113`；`R/ar1021x_driver/ath6kl/core.h:239-247`；`R/ar1021x_driver/ath6kl/wmi.h:1529-1536`；`R/ar1021x_driver/ath6kl/init.c:167-190,331-332`；`R/ar1021x_driver/ath6kl/cfg80211.c:3657-3670`；`R/ar1021x_driver/ath6kl/usb.c:1225-1228`；`R/setup/hostapd.conf:1-23` |
| Q 0x00F0 解码与查看器 | `Q/bridge/host/t40_cloud_view.py:51-67,146-209,238-262,420-561,1295-1354`；`Q/bridge/android/app/src/main/java/com/t40/radar/RadarDecoder.kt:21-173`；`Q/bridge/android/app/src/test/java/com/t40/radar/RadarDecoderTest.kt:58-137` |
| Q 协议与桥 | `Q/bridge/protocol/PROTOCOL.md:1-260`；`Q/bridge/bridge/t40_bridge.py:31-65,116-179,282-318,521-585,596-700`；`Q/bridge/README.md:112-142,218-277,303-327` |
| Q 实测/门控/固件 | `Q/bridge/skills/t40-radar-reverse/SKILL.md:15-120,146-153`；同目录 `references/` 下 4 份 2026-11-10 专题笔记 [B]；`Q/bridge/host/radar_min.py:3-11,103-113,143-188,203-210,268-283`；`Q/bridge/host/duml_v2.py:6-36,48-124` |
| Q 硬件/电源/驱动/风险 | `Q/README.md:22-111,144-154`；`Q/docs/REVERSE.md:21-73,77-198,202-305`；`Q/docs/TROUBLESHOOT.md:56-126,230-258`；`Q/docs/OPS.md:163-178`；`Q/docs/IMPROVEMENTS.md:237-324`；`Q/docs/DEPLOY.md:33-36,103-190,196,403`；`Q/docs/CAN.md:20-56,83-148,151-193,235-240,325`；`Q/pi/can/can-up.sh:24-27`；`Q/board/radar_streamer.c:21-84,102-131,146-198`；`Q/hardware/Netlist_PCB1_2026-12-15.net:1518-1636`；`Q/reference/data/usb_timeline.txt:1-9,80-97,117-118,155-157`；`Q/reference/blog_leommxj.txt:89-95,128-143,886-905,1024-1028,1181-1191` |
| Q 顶面/侧面脚本 | `Q/pi/webdemo/top_live.py:6-17,38-56,112-140,403-458`；`Q/tools/analysis/layout_probe.py:2-19,85-115`；`Q/tools/analysis/sample_frames.py:17-36`；`Q/tools/analysis/refresh_rate.py:47-53`；`Q/tools/analysis/decode_height.py:2-9,44-121` |
| 本项目夹具与许可 | `test/data/qiaoen_real_0x00f0_frames.bin`、`test/data/qiaoen_real_0x00f0_expected.txt`、`test/data/LICENSE.qiaoen_RD2484R`、`THIRD_PARTY_NOTICES.md` |

### 11.3 本项目自产研究与文档

- [hardware.md](hardware.md)：硬件接口、引脚冲突、危险、上电前条件、分阶段验证、软件边界。
- [procurement_checklist.md](procurement_checklist.md)：2026-12-28 价格快照、BOM、预算上限、采购/上电前核对。
- [feasibility_report.md](feasibility_report.md)：总体可行性、环境、范围与交付决策。
- 工作区调研笔记（不随仓库发布）：`research/notes/rd2484r_protocol.md`、`research/notes/leommxj_protocol.md`、`research/notes/hardware_budget.md`、`research/notes/ros_platform.md`。

### 11.4 证据强度一览

| 结论 | 等级 |
|---|---|
| 60 帧夹具存在且字节自洽、60/60 校验通过、15,418 点、230–281 点/帧、统计范围 | **LOCAL-VERIFIED（本项目独立解析）** |
| 夹具确实来自上游自有硬件抓包（私有 pcap） | **上游陈述**；仅能与生成脚本/仓库内容自洽，无法复核原始 pcap |
| 0x00F0 容器/字段的普遍适用性 | **RESEARCHED（社区逆向，特定固件）**；在项目固件上 UNVERIFIED |
| 上游 3665 帧/916,543 点/速率/RPM 表 | **UPSTREAM-REPORTED**，不可复算 |
| R 的 1E61 统计、RTI、`--sim-esc` 行为 | **UPSTREAM-REPORTED / 静态推论** |
| 引脚、供电、电机、固件文件名等硬件冲突 | **CONFLICT / UNKNOWN**，见 [hardware.md](hardware.md) |
| 本项目在线只读接入在实物上的表现 | **UNVERIFIED / BLOCKED（无硬件）** |
