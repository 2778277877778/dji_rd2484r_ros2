# dji_rd2484r_ros2

面向 **DJI Agras T40 的 RD2484R 有源相控阵全向雷达** 的 ROS 2 研究型驱动、离线解码、仿真、RViz2 360° 可视化、rosbag2 工具与硬件调研项目。

[![CI](https://github.com/2778277877778/dji_rd2484r_ros2/actions/workflows/ci.yml/badge.svg)](https://github.com/2778277877778/dji_rd2484r_ros2/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

> **先读这一段**
>
> - 这是一个**独立、非官方**的社区研究项目。`0x00F0` / T40R / DUML 格式全部来自公开逆向资料，**不是 DJI 官方开放协议或 SDK**；没有使用/分发任何 DJI 固件或二进制。
> - **没有持有或操作过 RD2484R 实物。** 离线解析有上游发布的 **真实 60 帧抓包夹具** 逐帧验证；仿真/可视化/rosbag2 有真实 ROS 2 执行验证；**真实在线接入（UDP 40204 / T40R 桥）只有代码与单元测试，未在实物上验证**，标记 `UNVERIFIED`。
> - **不要按本项目文档直接给雷达上电或制作线束。** 上游资料的连接器引脚互相矛盾；电机上电可能自转；本项目不控制电机、不写 CAN、不改内存、不刷固件。
> - **¥1000 买不到一套稳妥可验证的完整硬件**（新件公开报价约 ¥1,870 起，详见 [采购与预算](docs/procurement_checklist.md)）。本项目没有采购任何硬件。

![RViz2 仿真截图](docs/images/rviz_simulation.png)

> 截图由 `test/rviz_smoke.sh` 在 ROS 2 Lyrical + Xvfb 中启动完整仿真链路后采集（实际 CI 产物与状态见 [development_status.md](docs/development_status.md)）。图中的 `SIMULATED DATA - NOT REAL RADAR` 表示这些点全部是合成数据。

## 1. 能做什么

| 能力 | 状态 | 说明 |
|---|---|---|
| 纯 C++20 协议核心：CRC8/CRC16/CRC32、DUML V2、`0x00F0`、T40R、校验、坐标、序号/时间戳跟踪、合成场景 | **TESTED**（87 GoogleTests，Windows 与 Debian 13 容器） | 不依赖 ROS；真实夹具 60 帧逐帧对拍 |
| 真实 `0x00F0` 抓包离线回放 → ROS 2 检测/状态 → Marker/PointCloud | **TESTED**（ROS 2 集成测试；见状态文档） | 显示真实数据的 121° 无数据扇区、`label_known=false`、无伪造置信度 |
| 无硬件仿真：360° 全向点、障碍/线缆/地面/未分类、状态、丢失注入 | **SIMULATED / TESTED** | 仿真数据在消息、状态、Marker 多处标 `SIMULATED`；不代表真实雷达性能 |
| RViz2 360° 可视化：距离环、30° 方位刻度、四类颜色、强度亮度、距离/方位文本、无数据扇区、状态/来源、图例、动态范围 | **TESTED**（Marker/PointCloud 内容断言 + RViz 无头冒烟截图） | 使用 ASCII 文本确保 Ogre 字体可读 |
| rosbag2 录制、`bag_analyzer.py` 分析、回放并重建可视化 | **TESTED**（Lyrical 容器内真实 record → analyze → play 集成测试） | 见 [rosbag2.md](docs/rosbag2.md) |
| Python 工具：`data_inspector.py`、`bag_analyzer.py` | **TESTED**（43 Python 测试 + ROS 集成） | `data_inspector` 仅用标准库 |
| ROS 2 消息/节点/launch/参数/QoS/诊断 | **IMPLEMENTED + TESTED** | 7 个 colcon 包；Lyrical Luth 中构建测试 |
| 真实在线：被动 UDP 40204 监听 / T40R 桥只读客户端（仅 HEARTBEAT） | **IMPLEMENTED / UNVERIFIED-ON-HARDWARE** | 仅代码与无雷达的监听/失败状态测试；可能因固件/桥版本变化失效 |
| `0x1E61`、顶面 9876 热力图、侧面 9877 内存流、CAN/电机/固件/驱动安装 | **RESEARCHED / NOT IMPLEMENTED** | 明确不在首版范围，不以猜测接口发布假数据 |
| Debian 13 原生系统级 ROS 2 安装 | **Tier 3，官方仅源码构建；本机本轮未完成整栈原生源码构建** | CI 提供 Debian 13 核心 + 官方 Ubuntu 26.04 Lyrical 桌面容器完整验证；RoboStack 用户态方式见 [安装文档](docs/installation.md) |

完整分阶段状态、环境与测试证据见 **[docs/development_status.md](docs/development_status.md)**。

## 2. 快速开始

### 2.1 环境选择

`ros2` 命令需要 ROS 2 Lyrical。任选其一（详见 [docs/installation.md](docs/installation.md)）：

1. **官方 Ubuntu 26.04 + Lyrical**：TIER 1，最标准；CI 使用官方 `osrf/ros:lyrical-desktop-full` 镜像。
2. **Debian 13 用户态 RoboStack Lyrical**（免 sudo，非 Debian 原生包）：`robostack-lyrical` 提供 Lyrical 桌面组件，但版本可能略滞后上游，不能替代官方 Tier 3 源码构建。
3. **Debian 13 官方源码构建**（Tier 3）：需要先安装依赖并构建 ROS 2 源码；参见 [docs/installation.md](docs/installation.md) 与官方文档链接。不要执行 `apt install ros-lyrical-desktop` —— 当前 Trixie apt 索引没有核心二进制包。

仅编译/测试纯 C++20 核心和 Python 工具只需编译器、CMake 和 Python 3（不需要 ROS）。

### 2.2 构建

```bash
git clone https://github.com/2778277877778/dji_rd2484r_ros2.git
cd dji_rd2484r_ros2

# 已 source ROS 2 Lyrical 环境（例如 source /opt/ros/lyrical/setup.bash）
colcon build --symlink-install --cmake-args -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_TESTING=ON
source install/setup.bash
```

纯核心检查（Windows/Linux 均可）：

```bash
bash scripts/run_core_checks.sh
# 或手动：
cmake -S src/rd2484r_core -B build_core -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build_core --parallel && ctest --test-dir build_core --output-on-failure
python3 -m pytest test/test_tools.py -q
```

### 2.3 无硬件仿真（完整链路 + RViz2）

```bash
source install/setup.bash
ros2 launch dji_rd2484r_bringup simulation.launch.py
```

默认启动：静态 TF `radar_world→rd2484r_link`、`radar_node`（模式 `simulation`）、`pointcloud_publisher`、`marker_publisher`、`diagnostics_node`、RViz2（加载 `radar.rviz`，Fixed Frame `radar_world`）。  
参数：`rviz:=false`、`rate_hz:=10.0`（合成发布率，**不是**雷达规格）、`seed:=2484`、`drop_every_n:=5`（丢帧注入）、`range_max_m:=25.0`。

运行时调整显示范围等（无需重启）：

```bash
ros2 param set /marker_publisher range_max_m 40.0
ros2 param get /marker_publisher range_max_m
ros2 param set /marker_publisher gap_threshold_deg 15.0
```

### 2.4 回放真实抓包（上游提供、MIT 许可的 60 帧真实数据）

```bash
ros2 launch dji_rd2484r_bringup replay.launch.py
# 无 RViz 的自动化/远程环境：
ros2 launch dji_rd2484r_bringup replay.launch.py rviz:=false
```

默认回放随包安装的 `qiaoen_real_0x00f0_frames.bin`（`rate_hz:=10.0`、`loop:=true`）。这是一段 **真实雷达抓包回放**（`source_kind=RECORDED_REAL`、`simulated=false`），来源与 SHA-256 见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。  
**真实数据不包含类别标签或置信度**：所有点为 `UNCLASSIFIED`、`label_known=false`、`confidence=NaN`、`has_confidence=false`；121° 左右的缺口以灰色 `NO DATA` 扇区显示，而不是补点。

也可直接检查原始文件（无 ROS）：

```bash
python3 src/rd2484r_tools/scripts/data_inspector.py test/data/qiaoen_real_0x00f0_frames.bin
python3 src/rd2484r_tools/scripts/data_inspector.py test/data/qiaoen_real_0x00f0_frames.bin --json --limit 2
```

### 2.5 录制与回放 rosbag2

```bash
# 终端 1：仿真且不打开 RViz（或 replay.launch.py）
ros2 launch dji_rd2484r_bringup simulation.launch.py rviz:=false
# 终端 2：录制
ros2 bag record -o bags/demo --topics /dji_radar/status /dji_radar/detections /dji_radar/points
# 数秒后 Ctrl-C；分析
ros2 run dji_rd2484r_tools bag_analyzer.py bags/demo
# 终端 1 改用回放视图（只启动可视化/诊断/TF）：
ros2 launch dji_rd2484r_bringup viewer.launch.py
# 终端 2：
ros2 bag play bags/demo
```

详见 [docs/rosbag2.md](docs/rosbag2.md)。

### 2.6 硬件只读模式（UNVERIFIED，不建议在未完成安全检查前使用）

```bash
# 已有上游 qiaoen_python/RD2484R 的 T40R 桥；本节点仅发 HEARTBEAT，不发 CMD/CAN
ros2 launch dji_rd2484r_bringup hardware.launch.py mode:=hardware_bridge host:=<bridge-ip>
# 被动 UDP 40204 监听（不发送任何包）
ros2 launch dji_rd2484r_bringup hardware.launch.py mode:=hardware_udp
```

硬件前提、未知项、危险与检查清单见 [docs/hardware.md](docs/hardware.md) 与 [docs/procurement_checklist.md](docs/procurement_checklist.md)。这两条路径不包含任何电机控制或 CAN 写入；`hardware.launch.py` 也尚未在实物上运行过。

## 3. 话题与消息

| 话题 | 类型 | 说明 |
|---|---|---|
| `/dji_radar/detections` | `dji_rd2484r_msgs/msg/RadarDetectionArray` | 每帧检测；来源类型、`simulated`、`source_seq`、原始序号 |
| `/dji_radar/status` | `dji_rd2484r_msgs/msg/RadarStatus` | 连接/有效/丢包/拒绝/忽略/覆盖率/帧率/年龄/状态文本 |
| `/dji_radar/points` | `sensor_msgs/msg/PointCloud2` | 仅由 `has_cartesian=true` 且坐标有限的检测生成 |
| `/dji_radar/visualization` | `visualization_msgs/msg/MarkerArray` | 360° 几何、检测、文本、盲区、状态/图例 |
| `/diagnostics` | `diagnostic_msgs/msg/DiagnosticArray` | 1 Hz 标准诊断 |

核心字段原则：

- `range`（m，斜距）、`azimuth`（rad，`[-π,π)`，从 +X 逆时针）、`elevation`（rad，相对水平面，向上为正）、`x/y/z`（m，FLU）。
- `confidence` 仅在来源给出且 `has_confidence=true` 时有效；`0x00F0` 一律 `has_confidence=false`、`NaN`。
- `intensity=c3`、`secondary_metric=c4` 是**未校准的原始量**（不是 dBm/RCS/SNR）；`label_known=false` 表示类别未知。
- `header.stamp` 是 ROS 发布/接收时刻，不是雷达同步时间；雷达本地微秒计数不做 UTC 伪造。

接口细节、参数、QoS 见 [docs/ros2_topics.md](docs/ros2_topics.md) 与 [docs/protocol.md](docs/protocol.md)。

## 4. 目录结构

```text
dji_rd2484r_ros2/
├── README.md
├── LICENSE (MIT)
├── THIRD_PARTY_NOTICES.md
├── .github/workflows/ci.yml
├── docs/
│   ├── feasibility_report.md      阶段 2 技术可行性报告
│   ├── architecture.md            架构与边界
│   ├── protocol.md                帧格式、字段、校验、时间、状态语义
│   ├── coordinate_system.md       FLU/方位/俯仰/偏置/缺口约定
│   ├── hardware.md                硬件接口研究报告
│   ├── procurement_checklist.md   采购、BOM 与 ¥1000 预算结论
│   ├── upstream_research.md       上游仓库研究报告
│   ├── ros2_topics.md             节点/话题/消息/参数
│   ├── rosbag2.md                 录制/分析/回放
│   ├── installation.md            Debian 13 / Lyrical 环境与安装
│   ├── development_status.md      分阶段状态、测试结果、未决问题
│   └── testing.md                 本地/CI 测试说明
├── scripts/                       构建、核心检查、示例录制回放
├── src/
│   ├── rd2484r_msgs/              ROS 包 dji_rd2484r_msgs：3 个消息
│   ├── rd2484r_core/              纯 C++20 协议/校验/仿真核心 + GoogleTests
│   ├── rd2484r_transport/         离线、只读 UDP/T40R 桥传输
│   ├── rd2484r_driver/            radar_node、diagnostics_node
│   ├── rd2484r_visualization/     marker_publisher、pointcloud_publisher
│   ├── rd2484r_bringup/           launch、config、rviz、安装夹具
│   └── rd2484r_tools/             ROS 包 dji_rd2484r_tools：data_inspector.py、bag_analyzer.py
└── test/
    ├── data/                      真实 60 帧夹具、期望值、上游 MIT 许可
    ├── test_tools.py
    ├── test_ros_integration.py
    ├── test_bag_roundtrip.py
    ├── ros_test_utils.py
    └── rviz_smoke.sh
```

> 源码目录名保留 `rd2484r_*`，而 ROS 包名、`ros2 run/launch` 名称统一带前缀：`dji_rd2484r_msgs/core/transport/driver/visualization/bringup/tools`。C++ 头文件包含路径仍为 `rd2484r_core/...`、`rd2484r_transport/...`，消息头文件为 `dji_rd2484r_msgs/...`。

## 5. 数据来源与验证摘要

- **真实夹具**：`qiaoen_python/RD2484R`（commit `97deb071...`）的 `bridge/android/app/src/test/resources/frames.bin` + `expected.txt`，上游称由真实 pcap 抽取；本项目未修改原文件，另以 MIT 许可证声明与来源说明再分发。
- **独立复核**：60 帧全部外层 V2 与内层 sum8 校验通过；15,418 个点；seq 37960–38019；方位 1.031–5.204 rad、俯仰 −1.034…+0.921 rad、斜距 1.308–62.691 m；方位只覆盖约 239°（整个夹具合并命中 178 个 1° bin；单帧点稀疏，命中 77–95 个 bin），无数据区约 121°；所有点均无类别/置信度。
- **验证环境**：
  - Debian 13 Trixie 容器（GitHub Actions）：核心 C++20 + Python 工具测试通过；
  - 官方 `osrf/ros:lyrical-desktop-full`（Ubuntu 26.04 Resolute）容器：CI run [52965267147](https://github.com/2778277877778/dji_rd2484r_ros2/actions/runs/52965267147)（commit `200d91f`）**全部通过**：7 包 `colcon build`、`colcon test` 88 tests、ROS 集成 5 passed、rosbag2 闭环 1 passed、RViz2 Xvfb 冒烟与截图通过（见 [development_status.md](docs/development_status.md)）；
  - Windows 本地：`rd2484r_core` 87 项 GoogleTests 与 `test_tools.py` 43 项 pytest 通过；
- 用户提供的 Debian 13 主机（无 sudo）：用户态 RoboStack Lyrical（rclcpp 32.0.4 / rosbag2 0.33.4 / rviz2 15.3.1 / Python 3.14.10）实际完成 7 包构建、`colcon test` 88 tests、ROS 集成 5 passed、rosbag2 闭环 1 passed；该主机无 Xvfb，RViz 冒烟由 CI 完成。这是社区 conda 构建的完整栈验证，不是 Debian 原生官方包；官方 Tier 3 源码构建未执行。
- **尚未验证**：真实雷达在线接入、真实 T40R 桥版本兼容、实车安装零位/手性/偏置、>22.63 m 混叠与 65.536 m 回绕、`0x1E61`、顶面数据、任何实机性能指标。

## 6. 预算结论（摘要）

| 方案 | 估算 | 结论 |
|---|---|---|
| 新件完整套件 + 复用现有 x86 主机 | 约 ¥1,870 | 超出 ¥1,000；且部分附件仍为估算上限 |
| 极低价二手/故障件 + 自有主机/电源 | 约 ¥755 起（雷达整机须 ≤¥305 含运费或 ≤¥455 已有电源） | 仅算术可能，无当时可验证的活商品，不可作为稳妥方案 |
| 另购新 Raspberry Pi 5 | 仅 4 GB 单手约 ¥804–909 | 挤占全部预算，明确不买 |

本报告建议**不批准新件采购**；若要进入硬件阶段，应把预算提高至约 ¥2,000 并预留测试返工费。BOM、价格日期、来源与采购前检查见 [docs/procurement_checklist.md](docs/procurement_checklist.md)。

## 7. 贡献、许可与安全

- 贡献前请阅读 [CONTRIBUTING.md](CONTRIBUTING.md)：禁止提交伪造的雷达数据/测试结果；新增数据格式必须附可复现证据与测试。
- 代码 MIT；上游研究资料与夹具版权/许可声明见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
- 安全红线：在未解决 [docs/hardware.md](docs/hardware.md) 中的引脚矛盾、供电/防护/急停与隔离要求前，不要上电；不要运行会发送飞控/电机命令、写内存或刷写固件的第三方脚本。
