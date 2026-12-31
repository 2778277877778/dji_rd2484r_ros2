# RD2484R 硬件接口调研报告

> 文档状态：调研完成（RESEARCHED）；实物验证 **BLOCKED**  
> 调研快照：2026-12-28（Asia/Shanghai）；整理：2026-12-29  
> 对象：DJI Agras T40/T20P 的 **RD2484R** 有源相控阵全向雷达（不是 RD2484B）  
> **实物声明：本项目未持有 RD2484R 实物，未上电、未接线、未安装内核驱动、未刷写固件、未采购。** 本文全部硬件结论来自公开资料与上游仓库源码、文档、照片、网表及原始日志的只读检查；文中“已验证/已核实”仅指文档或离线数据层面，不代表本项目在实物上复现。

> **红线：本文不是上电许可，也不是线束制作图。连接器引脚冲突（§4.1）解决前，禁止按本文给实物上电或制作线束。**

相关文档：[技术可行性报告](feasibility_report.md) · [上游研究报告](upstream_research.md) · [采购核对与预算清单](procurement_checklist.md)

## 1. 结论摘要

1. **官方可确认（OFFICIAL）**：型号 RD2484R、24.05–24.25 GHz、EIRP <20 dBm、DC 15 V / 15 W、工作温度 0–45 °C、FCC ID `SS3-RD2484R2111`，以及官方能力指标（水平 1.5–50 m / 360° / ±45°；上方 1.5–30 m / FOV 45°；地形跟随坡度 30°）。
2. **仅上游报告（UPSTREAM-REPORTED / RESEARCHED，本项目未复现）**：上层 Digital 板为 Zynq XC7Z020 + `app.elf`，带顶面固定 4×4 阵列与侧面旋转 12×6 阵列；下层 ESC 板为 GD32F305RCT7 + MP6536 + AR1021x USB Wi-Fi + CAN/RS485 收发器；上下层无物理数据连线，靠线圈取电 + Wi-Fi 通信；对外是非标 Type-C 接口。
3. **明确的冲突（CONFLICT）**：CAN 与 USB 的 A/B 行号及极性，上游博客/拆解图与转接板网表互相矛盾（§4.1）。**在断电状态下用实物万用表或已知良好原厂线束解决前，禁止上电、禁止做线束。**
4. **主要危险**：上游报告上电后电机可能默认约 60 rpm 自转，数据模式常见 900 rpm，GD32 固件参数上限 1800 rpm；博客作者报告 1800 rpm 台架试跑时雷达脱出并险些伤猫。必须按“随时会转”对待；另有 15 V 轨瞬态/峰值电流不明、非标 Type-C 误接可致 15 V 灌入 CAN/USB、24 GHz 持续辐射、开放 `radar_wifi` 与默认 root 登录等风险（§6）。
5. **软件边界**：本项目只实现/规划**只读**在线接入——T40R 桥客户端仅发送 HEARTBEAT（`0x02`）保活、直接监听 UDP 40204 时不发包、以及离线回放；**不实现**电机控制、CAN 写、UDP 50007 控制写、雷达内存读取/改写、固件刷写、内核驱动自动安装。只读客户端不能把冷机雷达“唤醒”出数据：0x00F0/0x1E61 依赖外部已完成的 AP、`flight_pos` 心跳与 CAN 电机桥接（上游报告，§5.3）。
6. **采购**：本项目未授权任何采购，也未下单；预算分析见 [procurement_checklist.md](procurement_checklist.md)。

## 2. 口径与证据等级

本项目状态词：

| 状态 | 本文中的含义 |
|---|---|
| **TESTED** | 在本项目环境中实际执行检查/测试并通过；本文仅用于**离线数据**复核，不用于任何硬件结论 |
| **IMPLEMENTED** | 代码/配置已存在，但**未在硬件上验证** |
| **SIMULATED** | 仅有合成/仿真数据验证 |
| **RESEARCHED** | 已阅读上游源码/文档/原始工件，未实物复现 |
| **UNVERIFIED** | 缺少一手证据或未验证 |
| **BLOCKED** | 被无实物、安全或权限条件阻塞 |
| **CONFLICT** | 上游材料互相矛盾，需实物测量或一手资料裁决 |

证据等级：

- **OFFICIAL**：DJI 飞行手册/规格页、FCC 记录。
- **LOCAL-ARTIFACT**：上游仓库内可读的一手工件（网表、照片、原始 USB 日志、固件反汇编笔记、随仓库发布的测试夹具）；本项目只读检查了这些文件，不等于检查了实物。
- **UPSTREAM-REPORTED**：上游作者基于其自有硬件/固件给出的结论；本项目未在实物复现。
- **CONFLICT / UNKNOWN**：见 §4。

## 3. 已知接口表

> 原则：只列有明确出处的接口事实或上游报告值；标为 UPSTREAM-REPORTED 的不等于本项目实测。

| # | 接口/参数 | 已知内容 | 证据等级与出处 |
|---|---|---|---|
| K1 | 型号与用途 | RD2484R 有源相控阵全向雷达，用于 Agras T40/T20P；不是 RD2484B（后视/下视） | **OFFICIAL**：DJI 飞行手册 v1.4、DJI T40 规格页、`RD2484R/docs/REVERSE.md:35-43` |
| K2 | 射频与发射 | 24.05–24.25 GHz；EIRP <20 dBm；FMCW 及 205/800 MHz 带宽配置属于上游静态分析推断，不是官方参数 | **OFFICIAL** 频段/EIRP；**RESEARCHED** FMCW/带宽：`RD2484R/docs/REVERSE.md:42-43,119-133` |
| K3 | 供电与温度（额定） | DC 15 V，额定 15 W（15 V 时平均 1.0 A），工作温度 0–45 °C；容差、启动浪涌、电机峰值、保险丝裕量未知 | **OFFICIAL** 额定值；峰值 **UNKNOWN**：DJI 手册 v1.4、`research/notes/hardware_budget.md` §1 |
| K4 | 官方能力指标 | 水平 1.5–50 m、360°、垂直 ±45°；上方 1.5–30 m、FOV 45°；地形跟随坡度 30° | **OFFICIAL**：DJI 飞行手册；`RD2484R/docs/REVERSE.md:35-43` |
| K5 | 认证标识 | FCC ID `SS3-RD2484R2111`（product code RD2484R2111，AESA Digital Radar，24.15 GHz，grant 2022-02-18）；Q 仓库移除了 FCC 内部照片，本项目未审阅 | **OFFICIAL** 记录存在；`RD2484R/reference/fcc/README.md:3-13` |
| K6 | 上层 Digital 板 | Zynq XC7Z020、AFE5401、W25Q512JV、DDR；运行 Linux/BusyBox 与 `app.elf`；顶面 4×4 阵列（SG24TR12）、侧面 12×6 阵列（A1024/TW7112）；IP `192.168.8.2`；SSH TCP **107**（上游默认 `root/root`） | **UPSTREAM-REPORTED**：`RD2484R/README.md:22-59`、`docs/REVERSE.md:21-43`；上层芯片标识来自第三方拆解，本地克隆无上层板照片；天线与射频连线为上游拆解/推断 |
| K7 | 下层 ESC 板 | GD32F305RCT7 MCU、MP6536 电机驱动、AR1021x USB Wi-Fi 芯片、CAN 收发器（博客列为 MAX3051EKA）、RS485 收发器（博客列为 TP75176）；有标注照片 | **LOCAL-ARTIFACT**：`reference/photos/B_Board_Top.jpg`（标注）；`RD2484R/README.md:36-41`。收发器型号为博客报告，照片上未能独立辨读 |
| K8 | 上下层关系 | 两层之间**没有物理数据连线**：上层靠线圈从下层取电，两者用 Wi-Fi 通信；单独下层板只能得到 USB/AP/CAN 侧状态，不能得到雷达回波；单独上层板无法台架使用 | **UPSTREAM-REPORTED**：`RD2484R/README.md:24-59`、`reference/blog_leommxj.txt:88,128`；`dji-agras-radar/radar_client/CLAUDE.md:58-66` |
| K9 | 非标 Type-C 接口（电源与地） | 24-pin Type-C 座；`+15V` 接四颗 VBUS 脚 `USB2-A4/A9/B4/B9`；`GND` 接 `A1/A12/B1/B12`、外壳脚 13–16 与 `H1-3`；**非 USB 标准用途，不可插入标准 USB-C 设备** | **LOCAL-ARTIFACT**：`hardware/Netlist_PCB1_2026-12-15.net:1518-1570`；与 `reference/photos/dji_radar_Type-C_plug_pinout.png` 的电源脚画法一致 |
| K10 | 非标 Type-C（信号） | 同一连接器还引出 USB 2.0 D+/D−、CAN_H/CAN_L、RS485 与 15 V；USB-A 载板口只使用一对 USB 2.0 线，方向固定；**信号行号见 §4.1 冲突** | **LOCAL-ARTIFACT**：`hardware/Netlist_PCB1_2026-12-15.net:1579-1608`、`reference/blog_leommxj.txt:128-143`；冲突 **CONFLICT** |
| K11 | 雷达侧 USB Wi-Fi | 枚举为 `0cf3:1022 Qualcomm Atheros USBWLAN`，ath6kl FullMAC；观察到固件横幅 `ar6004 hw 3.0 usb fw 3.5.0.349-1 api 5`（Q 记录）；R 博客记录横幅 `...fw 3.5.0.601 api 1`；描述符 `bmAttributes=0xa0`（self-powered，由雷达 15 V 供电） | **LOCAL-ARTIFACT**：`reference/data/usb_timeline.txt:1-9,80-97`（ID 与横幅）；描述符与另一固件横幅为 **UPSTREAM-REPORTED**：`RD2484R/docs/REVERSE.md:26-30`、`ar1021x_driver/README.md:3-5` |
| K12 | 主机的 Wi-Fi 接入方式 | 雷达为 STA，只接受由**另一颗 AR1021x** 起的 AP：SSID `radar_wifi`，5 GHz channel 48 = 5240 MHz，802.11a legacy 20 MHz、无 HT、开放认证；主机 AP 侧 IP `192.168.8.1/24`；上游最终配置 `ap_max_inactivity=600`。非 AR1021x 网卡方案未验证 | **UPSTREAM-REPORTED**：`RD2484R/pi/config/radar_wifi.conf:6-21`、`docs/REVERSE.md:272-294`、`dji-agras-radar/setup/hostapd.conf:1-23`；替代网卡 **UNKNOWN** |
| K13 | 主机内核驱动与固件 | 需要打过补丁的 out-of-tree `ath6kl`（不是主线驱动直接可用）：USB ID、`wmi_connect_event` 字段顺序、USB 流控/HTC credit、USB 移除路径锁等修改；R 基线 Ubuntu 24.04 / `6.17.0-20-generic`。驱动与固件二进制**不在上游仓库内**，本项目也不提供 | **UPSTREAM-REPORTED**：`dji-agras-radar/ar1021x_driver/README.md:1-113`、`ath6kl/core.h:239-247`、`RD2484R/docs/DEPLOY.md:103-190` |
| K14 | CAN 物理层与帧 | 经典 CAN，**1 Mbps**，标准 11-bit 帧；ESC→主机 ID `0x0A3`，主机→ESC ID `0x0A2`；DUML v1 帧按 8 字节连续切片发送；DUML sender/receiver：ESC `0x18`、主机 `0x78`（`radar_min.py`） | **RESEARCHED / UPSTREAM-REPORTED**：`RD2484R/docs/CAN.md:151-193`、`bridge/bridge/t40_bridge.py:59-62`、`bridge/host/radar_min.py:33-38`；**原始 CAN 抓包未公开**，具体适配器兼容性未验证 |
| K15 | CAN 常用消息（`cmd_set=0x1E`） | `0x1E09` motor_enable、`0x1E0A` motor_disable、`0x1E80` motor_speed（u16 LE rpm）、`0x1E82` motor_stop、`0x1E83` hms_switch、`0x1EFE` state_query；ESC→主机 `0x1E0F` bottom_pack（`payload[29:31]` u16 LE 转速）与 `0x1E0B` imu_pack | **RESEARCHED**：`RD2484R/docs/CAN.md:181-193`、`bridge/README.md:303-313`；这些是**主动控制/遥测接口**，本项目软件实现中**不使用** |
| K16 | UDP 50007（V1 控制面） | DUML v1 over UDP；主机→雷达：`0x1E21 flight_pos`（66 B，模式字节 offset 38；`mode=2` 为数据模式）、`0x1E22 flight_ctrl`（7 B）、`0x1E25 flight_debug`、`0x1E27 time_sync`；R 客户端默认 20/2/10 Hz 周期发送。R 文档称雷达在该端口学习对端并回送 `0x1E62/0x1E32/0x1EFD`；Q 桥接只接收 40204，把 50007 当主机发起的控制通道 | **RESEARCHED**：`dji-agras-radar/radar_client/radar_link_protocols.md:10-18,112-131`、`radar_min_client.py:103-113,155-176,2140-2162`、`RD2484R/bridge/protocol/PROTOCOL.md:114-127`；端口应答细节部分 **UNVERIFIED** |
| K17 | UDP 40204（V2 数据面） | 雷达→主机 DUML v2（小端字段，magic `55 18 08`，27 B 头含 msg_id、CRC8 与尾部 CRC16）；`msg_id=0x00F0` 为 `blackbox_over_net_v2`：19 B 内头 + N×12 B 记录（每记录 6×u16 LE）；`msg_id=0x1E61` 为 `perception_v2`：65 B 未解头 + subtype 字节 + N×16 B（`<u16 id, f32 x, f32 y, f32 z, u16 metric>`）。**0x00F0 在应用层不分片、无内层 CRC32**，但可能被 IP 分片 | **LOCAL-VERIFIED（离线夹具）+ UPSTREAM-REPORTED**：`RD2484R/bridge/host/t40_cloud_view.py:146-167`、`bridge/host/duml_v2.py:6-24,26-56,87-124`、`bridge/skills/t40-radar-reverse/SKILL.md:31-74`；详见 [upstream_research.md](upstream_research.md) |
| K18 | 调试用内存流（非 DJI 协议） | 上游 `radar_streamer` 运行在雷达上层板（需 root SSH，TCP 107），经 `/proc/<PID>/mem` 只读 `app.elf` 内存：`top` 发 UDP **9876**（固定 8908 B/帧，默认 50 Hz），`side` 发 UDP **9877**（固定 60632 B/帧，默认 50 Hz）；客户端先向端口发任意 UDP 包注册。无认证/无重传；绑定特定 `app.elf` 版本地址 | **RESEARCHED**：`RD2484R/board/radar_streamer.c:1-25,102-131,208-328`。本项目**不使用**，且它不是官方开放接口 |
| K19 | T40R 桥协议（非 DJI 协议） | 上游独立桥接板（XCZU3EG/FZ3B）在 TCP **46000** 上服务单个客户端：24 B 头 `T40R` + payload + 4 B CRC32/IEEE；类型 `0x01 HELLO`、`0x02 HEARTBEAT`、`0x10 CAN_FRAME`、`0x20 RADAR_UDP`、`0x30 STATUS`、`0x40 CMD`、`0x41 CMD_ACK`、`0x50 LOG`；`RADAR_UDP` 载荷为 `u16 port + 原始数据报`。5 s 无心跳断线；新连接踢掉旧客户端；桥板电脑侧默认 `192.168.9.1`（`t40_link`） | **RESEARCHED**：`RD2484R/bridge/protocol/PROTOCOL.md:1-260`、`bridge/bridge/t40_bridge.py:31-65,116-128,616-675`；本项目仅复用其只读客户端语义（见 §9） |
| K20 | RS485 与 24-pin BTB 调试口 | 博客称 ESC 有 RS485（TP75176）与 24-pin 板对板调试 UART；作者称 RS485 未测到数据，BTB 调试口非正常取数所需，引脚资料不完整 | **UPSTREAM-REPORTED / 部分 UNKNOWN**：`reference/blog_leommxj.txt:1029-1155`；本项目不纳入 |

## 4. 未知接口与冲突表

### 4.1 连接器引脚冲突（必须先解决）

**结论：电源脚（四颗 VBUS = +15 V）与地脚在两份材料中一致；CAN 与 USB 的行号/极性互相矛盾。** 上游材料没有给出官方 DJI 引脚定义；本项目也没有实物可测。

| 信号 | R 博客 / 拆解图说法（雷达插头视角） | Q `docs/CAN.md` 正文（36–43 行） | Q 网表 `Netlist_PCB1_2026-12-15.net`（转接板网络） | 判定 |
|---|---|---|---|---|
| CAN_H | `B2`（博客 `blog_leommxj.txt:140`） | `B2`（文中称“已核实”） | `USB2-A2` → `D1-1` → `H3-2`（1579–1583 行） | **CONFLICT** |
| CAN_L | `B3`（博客 141 行） | `B3` | `USB2-A3` → `D1-2` → `H2-2`（1584–1589 行） | **CONFLICT** |
| USB D+ | `B6`（博客 132 行） | — | `USB2-A6` → `D4-1`（1590–1594 行） | **CONFLICT** |
| USB D− | `B7`（博客 131 行） | — | `USB2-A7` → `D4-3`（1595–1599 行） | **CONFLICT** |
| +15 V | 四角 VBUS（拆解图标注 VCC） | — | `USB2-A4/A9/B4/B9`（1558–1570 行） | 一致（四颗 VBUS） |
| GND | 外壳/地 | — | `USB2-A1/A12/B1/B12`、外壳 13–16、`H1-3`（1518–1544 行） | 一致 |
| RS485 | `A2/A3`（博客 136–137 行附近） | — | 网表表中未列 | **UNVERIFIED** |

补充事实：

- Q 的 `docs/CAN.md:36-43` 先写“Type-C B2 → CAN_H，B3 → CAN_L，来自拆解记录与用户转接板网表，两处一致”，紧接着的 45–56 行网表表却把 `CAN_H/CAN_L` 放在 `USB2-A2/A3`。同一文档前后矛盾。
- 网表是**转接板（载板）上 Type-C 母座**的网络表，不是雷达插头的配线图；博客说的是雷达插头。两者可能是镜像、母座/公头命名差异，或其中一方有误——**不能凭猜测认定哪一方正确**。
- Q 仓库只有网表（`hardware/Netlist_PCB1_2026-12-15.net`），**没有 PCB 布局、Gerber、BOM 价格或可投板文件**；它不能当作已验证的转接板设计。
- 上游也警告：Type-C 口没有任何防呆；Q `docs/CAN.md:83-98` 明确说跳线/接线错误可让 15 V 轨打到 CAN 收发器或造成 CAN_H–CAN_L 短接；该文档 95–96 行同时承认装配状态照片不在手边。

**规则：**

1. 在给实物上电前，必须在**完全断电**状态下对雷达实物插头（或已知良好的原厂线束）逐脚测量通断与极性，写成 A/B 行对照表并双人复核、拍照存档。
2. 线束必须带键位、标签（“15 V 非 USB，禁止插入标准 USB-C”）和应力消除；不得使用可正反插的普通 USB-C 线。
3. 引脚未定之前，**不制作线束、不上电、不接线**；本文档不提供线束制作图。

### 4.2 其他未知/冲突项

| # | 未知或冲突项 | 目前已知 | 影响 | 解除所需的证据 |
|---|---|---|---|---|
| U1 | 雷达插头 CAN/USB 的 A/B 行号与极性 | 见 §4.1 | 误接可烧收发器/主机 USB；无法构建线束 | 实物断电通断表 / 原厂线束 / DJI 服务资料 |
| U2 | 配接插头型号、键位与朝向 | 仅知载板用 24-pin Type-C 母座；USB-A 口只用一对 USB2 线、方向固定 | 买错插头或反插 | 原厂线束/插头实物测量、供应商确认 |
| U3 | 15 V 输入容差、浪涌、稳态/电机启动峰值、保险丝裕量 | 官方仅 15 V / 15 W；上游报告长线台架 15 V 轨有 ±20 V 尖峰；载板 PTC 1.5 A、TVS SMBJ16A | 过流/过压、USB 掉线、器件损坏 | 受控限流电源实测（合格人员）、原厂资料 |
| U4 | 主机侧 AR1021x 具体型号、载板与天线 | 候选 oflycomm 8121N-UH（裸 SMD 27×20 mm，需载板/2 天线/组装）；上游未点名其所用模块型号 | 买错不能起 AP；无法接入雷达 | 经确认可枚举 `0cf3:1022` 的模块/成品 + 上游兼容性证据 |
| U5 | AR1021x 驱动与固件的确切组合 | R 驱动源码要 `fw.ram.bin` + `bdata.bin`，Q 文档写 `bdata.bin` + `fw-5.bin`；横幅有 `3.5.0.349-1 api 5` 与 `3.5.0.601 api 1` 两种；两仓库都不含固件 | 驱动加载/AP 失败 | 从实际雷达板读取/备份固件与对应驱动验证；不得靠猜 |
| U6 | CAN 适配器具体型号/固件/隔离/终端 | 博客点名用过 H7Tool、Kvaser Leaf Light；Q 文档写 Canable 流程；预算表列的 MKS CANable V2.0 Pro S 未被验证；Q 载板无 120 Ω 终端 | BUS-OFF/错误帧/不通信；终端数量错误 | 适配器 VID:PID、固件类型（SLCAN 或 candleLight/gs_usb）、1 Mbps 验证、终端实测 |
| U7 | 电机上电默认行为与可靠停机手段 | 上游报告上电默认约 60 rpm、`motor_speed=0` 可停、900 rpm 数据模式常见、GD32 固件上限 1800 rpm；Q 桥默认 1200 rpm；无公开的“先禁能电机再上电”安全流程 | 机械伤害/脱出 | 原厂维修资料或合格人员在受控环境验证；在验证前按“上电即转”防护 |
| U8 | 仅顶面数据是否真的不需要 CAN | Q `docs/REVERSE.md:115-117` 称顶面与转速无关、不需要 CAN；R 博客 `reference/blog_leommxj.txt:1191` 称台架上不转就不刷新、转速越快刷新越快；R `CLAUDE.md:80-88` 称无 CAN 时原始记录为空 | 决定 CAN 是否为“拿到任何数据”的必需件；影响预算与风险 | 实物对照实验（有/无 CAN、仅顶面 vs 侧向），目前只按“预算上计入 CAN”处理 |
| U9 | `0x00F0` 的方位零位、手性、安装偏置与 121° 空档原因 | `c0=0` 经现场锚定指向雷达正前方；真实夹具方位仅 59.07°–298.17°（约 121° 无数据，对称于 0°）；上游把增方位方向当显示约定（可切换） | 直接决定 ROS 坐标方向是否可信；不能宣称完整 360° 覆盖 | 已知目标 + 转台/地面真值标定；旋转 90° 复测空档不变性 |
| U10 | `c3`、`c4` 的物理意义与定标；检测置信度/类别 | 只知是幅度类/次级幅度类原始量；上游曾称 c4 为 SNR，后明确撤回；“置信度”仅在低置信度的 1E62/1E32 高度字段出现 | 阈值/置信度/类别语义不能用于决策 | 受控目标 RCS/距离实验与上游确认 |
| U11 | `0x00F0` 两条 32 位时间戳的时钟域与绝对纪元 | 同一帧两值恒差约 2.93 s；单位 µs（1 MHz 计数）；`c5` 为帧内 µs 偏移、65.536 ms 回绕；无 UTC | 不能直接作 ROS 时间戳或跨传感器融合 | 雷达时钟/UTC 关系的一手资料；当前仅用接收时刻作 `header.stamp` |
| U12 | 上层板具体芯片版本/RF 连线/线圈取电细节 | 上游拆解/静态分析称 XC7Z020、AFE5401、顶面 SG24TR12、侧面 A1024/TW7112；顶面“1T1R/1T2R”说法不一 | 影响射频/热/机械评估，不影响协议解码 | 拆机照片、原理图或原厂资料（均未公开） |
| U13 | RS485 与 24-pin BTB 调试口的完整定义 | 只有博客零散描述；RS485 未使用；BTB 调试 UART 引脚不完整 | 调试可能用到，但正常取数不需要 | 完整引脚测量/原厂资料；当前不纳入 |
| U14 | 该雷达台架使用/改造的合规性 | 官方设备用于 Agras 飞机；拆机台架/再利用的无线电与安全合规未评估 | 法律/保险风险 | 当地无线电/职业安全/法务意见（本文不是法律意见） |
| U15 | 固件/`app.elf` 版本依赖 | 所有内存地址、协议字段结论来自上游自有固件；本项目实物版本未知；0x00F0 是社区逆向格式，不是官方开放协议 | 换固件/版本可能字段漂移或帧被拒 | 实物上先抓原始帧验证；不得把当前解析器当通用协议 |
| U16 | 供电配方对目标机的有效性 | 上游报告 15 V 输入并联 2×470 µF/50 V 后 USB 掉线消失（2600 s+），但载板网表只有约 32 µF；属手工飞线；博客称 15 V 轨有 ±20 V 尖峰 | 照搬或忽略都可能导致不稳定/风险 | 合格硬件工程师评估并在受控台架验证 |

## 5. 数据链路架构

> 以下架构与端口行为来自上游仓库文档/源码（RESEARCHED / UPSTREAM-REPORTED）；本项目没有实物，未在线复现。

### 5.1 拓扑与四条路径

```text
                    +-----------------------------------------------+
                    | Upper "Digital" board (rotating assembly)     |
                    | Zynq XC7Z020 + app.elf                        |
                    |  - top fixed 4x4 array                        |
                    |  - side rotating 12x6 array                   |
                    | 192.168.8.2   SSH TCP 107                     |
                    +----------------------+------------------------+
         wireless coil power only      |      Wi-Fi STA (its own AR1021x)
         (no physical data link)       |
                    +----------------------+------------------------+
                    | Lower ESC board                               |
                    | GD32F305RCT7 + MP6536 motor driver            |
                    | AR1021x USB Wi-Fi (0cf3:1022) + CAN + RS485   |
                    | custom 24-pin Type-C: 15V/GND, USB, CAN, 485  |
                    +------+-----------------------------+----------+
                           | USB2 D+/D- (signal row CONFLICT)
        +------------------+--------------------+---------------------+
        |                                       | CAN_H / CAN_L / GND
        v                                       v
  +---------------------+               +---------------------+
  | Host AR1021x (USB)  |               | CAN adapter (opt.)  |
  | runs AP radar_wifi  |               | 1 Mbps classic CAN  |
  | 5 GHz ch48, open    |               | RX 0x0A3 / TX 0x0A2 |
  +----------+----------+               +----------+----------+
             | 802.11a legacy                          |
             |                                         | (upstream bridge board:
   host 192.168.8.1  <--- UDP 50007 V1 control ------+  XCZU3EG/FZ3B + CAN + radar USB
             ^
             |---- UDP 40204 V2 data (0x00F0, 0x1E61)
             |
  Upstream bridge-board architecture:
    radar CAN + radar-side AR1021x USB --> XCZU3EG/FZ3B --> t40_link AP (192.168.9.1)
    --> TCP 46000 (T40R frames) --> PC / our read-only client

  Separate debug path (not used by this project):
    radar_streamer on Zynq via root SSH --> /proc/PID/mem --> UDP 9876 (top) / 9877 (side)
```

要点：

- **单板不构成可用雷达**：下层 ESC 板集成对外连接器与雷达侧 AR1021x，但雷达回波在**上层** `app.elf` 内存中；只买/只接下层板拿不到雷达数据。上层板靠线圈从下层取电，单独上台架不实际（UPSTREAM-REPORTED）。
- **主机侧还需要额外一颗 AR1021x**：雷达是 STA；主机需用另一颗 AR1021x 起 `radar_wifi` AP。雷达本体的 AR1021x 分布在板卡上（ESC 侧经 Type-C 暴露给主机；上层通信小板的 AR1021x 仅见于第三方拆解/博客，Q 硬件表未列）。不能把“随便一个 5 GHz 网卡”当作已证实替代。
- **雷达不是“上电就吐点云”**（UPSTREAM-REPORTED，见 §5.3）。USB 枚举成功、能 ping `192.168.8.2`、能 SSH，只说明网络可达，不等于有有效雷达数据。

### 5.2 端口/路径速查

| 路径/端口 | 传输 | 方向与角色 | 载荷/协议 | 本项目使用？ | 状态 |
|---|---|---|---|---|---|
| UDP 40204 | UDP/IPv4（可能 IP 分片） | 雷达 `192.168.8.2:40204` → 主机；V2 数据面 | DUML v2：`0x00F0` 点云记录（首版唯一真实数据源）、`0x1E61` 感知候选点（首版不解码） | **是**：`hardware_udp` 仅被动监听；也解析上游 T40R 桥转发的 `RADAR_UDP(40204)` | 格式经夹具离线验证；在线链路 **UNVERIFIED** |
| UDP 50007 | UDP/IPv4 | 主机 ↔ 雷达；V1 控制面；R 文档称雷达从入站包学习对端 | DUML v1：`0x1E21 flight_pos`、`0x1E22 flight_ctrl`、`0x1E62/0x1E32` 摘要、`0x1EFD` 数据块等 | **否**（不读不写；无控制面实现） | 仅 RESEARCHED |
| CAN 0x0A2 / 0x0A3 | CAN 1 Mbps，经 USB-CAN 适配器 | 主机→ESC `0x0A2`；ESC→主机 `0x0A3` | DUML v1（8 字节切片）：电机使能/转速/停转、HMS、状态查询、ESC 遥测 | **否**（本项目绝不写 CAN；也不实现 CAN 读取采集） | 仅 RESEARCHED |
| 雷达 USB（非标 Type-C） | USB 2.0 D+/D− | 雷达 ESC 板 AR1021x ↔ 主机 USB 口 | USB 枚举 `0cf3:1022`；主机用其作 AP 无线网卡 | **否**（不自动装驱动） | UNVERIFIED / 引脚 CONFLICT |
| 主机 Wi-Fi AP `radar_wifi` | 802.11a 5 GHz ch48 5240 MHz，开放 | 主机 AR1021x（AP）↔ 雷达 STA | 承载 40204/50007/SSH 的 IP 链路 | **否**（本项目不配置 AP/驱动） | 上游工作配置；替代方案 UNKNOWN |
| 雷达 SSH TCP 107 | TCP over Wi-Fi | 主机 → 上层板 `192.168.8.2:107` | 上游默认 `root/root`；部署 streamer、读内存、运行脚本 | **否** | 仅 RESEARCHED；高风险，不纳入 |
| UDP 9876（top） | UDP | `radar_streamer top`（雷达上）→ 主机 | 8908 B/帧：8192 B 热力图 + 548 B 未解快照 + 168 B 部分解码峰值表；无帧头/序号/时间戳 | **否** | 上游调试工具；地址绑定具体固件 |
| UDP 9877（side） | UDP | `radar_streamer side`（雷达上）→ 主机 | 60632 B/帧：32 B 头 + 360×160 B 扇区 + 250×12 B body_xyz；语义仅 C 注释、无测试/抓包 | **否** | 上游调试工具；**UNVERIFIED** |
| TCP 46000 | TCP over `t40_link` Wi-Fi（桥板）或以太网 | 上游桥接板（XCZU3EG/FZ3B，`192.168.9.1:46000`）↔ 上位机 | T40R 帧：24 B 头 + payload + CRC32；HELLO/HEARTBEAT/CAN_FRAME/RADAR_UDP/STATUS/CMD/CMD_ACK/LOG | **是（仅客户端）**：连接、收帧、只发 HEARTBEAT；不发 CMD | 协议 RESEARCHED；本项目客户端在线 **UNVERIFIED** |
| 15 V 供电 | 直流电源 | 限流 15 V 电源 → 雷达 Type-C 的 +15 V/GND | 额定 15 V / 15 W；峰值/浪涌未知 | 否（不采购、不上电） | 官方额定；上电 **BLOCKED** |

### 5.3 数据产生条件（上游报告的 gating）

Q 仓库的实测报告（`RD2484R/bridge/skills/t40-radar-reverse/SKILL.md:17-29`、`bridge/host/radar_min.py:3-11,155-188`、`bridge/README.md:317-319`）称，冷机要让 **0x00F0 / 0x1E61** 出现，必须同时满足：

1. 雷达 STA 关联到由另一颗 AR1021x 起的 `radar_wifi` AP（5 GHz ch48、802.11a legacy、开放）；
2. 主机向 `192.168.8.2:50007` 周期发送 `0x1E21 flight_pos`（`mode=2`；Q 的 `radar_min.py` 现为 50 Hz，早期文档 10 Hz）；不开这个，1E61 一直是 69 字节空包；
3. 雷达与 ESC 间的电机 DUML 在 UDP 50007 ↔ CAN `0x0A2/0x0A3` 之间双向桥接，使电机 FSM 前进并让转子转起来；不桥接时电机 FSM 停在初始态，同样不出点。

含义：

- 上游的获取方式在控制面上**不是只读的**：R 的 `radar_min_client.py` 默认持续发送 `0x1E21/0x1E25/0x1E27`（并在退出时尽力发送停转帧）；Q 的 `radar_min.py` 同样发送 `flight_pos` 并桥接电机命令。
- 因此，**本项目的只读客户端只能在雷达已被外部（上游工具/人工）带入出帧状态后观察数据**；本项目不实现、不自动运行上述 gating。
- Q 称顶面内存路径“不需要 CAN”（`RD2484R/docs/REVERSE.md:115-117`）；R 的台架报告相反（`reference/blog_leommxj.txt:1191`、`CLAUDE.md:80-88`）。两者可能描述不同路径/状态，**本项目未验证，且不实现顶面路径**；预算上仍应计入 CAN（见 §4.2 U8）。

## 6. 危险、控制措施与红线

> 以下为基于上游报告与本项目调研的安全要求，不替代合格硬件/电气/射频安全评审。**本项目未执行任何上电步骤。**

### 6.1 旋转机械（首要危险）

- **证据**：博客 `reference/blog_leommxj.txt:1028`：“按 GD32 固件代码看上限为 1800 rpm。设置为 0 停转，默认上电为 60 rpm。（不装外壳要小心高速旋转，笔者第一次尝试 1800 rpm 时雷达飞出去差点把猫揍了）”。同文 1181 行：运行桥接后可观察到电机升到 900 rpm。Q bridge 默认目标 1200 rpm（`bridge/README.md:231`）。
- **控制**：
  - 按“接上 15 V 就会转”来准备；首次上电前已装好**刚性、RF 透明**（如厚聚碳酸酯/亚克力，不得用金属网/金属箔）的护罩与螺栓固定/夹紧的底座，线缆有应力消除且不会卷入转子。
  - 清除台面松散金属件、螺丝、工具、首饰、挂绳；长发/衣物/宠物远离；佩戴护目镜。
  - 任何异常振动、摩擦、异响、抬升、电流异常立即在电源侧切断 15 V，人员稍后（≥10 s）再接触。
  - **禁止在台架上指令 1800 rpm**；即使 900 rpm 也必须在完整护罩与固定下才可能安全。CAN 静默或软件退出**不是**安全停机；唯一可靠手段是从电源切断 15 V。
  - `motor-stop` 等指令与固件状态高度相关且可能失效；不得用它们替代物理断电。

### 6.2 15 V 供电、瞬态与储能

- **证据**：官方 15 V / 15 W、0–45 °C（OFFICIAL）；上游报告台架长线时 15 V 轨出现 **±20 V 尖峰**（`RD2484R/docs/OPS.md:171-178`）；同轨与无刷电机驱动共用（`docs/TROUBLESHOOT.md:56-64`）；上游在雷达 15 V 输入端并联 **2×470 µF/50 V** 后，连续 2600 s+ 无 USB 掉线（`docs/TROUBLESHOOT.md:66-83`）；Q 载板网表本身只有约 32 µF（C3 10 µF + C4 22 µF），PTC F2 为 1.5 A hold、TVS 为 SMBJ16A；博客/上游建议在采用大电容后将保险丝由 1.5 A 提到 2 A（`docs/IMPROVEMENTS.md:251-255`）。这些是上游台架结论，**本项目未复现**。
- **控制**：
  - 只用接地合规、**限流可调且已确认限流有效**的 15 V 直流电源；不得用 PC USB 口、普通充电头、随机固定适配器或“15 V USB-C PD 诱骗器”给雷达供电。
  - 具体限流设定、导线线径、保护器件选型与保险丝改动由合格硬件工程师基于实物测量决定；**本文不给出上电限流数值，也不授权改动载板**。
  - 若按上游配方使用 2×470 µF/50 V 电解电容：核对极性、耐压与安装方式，注意断电后电容储能，充分放电并等待 ≥10 s 再接触或重接；不得热插拔反复上电。
  - 导线尽量短、压接/焊接牢固并做应力消除；若电源进入限流、电压跌落、接口发热或有异味，立即切断并在原因未明前不得复电；禁止绕过或加大保险丝“硬顶着上”。
  - 注意：载板 LED2 的限流电阻接在主机侧 `+5V` 网络（网表 1572–1577 行），不是雷达 15 V 的指示灯；不要用它判断雷达供电。
  - 15 V 引脚严禁与 USB D+/D−、CAN 或 RS485 任一脚短接；CANable 类适配器的 5 V 输出端不得接到雷达（其引脚定义以适配器官方资料为准，Q `docs/CAN.md:130-148`）。

### 6.3 非标 Type-C 误接

- **风险**：同一 24-pin Type-C 座内含 15 V、USB 2.0、CAN、RS485；接普通 USB-C 线/充电器/笔记本/手机/拓展坞可能把 15 V 灌入主机，或把主机 5 V 灌入雷达 CAN/控制脚，造成设备损坏甚至起火。信号行号本身还存在 §4.1 冲突。
- **控制**：按“定制连接器”对待。线束两端贴“**15 V NON-USB — DO NOT PLUG INTO STANDARD USB-C**”；使用带键位/锁扣的专用线束；断电万用表确认 15 V–GND 不短、15 V 对其他信号不导通、CAN_H–CAN_L 不短、USB D+/D− 对 15 V/GND 不短路；插拔前断电。**未核实引脚前不接任何东西。**

### 6.4 CAN 误配置与控制误发

- **风险**：CAN 1 Mbps；错误位率（例如 SLCAN `-s6` 实为 500 kbps，见 §4.2 与 `RD2484R/docs/DEPLOY.md:403` 对比 `docs/CAN.md:235-240`、`pi/can/can-up.sh:24-27`）、终端电阻数量不对、未共地、H/L 反接或短接，都会 BUS-OFF 或损坏收发器。CAN 上可直接发送电机使能/转速/停转命令；`duml_can_tool.py` 对 `motor-speed` 数值不做上限钳制（`duml_can_tool.py:549-588,947-1036`）。
- **控制**：只使用确认支持 1 Mbps 的适配器；总线只在两端各留一个 120 Ω（三处并联 120 Ω → 40 Ω 会过载）；先只收不发（listen-only）验证遥测 `0x0A3`。注意 R 的 `duml_can_tool.py monitor`/`shell` 默认会自动回复 activation/echo/heartbeat（`duml_can_tool.py:314-431,889-923`），**不是真正的被动监听**；若做只收验证，使用 `candump`/python-can listen-only 或显式禁用 auto-callback/broadcast reply。本项目软件**完全不碰 CAN**。

### 6.5 24 GHz 射频

- 雷达通电即持续发射（24.05–24.25 GHz，EIRP <20 dBm，OFFICIAL）。护罩必须 RF 透明；不要用金属网、金属箔或含金属涂层的罩子。
- 上电期间不要直视/贴近天线口径或把面部、眼睛置于主波束内；划定净空区，远离围观者与宠物；缩短台架运行时间。上游没有提供 MPE/SAR 台架评估，本项目也未做。当地无线电/健康法规要求需另行评估（U14）。

### 6.6 网络与固件

- 上游默认 `radar_wifi` 为**开放 AP**，上层板 SSH（TCP 107）为默认 `root/root`；上层根文件系统为 initramfs，重启会丢失 `/etc` 修改（`RD2484R/docs/IMPROVEMENTS.md:272-324`）。**只在隔离实验网络使用，不暴露到不可信局域网/互联网，不用真实常用密码，不把该 AP 当普通 Wi-Fi。**
- **禁止**固件刷写/升级、bootloader 恢复实验、Flash 写入、`LD_PRELOAD` 注入、杀雷达端网络进程、或用 `apply_scanfreq.sh`/`wpa_cli reconfigure` 做“顺手优化”。Q 记录 kill 板端唯一网络进程后只能断电恢复。
- **禁止 `rmmod ath6kl_usb`**：Q 与 R 文档都记录 `wiphy->mtx` 自死锁风险（`RD2484R/docs/DEPLOY.md:154-157`、`docs/TROUBLESHOOT.md:230-258`）；R 的 `ar1021x_driver/Makefile` 的 `make load` 含 `rmmod`，**不得照搬**。这也意味着本项目不提供自动驱动安装。
- 雷达侧 AR1021x 由雷达 15 V 自供电（self-powered）；主机侧重启/卸载驱动不能复位它。若出现持续 `error -110`/描述符失败，只能**切断雷达 15 V，等待 ≥10 s** 后重上电（`RD2484R/docs/TROUBLESHOOT.md:98-126`）；不要反复捶打或热插拔。
- 上游 `radar_mem_poke.py` 用 `ptrace`/远程 `devmem` 改运行中 `app.elf` 状态（`radar_mem_poke.py:335-445`）；本项目**不读取、不改写雷达内存**，也不建议把此类研究工具用于驱动或 bring-up。

### 6.7 其他

- 通电前后注意热表面（功放/驱动器/电机）、小 SMD 装配碎屑、电源市电侧安全；保留灭火器/紧急断电通道；首次上电不得无人值守。
- 本项目文档、脚本、测试与参数**均不构成对任何具体整机的安全认证**。

## 7. 上电前必须满足的条件（current-limited bring-up prerequisites）

> 下面每一项都是**前置门槛**，不是建议；任一未满足即不得进入 S1（首次通电）。**当前状态：全部未满足（无实物、无授权）。**

- [ ] **人员与授权**：指定合格硬件负责人现场执行；已获得设备所有者明确的书面/口头现场授权；双人在场，一人可立即切断电源。本仓库文档不代替该授权。
- [ ] **实物身份**：确认整机为 **RD2484R**（非 RD2484B，非仅一块裸板），包含完整匹配的上/下两层、转子、线圈与机械件、连接器；记录铭牌、序列号、来历、是否有维修/进水/拆焊痕迹并拍照。
- [ ] **引脚冲突已解决**：在**完全断电**状态下，以雷达实物插头（或已知良好原厂线束）测得逐脚通断表，形成 A/B 行对照并双人复核、拍照存档；明确 USB D+/D−、CAN_H/CAN_L、+15 V、GND 与空脚。未解决：停，不做线束。
- [ ] **专用线束/转接板**：只按已核实的引脚表制作；带键位、醒目标签、应力消除；已断电复核：+15 V 对 GND 不短路、+15 V 对 USB/CAN 不导通、CAN_H 对 CAN_L 不短路、USB D+/D− 对电源/地不短路。不得使用普通 USB-C 线。
- [ ] **机械防护**：刚性、RF 透明护罩已安装并固定；底座螺栓固定/夹紧；线缆走向不会卷入转子；转子可用手（断电）自由转动、无刮擦。护罩上无金属网/金属箔。
- [ ] **供电**：接地合规的限流 15 V 直流电源；已按电源手册确认 15.0 V 设置与限流保护有效；电源线短而牢固；**绝不通过 PC USB 供电**。具体限流值由负责工程师确定并记录在台架记录中。
- [ ] **母线储能（按上游配方）**：若采用 2×470 µF/50 V 电解电容，极性/耐压/焊接与应力消除已核对，具备放电等待流程（≥10 s）；如不采用，应在台架记录中说明风险接受，不得声称使用了完整上游配方。
- [ ] **操作环境**：绝缘、干燥、无易燃物台面；护目镜、绝缘工具、灭火器就位；明确净空区；人员、宠物远离；手机/水杯移开；不在无人值守时通电。
- [ ] **射频隔离**：实验网与外界隔离；不把 `radar_wifi`/SSH 暴露到不可信网络。
- [ ] **停机流程**：全员知道异常时立刻切断电源侧 15 V、等待 ≥10 s 再接近；“CAN 沉默/软件退出”不算停机。
- [ ] **软件/固件边界**：不刷固件、不改雷达配置、不自动安装/卸载内核驱动、不运行来源不明的主动控制脚本；只读软件（如使用）不得是唯一停机手段。
- [ ] **基线记录**：记录室温、电源型号/设置/限流、线束照片、通断表、人员与时间；台架记录随结果归档。

## 8. 分阶段硬件验证计划（仅在购买并满足 §7 后执行）

> 阶段门槛式推进：前一阶段未通过不进入下一阶段。以下所有阶段当前状态均为 **BLOCKED（无实物、未执行）**；写入计划不代表已验证。

| 阶段 | 目标 | 操作要点 | 通过门槛（退出条件） | 当前状态 |
|---|---|---|---|---|
| **S0 断电检查** | 解决引脚冲突、确认机械完整 | 不接电源、不接 USB；拍照记录铭牌/连接器/上下层；手工轻转检查转子；万用表通断/阻值：逐脚测插头并填 A/B 表；测 +15 V/GND、CAN_H/CAN_L、USB 对电源/地无短路；检查护罩/夹具安装 | 引脚表双人复核签字；无短路；机械无刮擦；护罩/夹具合格 | **BLOCKED** |
| **S1 仅供电（不接数据线）** | 验证供电、观察自转与异常 | 护罩/底座已装；限流 15 V 电源先断开；接入 +15 V/GND（及按配方之输入电容）；人员退到净空区外再通电；**假设通电即自转**；监控电源电流/限流、异味、烟雾、异常振动/摩擦/抬升 | 限流不触发、无过热/异味/异常噪声/位移，转速稳定；若异常：切断电源，不得复电，先查原因 | **BLOCKED** |
| **S2 USB 枚举** | 确认雷达侧 AR1021x 可枚举 | 断电后只接已核实的 USB D+/D−/GND 到隔离的 Linux 主机；用主机已有工具观察 `lsusb`/`dmesg`：`0cf3:1022` 与 `ar6004 hw 3.0 ...` 横幅；不安装/不卸载驱动，不刷固件；遇 `-110`/描述符错误：切雷达 15 V、等 ≥10 s 再试 | 枚举成功且无持续 `-110`/描述符错误；记录固件横幅与 USB 描述符 | **BLOCKED** |
| **S3 仅被动 Wi-Fi 链路** | 确认 AP 关联与网络可达 | 在主机 AR1021x 上按上游配方起 AP `radar_wifi`（5 GHz ch48、802.11a legacy、开放、`ap_max_inactivity=600`）；确认雷达 STA 关联、主机 `192.168.8.1/24` 可 ping `192.168.8.2`；不写雷达 Flash、不改板端配置、不刷固件；不做 `iw` 高频轮询 | 关联稳定、ping 通、SSH 端口可达（仅探测，不修改）；记录 `iw`/hostapd 状态 | **BLOCKED** |
| **S4 CAN 只收** | 确认 CAN 物理层与遥测 | 断电后只接 CAN_H/CAN_L/GND 到已确认支持 1 Mbps 的适配器（共地、两端各一个 120 Ω、线短）；先确保电机使能/转速等发送路径关闭；以 listen-only 监听 `0x0A3`；检查错误计数与 `0x1E0F`/`0x1E0B` 等遥测（字段以上游解码为参考）；**不发送任何 CAN 帧** | 总线 ERROR-ACTIVE、无 BUS-OFF、可解码 `0x0A3` 遥测；若不通过：停，不发送 | **BLOCKED** |
| **S5 外部完整链路（上游工具，受控）** | 让雷达进入出帧状态并抓取原始帧（可选、非本项目软件） | 仅在 S0–S4 通过、护罩/夹具/停机方案就绪、负责人签字后，由负责人运行**上游既有受控方案**（AP + `flight_pos` + CAN 电机桥接）；全程在护罩内，目标转速保守，人员可随时断电；同时用抓包/只读 http 工具保存原始 40204 数据 | 0x00F0 原始帧可抓取；记录转速、原始帧、校验情况；任何异常立即断电 | **BLOCKED**（且非本项目交付软件功能） |
| **S6 本项目只读在线接入** | 验证本项目 `hardware_udp` / `hardware_bridge` 客户端的在线表现 | 在 S5 已产出数据的同一隔离网络/桥板上：a) `hardware_udp` 被动监听 `0.0.0.0:40204`；或 b) `hardware_bridge` 连接 T40R 桥 `IP:46000`，仅发 HEARTBEAT。抓包核对：a) 本机不发任何包；b) 仅 TCP 握手与 T40R HEARTBEAT（无 `0x40 CMD`、无 CAN/RPM 写入）；检查帧解析/状态/超时行为 | 收到并解析 `0x00F0`，`source_kind=LIVE_READ_ONLY`，序号/校验/缺口计数合理；抓包证明无控制/电机写入；无崩溃/无内存增长异常；记录桥板/固件版本与局限 | **BLOCKED** |

**共性停止条件**：冒烟、焦味、异常声响、明显振动/位移、护罩松动、线缆卷入、电源进入限流、电压跌落、接头发热、雷达失联且原因不明——立即在电源侧切断 15 V，等待 ≥10 s，人员勿碰；未经根因分析与负责人复签不得复电。

## 9. 当前软件能力边界

> 面向本仓库的硬件相关边界；软件架构与安装见项目 README 及 [feasibility_report.md](feasibility_report.md)。状态反映代码意图与能力范围；**所有在线模式在实物上均为 UNVERIFIED**。

### 9.1 做（只读/离线）

| 能力 | 状态 | 行为与限制 |
|---|---|---|
| 离线解析真实 `0x00F0`（DUML v2 + 19 B 头 + N×12 B 记录） | **IMPLEMENTED**；夹具数据级 **LOCAL-VERIFIED（TESTED）** | C++20 核心库校验外层 CRC8/CRC16、内层两层 sum8、长度与字段范围；60 帧真实夹具回归；详细统计见 §10 与 [upstream_research.md](upstream_research.md) |
| 离线回放/录制（夹具、rosbag2） | **IMPLEMENTED**（验证记录见测试报告） | 无硬件即可运行；真实夹具属 `RECORDED_REAL`，合成数据必须带 `SIMULATION` 标识，不混淆 |
| 无硬件仿真 | **SIMULATED** | 合成点云与故障注入；不依赖也不代表真实雷达 |
| RViz2 / PointCloud2 / MarkerArray / 状态诊断 | **IMPLEMENTED**（仿真/回放验证；见测试报告） | 只发布标准 ROS 2 消息；类别/置信度限制见 [upstream_research.md](upstream_research.md) §6 |
| 直接监听 UDP 40204（`hardware_udp` 模式） | **IMPLEMENTED / UNVERIFIED（硬件）** | 被动 `bind` 并只接收；**不向雷达发送任何包**；仅解析 `0x00F0`（其他 msg_id 忽略并计数）；不会触发雷达出帧，只观察外部已激活的数据流 |
| T40R 桥只读客户端（`hardware_bridge` 模式） | **IMPLEMENTED / UNVERIFIED（硬件）** | 连接上游桥板 TCP 46000；解析 HELLO/HEARTBEAT/STATUS/RADAR_UDP；**只发送 `HEARTBEAT(0x02)`** 保活，**绝不发送 `CMD(0x40)`、CAN、RPM、电机使能/停转**。注意：上游桥同一时刻只服务一个客户端，新连接会踢掉现有客户端（如上游 `t40_gui.py`）；心跳是发给桥板的 T40R 保活，不是雷达控制命令 |

### 9.2 不做（明确不在范围内）

- **不发**电机使能/禁能/转速/停转/位置/PWM 等任何电机或 ESC 指令；
- **不写** CAN，不实现任何 CAN 发送路径；也不把 CAN 采集/桥接做成驱动功能；
- **不向** UDP 50007 或雷达 40204 发送控制/心跳/门控报文；不实现 `flight_pos`/`flight_ctrl`/`time_sync`/`1E21/1E22/...` 注入；
- **不发送** T40R `CMD(0x40)`：不设置 RPM、不停转、不使能/禁能电机、不发 `RAW_CAN`/`RAW_DUML`、不改 `SET_STREAM`；
- **不读取、不写入、不 poke** 雷达内存；不通过 SSH 登录雷达，不部署 `radar_streamer` 或任何二进制；
- **不刷写**固件、不升级/降级、不做 bootloader/恢复实验、不修改雷达 Flash 或运行中配置；
- **不自动安装、编译、加载或卸载**任何内核驱动（包括上游 `ath6kl` 补丁驱动）；不提供 `AR1021x` 固件文件；
- **不解码** `0x1E61`（仅识别并忽略）、`0x1E62/0x1E32`、`0x1EFD`、CAN/DUML v1；不使用 UDP 9876/9877 顶面/侧面内存流；不实现顶面热力图；
- **不做** `apply_scanfreq.sh`、`LD_PRELOAD`、杀板端进程或其它侵入式运维。

### 9.3 使用前提醒

- 默认模式是仿真/离线；任何硬件模式（`hardware_bridge` / `hardware_udp`）必须显式选择，且需要按 §7 完成实物侧准备。
- 不要试图用本项目的只读客户端做“首次点亮”：它不会建立 AP、不发 `flight_pos`、不桥接 CAN、不驱动电机，冷机不会有 0x00F0。
- 任何在线模式失败（没有帧、校验拒绝、超时）先检查上游链路/外部 gating 与网络，不要通过加发控制报文“试试看”。

## 10. 离线真实夹具复核摘要（非实物验证）

对 Q 仓库 `bridge/android/app/src/test/resources/frames.bin`（及本项目未修改副本 `test/data/qiaoen_real_0x00f0_frames.bin`）的独立只读解析结果如下（2026-12-28 复核）：

- **来源**：上游作者从自有真实硬件私有 pcap（`captures/collect_run1/06_pcap0.pcap`）中抽取的前 60 个有效 `0x00F0` UDP 负载；pcap 本身未公开。夹具为真实抓包这一点属**上游陈述**；字节内容的协议自洽性经本项目独立验证。
- **SHA-256**：`frames.bin` = `b25de0c97d16fca45dded0016f32d4e036d9330a58a1de1803f211d55692081a`（188,136 B，与上游原件一致）；`expected.txt` = `fde3251753ad870105ce467ceea97577b6aad63e0cc6b766e70b3c897a1fed85`（3,929 B）。许可证 MIT，详见 `THIRD_PARTY_NOTICES.md`。
- **结构**：60 个 `[u32 LE length][UDP payload]`；负载长 2808–3420 B；60/60 外层 DUML v2 头 CRC8、尾 CRC16、`total_len` 自洽且 `msg_id=0x00F0`；内层 magic `03 10 07` 均在负载偏移 27；60/60 两层 sum8 校验通过；序号 37960–38019 连续。
- **点数**：每帧 230–281 条记录，中位 255，均值 256.97，合计 15,418 点。
- **字段范围**：方位 1.031–5.204 rad（59.07°–298.17°；178 个不同 c0 值；约 121° 无数据）；俯仰 −1.0342…+0.9208 rad（107 个不同 c1 值）；斜距 1.308–62.691 m；c3 28–6978（中位 106）；c4 4–652（中位 34）；c5 7610–39863 µs（中位 23012；60 帧内均单调不减）；头时间戳 A = 1,919,895,359…1,922,779,228 µs，B = 1,916,966,827…1,919,851,228 µs，B−A ≈ −2.929…−2.927 s。
- **c5 回归转速**：60 帧范围 1235.52–1235.63 rpm（均值 1235.56），与 `expected.txt` 一致；这是单帧斜率估计，**不是** CAN 实测转速，也不能替代标定。
- **边界**：夹具不含安装零位、手性标定、地面真值、类别、置信度或绝对时间；`expected.txt` 由上游自己的 Python 解码器生成，非独立真值，但本项目独立解析确认其 60 行均与夹具首点字段一致。完整细节、上游脚注与矛盾见 [upstream_research.md](upstream_research.md)。

> 口径更正：`feasibility_report.md` 曾写“每帧 230–272 点”；按夹具逐帧复核实际为 **230–281 点**（序号 37990、37993 两帧为 281 点）。本报告与 [upstream_research.md](upstream_research.md) 使用 230–281；主报告该两处表述待同步更正。

## 11. 未决问题与参考

**仍阻塞硬件结论的关键未决项**：§4.1 引脚冲突；U3 供电峰值/容差；U4–U6 主机射频/驱动/固件/CAN 适配器选型；U7 电机安全停机；U8 顶面是否真的不依赖 CAN；U9–U11 几何、幅度与时钟语义；U15 固件版本依赖。硬件结论在所有在线验证完成前保持 **UNVERIFIED**。

**主要参考（均为 2026-12-28 访问/核对）**：

- DJI Agras T40/T20P 飞行手册 v1.4（FAA 公开副本：<https://downloads.regulations.gov/FAA-2024-0241-0001/attachment_5.pdf>）；DJI T40 规格页：<https://www.dji.com/t40/specs>
- FCC ID 索引：<https://fccid.io/SS3RD2484R2111>；FCC insights：<https://www.fccinsights.com/sz-dji-technology-co-ltd/SS3-RD2484R2111>
- `leommxj/dji-agras-radar`（commit `45f38c1b5d0649c9d0f9f5d35ac556be0f49e8b8`）：<https://github.com/leommxj/dji-agras-radar>；作者博客：<https://www.leommxj.com/2026/04/20/dji-t40-RD2484R-radar-reverse-engineering/>
- `qiaoen_python/RD2484R`（commit `97deb071503e619d7f9c81a08d4ce0da5e77aef9`）：<https://gitcode.com/qiaoen_python/RD2484R>
- 本项目调研笔记（工作区文件，不随仓库交付）：`research/notes/hardware_budget.md`、`research/notes/rd2484r_protocol.md`、`research/notes/leommxj_protocol.md`；本仓库内可复核的原始依据是 `research/upstream/` 下两个克隆（见 [upstream_research.md](upstream_research.md) 的逐文件引用）
- 硬件/价格来源与采购清单：[procurement_checklist.md](procurement_checklist.md)

**最终声明：截至本文件整理时，本项目未持有 RD2484R 实物、未上电、未接线、未刷固件、未采购；本文不授权采购、不授权上电、不授权制作线束。**
