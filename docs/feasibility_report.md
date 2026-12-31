# DJI Agras T40 RD2484R ROS 2 项目技术可行性报告

> 阶段：阶段 2（技术可行性结论）  
> 日期：2026-12-28（Asia/Shanghai）  
> 目标环境：Debian 13 Trixie / amd64 / C++20 / ROS 2 Lyrical Luth  
> 证据范围：公开资料、两个上游仓库源码与文档、上游随仓库发布的真实抓包夹具；**本项目未持有或操作 RD2484R 实物**。  
> 口径：严格区分官方资料、上游作者实测报告、本项目对原始数据的独立复核、以及未验证事项。

## 0. 执行摘要

**项目可行，但必须把“离线/仿真”和“真实硬件在线接入”分开交付、分开标注。**

1. **离线真实数据解析：可行，且现在就能实际验证。** `qiaoen_python/RD2484R` 仓库公开了 60 帧从真实 pcap 抽取的 `0x00F0` UDP 负载（`frames.bin`，15,418 个点）及期望值。本项目已独立解析该夹具，帧封装、字段、校验和与几何分布自洽；C++20 解码器和 GoogleTest 将以它做回归。
2. **无硬件仿真、ROS 2 标准消息、RViz2 360° 可视化、rosbag2 录制回放：可行。** 全部可以在未购买 RD2484R 的情况下开发和自动测试。仿真数据必须带 `simulated=true` / `SIMULATION` 标识，不得与真实抓包混淆。
3. **真实硬件在线接入：接口有明确候选，但尚未达到“可安全上电”的验证等级。** 物理接口、补丁内核驱动、无线 AP、CAN、私有 UDP 协议均来自逆向研究；连接器引脚存在两份上游材料互相矛盾。本项目仅提供只读、显式启用、**未在实物上验证**的在线传输实现，不实现电机控制、固件刷写或雷达内存修改。
4. **ROS 2 Lyrical 在 Debian 13 上为官方 Tier 3 支持，需源码构建。** 截至 2026-12-28，官方 Trixie apt 源只有构建工具/colcon/rosdep/ros2-apt-source 等 78 个包，没有 `ros-lyrical-*` 核心二进制包。Ubuntu 26.04 Resolute（Tier 1）有官方二进制源与官方 Docker 镜像，可作为 CI/构建验证环境，但**不擅自替换目标操作系统**。
5. **1000 元预算不足以稳妥购入已验证的完整雷达总成及接口配件。** 公开新件雷达单项报价约 ¥1,175；复用现有 x86 主机的新件方案约 ¥1,870。只有“极低价二手/故障件 + 自有主机/电源 + 自行改装”才可能低于 ¥1,000，但不可复现、风险高。
6. **安全结论：当前只做离线/仿真软件与文档。** 上游报告称上电后电机可能自行旋转（默认约 60 rpm，数据模式常见 900 rpm，固件参数上限 1800 rpm），并存在 15 V 瞬态、非标 Type-C、开放 `radar_wifi` 与默认 root 登录等风险。在引脚、供电、防护和停机方案验证前，不得按本项目文档给实物上电。

## 1. 研究方法与证据基线

### 1.1 一手材料

| 材料 | 版本/日期 | 本次处理 |
|---|---|---|
| [leommxj/dji-agras-radar](https://github.com/leommxj/dji-agras-radar) | `main`，commit `45f38c1b5d0649c9d0f9f5d35ac556be0f49e8b8`，2026-04-22 | 完整克隆；阅读 README、补丁驱动、`radar_client` 源码与全部协议/逆向笔记；未执行任何上游主动控制脚本 |
| [qiaoen_python/RD2484R](https://gitcode.com/qiaoen_python/RD2484R) | `master`，commit `97deb071503e619d7f9c81a08d4ce0da5e77aef9`，2026-12-17 | 完整克隆；阅读 README、`docs/`、`bridge/`、`board/`、`hardware/`、Android 解码器与真实夹具；仅只读分析 |
| DJI Agras T40/T20P 飞行手册、DJI 官方规格页、FCC 记录 | v1.4 等；FCC ID `SS3-RD2484R2111` | 核对型号、频段、EIRP、供电、量程、温度等官方指标 |
| ROS 2 官方文档（Lyrical） | 2026-12-28 访问 | Lyrical 发布与支持周期、平台等级、Debian 13 源码构建、最低语言要求 |
| `ros/rosdistro` lyrical 分发文件、`packages.ros.org` trixie 索引、`ros2-apt-source` 1.3.0、Docker Hub 标签 | 2026-12-28 访问 | 核对二进制包/源码构建、官方镜像与 Debian 13 发布平台状态 |

详细逐文件研究笔记保存在 `research/notes/`（本仓库之外的研究工作区，不随交付包发布）。

### 1.2 证据分级

- **[OFFICIAL]**：DJI 手册/规格页、FCC 记录、ROS 官方文档。
- **[UPSTREAM-REPORTED]**：上游作者基于其自有硬件和固件给出的结论；本项目未在实物复现。
- **[LOCAL-VERIFIED]**：本项目对上游公开的原始文件独立解析/计算后确认；验证的是文件内容与算法，不是物理硬件。
- **[UNVERIFIED]**：缺少一手证据或仅二手资料。
- **[CONFLICT]**：上游材料自相矛盾。

## 2. 已有开源成果

### 2.1 `leommxj/dji-agras-radar`

最早公开的 RD2484R 逆向工程代码库，核心贡献：

- **主机侧 AR1021x Wi-Fi 驱动补丁**（`ar1021x_driver/`）：向 `ath6kl` 增加 USB ID `0cf3:1022`；修正 AR1021x 在 AP 模式下 `wmi_connect_event` 的 `phymode`/`aid` 字段顺序、USB 流控/HTC credit，以及 USB 移除路径 `wiphy->mtx` 自死锁。README 声明测试环境为 Ubuntu 24.04、内核 `6.17.0-20-generic`。
- **UDP/CAN 协议逆向**（`radar_client/radar_link_protocols.md`、`re_notes.md`、`DUML_V1_Protocol.md`）：整理 UDP 40204 的 V2 通道（`0x1E61` 感知、`0x00F0` 黑盒/点云）与 UDP 50007 的 V1 通道（飞控状态、控制、避障结果）；CAN 为 1 Mbps、DUML v1 封装，主机发送 ID `0x0A2`、ESC 上报 `0x0A3`。
- **主动实验工具**：`radar_min_client.py` 模拟飞控下发 `0x1E21/0x1E25/0x1E27` 等并桥接 CAN；`radar_mem_poke.py` 用 `ptrace` 读写 `app.elf` 内存；`radar_streamer` 在目标 Zynq 上经 `/proc/PID/mem` 读取内部数组，UDP 9876 输出顶面热力图，UDP 9877 输出侧面 OMNI 扇区快照。
- **限制**：仓库没有可离线复现的真实抓包/测试夹具；主动脚本默认会发送控制报文并驱动电机；内核驱动和内存地址绑定特定内核/固件；作者自述部分协议结论“可能且大概率存在错误”。

### 2.2 `qiaoen_python/RD2484R`

在 leommxj 工作基础上继续推进的数据链路与逆向资料库：

- 扩展 AR1021x 驱动移植、Pi 侧 AP/看门狗、USB 断连处理；给出 Raspberry Pi 3B 以及 `Pi 5 8GB + Debian 13 Trixie（内核 6.18.65+rpt-rpi-2712）` 的运行记录。
- **区分顶面与侧面**：顶面 4×4 阵列固定于旋转轴上（上视高度/热力图，内存直读）；侧面 12×6 阵列随电机旋转产生 360° 水平感知，CAN→ESC→电机与编码器反馈是侧面原始数据可用的必要条件。
- **`0x00F0` 记录结构（2026-11-10 第二轮）**：19 字节头 + N×12 字节记录，不分片，无 CRC32；由固件反汇编、源数组内存快照与 3665 帧逐帧校验支持（上游报告）。6 个 `u16` 依次为方位 mrad、`(el+2π)` mrad、距离 mm、两个幅度类原始量、帧内 µs 时间偏移。
- **公开真实夹具**：`bridge/android/app/src/test/resources/frames.bin`（60 帧真实 `0x00F0` UDP 负载，来源为上游私有 pcap）+ `expected.txt`，用于 Python 与 Android Kotlin 解码器对拍；测试位于 `RadarDecoderTest.kt`。
- **桥接与可视化**：`bridge/t40_bridge.py` 在独立 XCZU3EG/FZ3B 板卡上把 CAN 与雷达 UDP 转成 TCP 46000 自定义协议（`T40R` 24 字节头 + payload + CRC32）；`t40_cloud_view.py` 与 Android App 能将 `0x00F0` 解成侧向点云（一帧一圈），并在界面显示帧率、点数、校验和、反推转速、板卡状态、量程/阈值等。
- **未解/矛盾**：连接器行号定义与插件图冲突；`0x1E61` 头部大多未解码、没有时间戳；`0x00F0` 的 `c3/c4` 物理名称未定；`c2` 在 65.536 m 回绕存在歧义；真实采集的方位仅覆盖 59.1°–298.2°，121° 无数据扇区原因未知；顶面 9876 与侧面 OMNI 9877 数据流无自动测试。

### 2.3 两仓库关键结论对照

| 问题 | leommxj 早期结论 | qiaoen 后续结论 | 本项目采用 |
|---|---|---|---|
| `0x00F0` 是否分片、有无 CRC32 | 标为分片 + 尾 CRC32（低置信） | 实测每帧完整、无 CRC32；19+12N，头/记录 `sum8` 校验，3665 帧通过 | 采用可验证的 19+12N 结构；真实夹具 60 帧回归 |
| `0x00F0` 字段语义 | 基本未解码 | 反汇编 + 内存快照 + 数据统计给出 az/el/range/c3/c4/c5 | 采用，但保留物理名称/回绕/零位等未决说明 |
| 数据速率 | cap1：`1E61` 约 2.9 帧/s | 905 rpm 下 `0x00F0` 15.36 帧/s、`1E61` 31.84 帧/s | 不作为软件常数；只测软件吞吐/配置速率，文档并列两套上游报告 |
| 侧向点云路径 | 依赖 `1E61` 或内存流 9877 | `0x00F0` 经 UDP 40204 可直接给出完整一帧一圈原始点云；`1E61` 稀疏低频 | 真实数据首选 `0x00F0`；`1E61` 仅 RESEARCHED / 后续工作 |
| 顶面与 CAN | 未明确 | 顶面内存热力图无需 CAN；侧面原始数据需 CAN/编码器反馈 | 侧向路线以 CAN 旋转为前提；顶面流不纳入首版 |

## 3. 硬件架构、接口与数据链路

### 3.1 已验证、上游报告与未知项

| 项目 | 结论 | 等级 |
|---|---|---|
| 型号/射频/供电/温度 | RD2484R 有源相控阵全向雷达；24.05–24.25 GHz；EIRP <20 dBm；DC 15 V、15 W；0–45 °C；FCC ID `SS3-RD2484R2111` | OFFICIAL |
| 官方能力指标 | 水平 1.5–50 m、360°、±45°；上方 1.5–30 m、FOV 45°；地形跟随坡度 30° | OFFICIAL |
| 上层 Digital | Zynq XC7Z020、AFE5401、W25Q512JV；固定 4×4 顶面阵列、12×6 侧面阵列；由线圈从下层取电；`app.elf` 运行于其 Linux，IP 192.168.8.2，SSH TCP 107 | UPSTREAM-REPORTED（芯片/阵列标识来自拆解博客，本项目未见实物） |
| 下层 ESC | GD32F305RCT7、MP6536 电机驱动、AR1021x USB Wi-Fi、CAN 收发器；非标 Type-C 暴露 15 V/GND、USB D+/D−、CAN、RS485；上下层通过 Wi-Fi（5 GHz ch48/5240 MHz）通信 | UPSTREAM-REPORTED；USB ID `0cf3:1022` 与 AR6004 hw3.0 横幅出现在共享原始 USB 日志 |
| 连接器引脚 | +15 V 四角 VBUS 与 GND 一致；CAN 与 USB 的行号/极性在两份上游材料中冲突（博客 B2/B3、B6/B7 vs 网表 A2/A3、A6/A7） | CONFLICT / UNVERIFIED；**验证前禁止上电或制作线束** |
| 主机 Wi-Fi | 主机侧需额外一块 AR1021x 作 AP `radar_wifi`，并加载补丁 `ath6kl` 与 hw3.0 固件；主机/雷达 IP 192.168.8.1 / 192.168.8.2 | UPSTREAM-REPORTED；无实物验证 |
| CAN | 1 Mbps、标准帧；ESC 发送 ID `0x0A3`，主机发送 `0x0A2`；DUML v1 | 上游代码/报告；原始 CAN 抓包未公开 |
| 电机行为 | 上电可能默认低速自转；数据模式常见 900 rpm，固件参数上限 1800 rpm | UPSTREAM-REPORTED；必须按“随时会转”防护 |
| 供电瞬态 | 15 V 电压容差、启动/电机峰值电流未知；上游报告长线出现 ±20 V 瞬态，输入端并联 2×470 µF/50 V 后 USB 掉线消失 | 15 V/15 W OFFICIAL；瞬态/电容效果 UPSTREAM-REPORTED |

### 3.2 四条不可混淆的数据路径

```text
                    ┌────────────────────────────────────────────────────┐
                    │ 上层 Digital (ZYNQ) app.elf                         │
                    │ 顶面固定 4×4 array      侧面旋转 12×6 array          │
                    └───────┬─────────────────────┬──────────────────────┘
                            │                     │
    radar_streamer top      │                     │  0x00F0 点云（V2, UDP 40204, 一圈一帧）
    UDP 9876 / 内存直读      │                     │  0x1E61 感知（V2, UDP 40204, 稀疏候选点）
    (32×64 热力图+峰值)      │                     │  0x1E62/0x1E32（V1, UDP 50007, 避障摘要）
                            ▼                     ▼
                      顶面研究视图            主机 / T40R 桥接（TCP 46000）
```

1. **`0x00F0` 黑盒/点云（首版真实数据源）**：雷达→主机 UDP 40204；外层 DUML V2，内层 19 B 头 + N×12 B 记录；≥900 rpm 时上游实测一圈一帧，每帧约 230–281 个侧向点。**这是社区逆向格式，不是 DJI 官方开放协议。**
2. **`0x1E61` 感知（仅研究记录，首版不解码）**：UDP 40204；外层 DUML V2，69 B 头（大部分未解）+ N×16 B `<u16 id, f32 x, f32 y, f32 z, u16 metric>`，来自侧面阵列；按子类型（0 ground / 1 wire / 2 pcla obstacle candidates）命名，但仅为固件内部命名，且与 `0x00F0` 约差 180° 方位，不能直接当作语义分类真值。
3. **`radar_streamer side` UDP 9877（未来）**：32 B 头 + 360×160 B 原始扇区 + 250×12 B `body_xyz`，来自目标进程内存直读，绑定特定固件地址，首版不实现。
4. **`radar_streamer top` UDP 9876（未来）**：32×64 f32 热力图（0.73 m/行、0.2296 m/列；列是“固定高度假设下的多普勒横向”，**不是真实方位角**）+ 548 B 未完全解码快照 + 168 B 峰值表（其中 +0x6C 高度较可信）；不可混入侧向 360° 点云。

### 3.3 真实 `0x00F0` 夹具独立复核

对 `RD2484R/bridge/android/app/src/test/resources/frames.bin`（SHA-256 `b25de0c97d16fca45dded0016f32d4e036d9330a58a1de1803f211d55692081a`）独立解析：

- 60 个长度前缀 UDP 负载；外层均为 DUML V2、`msg_id=0x00F0`，内层魔数 `03 10 07` 在偏移 27；帧序号 37960–38019 连续；60/60 记录校验和通过。
- 共 15,418 个点，每帧 230–281 点；方位 1.031–5.204 rad（59.1°–298.2°，121° 无数据区）；俯仰 −1.034…+0.921 rad；斜距 1.308–62.691 m；`c3` 28–6978；`c4` 4–652；`c5` 7610–39863 µs。
- 数据没有安装零位、地面真值、类别标签或置信度；本项目不会从这些数据推断或伪造这些信息。

## 4. 协议结论到 ROS 2 消息映射

用户给出的三个消息是草案；研究后按真实数据源能力调整字段并加入缺失标记。

| 拟议字段 | 实证结论 | 本项目处理 |
|---|---|---|
| `range` | `0x00F0.c2` 为斜距，整数 mm；u16 上限 65.535 m；65.536 m 回绕规则未明 | 米制 `float32`；默认有效范围 `(0, 65.535]` m；文档说明回绕歧义 |
| `azimuth` | `0x00F0.c0` 为 mrad；真实夹具仅覆盖 59°–298°；零位、手性、安装偏置未经真值标定 | rad 制，统一到 `[-π,π)`；车身/传感器系绕 +z 逆时针为正；提供 `azimuth_offset_rad` 参数，默认 0 |
| `elevation` | `c1=(el+2π)×1000`，`el` 以水平面为 0；实测均在 ±π/2 内 | `el = c1/1000 − 6.28319` rad；越界帧拒绝 |
| `confidence` | 两仓库均无经验证的检测置信度；`c3/c4` 是未标定幅度类原始量 | `has_confidence=false`，`confidence=NaN`；仅模拟帧允许带合成的 `[0,1]` 置信度并强制 `simulated=true` |
| `intensity` | `0x00F0.c3` 是固件幅度源 `float/100` 后的量化值；`c4` 为次级幅度，是否为 SNR 未定 | `intensity=c3` 原值（未校准），`has_intensity=true`；`secondary_metric=c4`；不标称 dBm/RCS/SNR |
| `label` | `0x00F0` 没有类别；`1E61` 子类型只是固件点类型/候选阶段 | 增加 `label_known`；`0x00F0` 固定 `UNCLASSIFIED` 且 `label_known=false`；模拟帧可含四类以测试可视化区分 |
| 时间戳 | `0x00F0` 含两条 32 位 µs 计数（两个时钟域，相差约 2.9 s）与帧内 µs 偏移 `c5`（65.536 ms 回绕）；无绝对时间 | ROS `header.stamp` 用节点接收时刻（`now()`）；保留 `source_seq`、`source_time_us`（c5）；`RadarStatus` 提供 `data_age_ms`；`RadarFrame` 内部保留两条头时间戳 |
| 三维 XYZ | `0x00F0` 的 az/el/range 足以导出 XYZ：`x=r·cos(el)·cos(az), y=r·cos(el)·sin(az), z=r·sin(el)`；上游某逆向笔记把 sin/cos 写反，但其运行代码、Kotlin 测试与高度分布都支持该式 | 仅当 `has_cartesian=true` 时由 `/dji_radar/points` 发布 PointCloud2；坐标系 `rd2484r_link`（FLU：+x 前、+y 左、+z 上）；硬件安装偏置未标定 |
| 状态/丢包 | T40R 有 TCP 帧序号，`0x00F0` 有 16 位帧序号；UDP 本身不可靠；套接字就绪 ≠ 雷达有有效数据 | 明确区分 `connected`、`data_valid`、`packet_count`、`dropped_packets`（推断序号缺口）、`rejected_packets`、`ignored_packets`、`observed_azimuth_bins/azimuth_bin_count`、`data_age_ms`、`source_kind`、`simulated` 与 `status_message` |

**真实数据源设计结论：** 首版不实现 `0x1E61`、顶面热力图或雷达控制；真实链路由 `DjiV2 + 0x00F0` 支撑，并保留全部原始字段与单位不确定性说明。

## 5. 软件依赖与 Debian 13 / ROS 2 兼容性

### 5.1 官方平台事实（2026-12-28 核实）

- **ROS 2 Lyrical Luth** 于 2026-05 发布，为 LTS，支持到 2031-05；最低语言要求 C++20、C17、Python 3.12–3.14。
- 官方 *Lyrical Luth Supported Platforms* 将 **Debian Trixie (13) amd64 列为 Tier 3**，平台支持到 2028-08-09；文档写明 Tier 3 平台必须从源码构建（`To use ROS Lyrical on any Tier 3 platform, you must build ROS Lyrical from source`）。推荐依赖水位包括 CMake 3.31.6、Python 3.13.5、Qt 6.8.2、PCL 1.15.0、Ogre 1.12.10。
- 官方 `lyrical/distribution.yaml` 的 `release_platforms.debian` 已列 `trixie`，说明构建/发布体系已纳入 Debian 13；但这**不等于**当前 apt 仓库已经有完整可用二进制。
- 本项目直接查询 `http://packages.ros.org/ros2/ubuntu/dists/trixie/main/binary-amd64/Packages.gz`（2026-12-28）：共 78 个包，包含 `ros-dev-tools`、`python3-colcon-common-extensions`、`python3-rosdep`、`ros2-apt-source` 等，**没有 `ros-lyrical-rviz2`、`ros-lyrical-rosbag2`、`ros-lyrical-rclcpp`、`ros-lyrical-ros-base` 等核心包**。因此 Debian 13 上 `apt install ros-lyrical-desktop` 目前不可用。
- REP 2000 对 **Tier 3** 的定义是：开发团队不运行单元测试套件，也不在该平台执行其他测试；因此“Debian 13 可源码构建”不等于官方已保证桌面/Qt 组件质量。
- Docker Hub 存在官方镜像标签 `ros:lyrical`、`ros:lyrical-ros-base`、`osrf/ros:lyrical-desktop`、`osrf/ros:lyrical-desktop-full`，其容器基础为 Ubuntu 26.04 Resolute。它们适合作为 CI 中的 Lyrical 编译/测试环境，但不是 Debian 13 本机环境的证明。
- 用户态发行渠道 **RoboStack `robostack-lyrical`** 提供 `ros-lyrical-desktop 0.13.0` 等 Linux x86-64 构建（声明 `__glibc >=2.28`），可作为 Debian 13 上免 sudo 的 Lyrical 验证环境；但观察到的构建版本略滞后于上游（rviz2 15.3.1、rosbag2 0.33.4、rclcpp 32.0.4 对应上游 15.3.3、0.33.6、32.0.8），且其 Python 为 3.12/3.14 而非系统 3.13。**最终实际结果（2026-12-31）：已在用户 Debian 13 主机完成该用户态环境的安装、7 个包 colcon 构建、88 项 colcon 测试、5 项 ROS 集成测试与 1 项 rosbag2 闭环测试（全部通过）；它是社区 conda 构建，不是 Debian 官方包或 Tier 3 源码构建。**
- 其他发行版：Jazzy Jalisco 官方支持 Ubuntu 24.04/Windows 等，不将 Debian 13 列为官方支持平台；Kilted Kaiju 是非 LTS，EOL 为 **2026-11-30（已 EOL）**；旧 Humble/Iron 均无 Debian 13 官方支持且已或临近 EOL。**因此目标发行版仍选 Lyrical，不使用已 EOL 的旧发行版替代。**

### 5.2 构建与验证策略

1. **代码标准**：C++20，ROS 2 Lyrical API；C++ 代码显式使用 `rclcpp`、`sensor_msgs`、`visualization_msgs`、`std_msgs`、`diagnostic_msgs`、`geometry_msgs`。
2. **纯核心库与 ROS 解耦**：`rd2484r_core` 不依赖 ROS，可在任意带 C++20 编译器的 Debian 13 上单独构建并用 GoogleTest 测试；`dji_rd2484r_msgs` 之外的消息转换在驱动包。
3. **Debian 13 真实主机验证**：在用户提供的 `100.104.186.78`（Debian 13.8、内核 6.12.122+deb13-amd64、4 核/14 GB，无 sudo/Docker 权限）上，以用户态 micromamba 安装 RoboStack Lyrical（rclcpp 32.0.4、rosbag2 0.33.4、rviz2 15.3.1、g++ 16.2.0、Python 3.14.10），完成全部 7 个包构建、88 项 colcon 测试、5 项 ROS 集成测试与 1 项 rosbag2 闭环测试并通过；该主机无 Xvfb/ImageMagick，RViz 截图由 CI 的官方 Ubuntu 26.04 Lyrical 容器执行。
4. **完整 ROS 2 Lyrical 栈验证**：在 GitHub Actions 的 `osrf/ros:lyrical-desktop-full` 容器中编译整个 colcon 工作区，运行测试、launch、话题/参数检查、rosbag2 录制回放、RViz2 无头启动与截图。另设 `debian:13` 容器任务验证核心库与 Python 工具在该发行版上的原生构建。
5. **Debian 13 本机安装 ROS 2 Lyrical 的官方路径**：按官方 Tier 3 源码构建指引（Pixi：`pixi.toml` + `ros2.repos` + `colcon`），见 `docs/installation.md`。**状态：UNVERIFIED（尚未在本项目完整执行整套官方 ROS 源码构建）**；不得把 Ubuntu 二进制安装命令或 RoboStack 社区构建直接写成 Debian 13 原生官方包。
6. **CI 与现实的边界**：在 Ubuntu 26.04 官方 Lyrical 镜像里通过，证明 ROS 接口与代码在该官方 Tier 1 Lyrical 环境可用；Debian 13 核心 Python/C++ 测试通过证明纯核心层兼容；Debian 13 主机上的 RoboStack 通过则是社区 conda 构建下的完整栈验证，三者环境不同，报告分别列明，不互相冒充。

## 6. 可行性与范围判定

| 能力 | 判定 | 依据 |
|---|---|---|
| 离线读取真实 `0x00F0` 抓包 | **可行，TESTED 目标** | 60 帧真实夹具与独立解析；pytest/C++ 单测 |
| 无硬件仿真完整链路 | **可行，SIMULATED** | SampleDataLoader + radar_node + 可视化 + rosbag；不依赖硬件 |
| ROS 2 标准消息与话题 | **可行** | 基于 Lyrical/rclcpp 的标准消息；CI 验证 |
| RViz2 360° 显示、距离环、方位、类别颜色、状态/更新时间、范围调节、坐标系切换 | **可行（SIMULATED + 录制数据）** | MarkerArray + PointCloud2 + TF + RViz 配置；真实数据下类别仅 `UNCLASSIFIED`，缺口如实显示 |
| rosbag2 录制/回放 | **可行** | 标准话题录制；回放时由可视化节点重建 Marker；CI 验证 |
| 真实在线只读接入（TCP T40R 桥 / UDP 40204） | **代码可提供，UNVERIFIED（无硬件）** | 协议来自上游实证；未做实物联调；可能因上游桥版本或雷达固件不同失效 |
| 真实整机上电/旋转/CAN 驱动/顶面数据 | **OUT OF SCOPE / BLOCKED（硬件、安全）** | 无实物；非标接口冲突；危险旋转；不实现控制 |
| Debian 13 本机完整 Lyrical 桌面环境 | **可用（RoboStack 用户态，已在本项目实测）；官方 Tier 3 源码构建 UNVERIFIED** | Trixie 无 ROS 核心 apt 包；用户态 RoboStack 在用户主机完成构建与全部功能测试；官方源码构建未执行 |
| 1000 元内购置完整套件 | **NO-GO（新件）/ 高风险偶然可行（二手）** | 报价与预算分析见 §8 |

## 7. 主要技术风险与缓解

| 风险 | 影响 | 缓解 |
|---|---|---|
| `0x00F0` 为社区逆向格式，固件/版本相关 | 字段误读或帧被拒绝 | 只解析有反汇编+实测+夹具验证的字段；严格校验长度、头/记录 sum8、值域；保留原始研究和不确定性；失败帧计数并继续 |
| 真实方位仅 59°–298°，121° 缺口 | 误称“完整 360° 感知” | 显示整圆坐标与完整刻度，同时用灰色扇区标“NO DATA”；状态报告 `observed_azimuth_bins/azimuth_bin_count`；不填充假点 |
| 零位/手性/安装偏置未标定 | 坐标方向偏差 | 单一明确坐标系 FLU 与 `azimuth_offset_rad` 参数；文档标注未硬件标定；不宣称可直接用于避障控制 |
| 时间戳仅雷达本地时钟 | 多传感器融合困难 | `header.stamp` 用接收时刻，原始时间字段保留；文档明确无 UTC 同步 |
| 连接器引脚冲突、供电不明、旋转危险 | 人身/设备损害 | 采购核对与分阶段 bring-up；引脚未解不上电；不设计供电/线束；代码不发送控制命令 |
| 无 sudo 的 Debian 13 开发主机 | 不能系统级安装 ROS | 用户态工具链 + 核心库测试；完整 ROS 测试在官方容器/CI；如实标注环境差异 |
| 私有在线协议可能变更 | 在线接入失败 | 明确实验模式；提供 `data_inspector` 排查；未验证不宣称支持 |
| ROS 2 API/发行版变化 | 编译失败 | 锁 Lyrical 分支；CI 固定镜像；标准消息与 QoS；避免实验性 API |

## 8. 1000 元预算可行性

价格来自 2026-12-28 公开检索/索引快照，未询价、未采购；运费、税费、成色与库存均可能变化。

| 方案 | 主要项目 | 估算（CNY） | 结论 |
|---|---|---|---|
| 新件 + 复用现有 x86 主机 | 新完整雷达模块 ¥1,174.87；主机 AR1021x 模块 ¥54.40；CANable 类适配器 ¥54.99；2×470 µF/50 V 电容（10 只装上限）¥85.57；15 V 限流电源 ¥150；载板/接插件/天线/线束 ¥150；防护罩/夹具 ¥150；耗材 ¥50 | **约 1,869.83** | 超出 ¥1,000 约 87%，且多数附件仍是规划上限而非正式报价；若另购二手 Pi 3B 约 ¥2,047 |
| 极低价二手/故障件 + 自有 x86 主机/电源 | 雷达按 2026-11 博客“闲鱼 ¥60 买两个”分摊 ¥60；其余附件上限合计 ¥694.96 | **约 754.96** | 仅算术可行；必须雷达整机到手 ≤¥305.04（若电源已有 ≤¥455.04），成色/功能无保证，不推荐作为正式采购计划 |
| 自购新 Raspberry Pi 5 | 仅 4 GB 单手报价约 ¥804–909 | **不可行** | 直接挤占全部预算；本项目明确不购买 |

**预算判定：** 以“可重复、可验证、有防护的完整套件”为目标，1000 元不可行；建议不批准新件采购，或把预算提高至约 ¥2,000 并预留测试/返工费用。详细清单、报价来源与采购前核对项见 `docs/procurement_checklist.md`。

## 9. 分阶段开发计划与验收门槛

阶段按用户要求顺序推进；每阶段完成后更新 README/`development_status.md` 并记录未解问题。

| 阶段 | 内容 | 验收/状态 |
|---|---|---|
| 1 研究 | 两上游仓库、文档、issue 可得性、真实夹具 | 完成；见本报告及 `upstream_research.md` |
| 2 可行性报告 | 本文件 | 完成 |
| 3 环境验证 | Debian 13 主机核心构建；用户态工具链；ROS Lyrical 容器 CI；记录环境限制 | 进行中 |
| 4 项目目录 | Git、许可证、贡献指南、包边界、CI 骨架 | 进行中 |
| 5 消息 | `RadarDetection/Array/Status`，字段注释与常量完整 | 编译 + 接口测试 |
| 6 离线读取/核心 | C++20 CRC、DUML V2、`0x00F0`、T40R、校验、坐标、仿真生成 | `ctest` 全部通过；真实夹具 60 帧逐项对拍 |
| 7 协议解析框架 | 数据包分类、错误码/错误恢复、校验与序列/时间戳跟踪 | 单测覆盖空、截断、错长度、坏校验、无效字段、丢帧 |
| 8 仿真发布 | `radar_node`、`SimulatedRadar`、状态/检测话题、QoS、故障注入 | `ros2 launch ... simulation.launch.py` 可运行；集成测试验证 |
| 9 RViz2 可视化 | `marker_publisher`、`pointcloud_publisher`、TF、rviz 配置、范围动态调整 | Marker/PointCloud/TF 集成测试 + RViz 截图 |
| 10 rosbag2 | 录制、回放、`bag_analyzer`、回放 launch | 真实录制、读取、回放重建所有话题 |
| 11 测试 | GoogleTest/pytest/launch 集成、异常恢复、性能有界检查 | 本地/CI 测试输出记录；无谎报 |
| 12 文档与采购 | 安装、架构、协议、硬件、坐标、Topic、rosbag、采购、未决清单 | 全部链接可达、状态一致 |

## 10. 交付范围决策

- **许可证**：项目代码采用 MIT；真实 60 帧夹具来自 MIT 许可的 `qiaoen_python/RD2484R`，逐字保留版权与来源说明（见 `THIRD_PARTY_NOTICES.md`）。不复制或再分发任何 DJI 固件、官方镜像、Wi-Fi 固件二进制。
- **首版包**：`dji_rd2484r_msgs`、`dji_rd2484r_core`、`dji_rd2484r_transport`、`dji_rd2484r_driver`、`dji_rd2484r_visualization`、`dji_rd2484r_bringup`、`dji_rd2484r_tools`（源码目录仍为 `src/rd2484r_*`）。
- **首版真实数据链**：只读 TCP T40R bridge 客户端（心跳保活、不发控制）与只读 UDP 40204 监听；两者与离线回放共用同一个 DUML V2 + `0x00F0` 解析器。默认模式为 `simulation`，所有硬件模式必须显式指定。
- **不实现**：`0x1E61` 解码、顶面热力图、CAN、电机控制、内存读取、固件/驱动自动安装、Web 可视化。它们记为 RESEARCHED / BLOCKED / 后续工作，而不是“完成”。
- **测试真实性**：最终报告中的每条测试结果注明执行环境和命令；没有执行的写 UNVERIFIED，不写 PASS。

## 11. 参考来源

- https://github.com/leommxj/dji-agras-radar （commit `45f38c1b5d0649c9d0f9f5d35ac556be0f49e8b8`）
- https://gitcode.com/qiaoen_python/RD2484R （commit `97deb071503e619d7f9c81a08d4ce0da5e77aef9`）
- https://www.leommxj.com/2026/04/20/dji-t40-RD2484R-radar-reverse-engineering/
- https://docs.ros.org/en/ros2_documentation/lyrical/Releases/lyrical/supported-platforms.html
- https://docs.ros.org/en/ros2_documentation/lyrical/Get-Started/Installation/Alternatives/Ubuntu-Development-Setup.html
- https://github.com/ros/rosdistro/blob/master/lyrical/distribution.yaml
- http://packages.ros.org/ros2/ubuntu/dists/trixie/InRelease 与 `main/binary-amd64/Packages.gz`
- https://github.com/ros-infrastructure/ros-apt-source/releases/tag/1.3.0
- https://hub.docker.com/r/ros/ros/tags 与 https://hub.docker.com/r/osrf/ros/tags
- https://github.com/ros2/rviz 、https://github.com/ros2/rosbag2 、https://github.com/ros2/rclcpp
- DJI Agras T40/T20P Flight Manual v1.4（FAA 公开副本 https://downloads.regulations.gov/FAA-2024-0241-0001/attachment_5.pdf）；https://www.dji.com/t40/specs
- https://fccid.io/SS3RD2484R2111
- 硬件/价格明细来源见 `docs/procurement_checklist.md`（Alibaba、DronesForHire、云恒、RS、Taobao/MKS、e络盟、iCEasy、闲鱼博客等，均于 2026-12-28 检索）。
