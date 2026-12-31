# 软件架构

> 目标：在 Debian 13 / ROS 2 Lyrical 中，把 RD2484R 的社区研究成果落成一个**可编译、可测试、来源可追溯、不夸大**的 ROS 2 驱动工作区。

## 1. 设计原则

1. **核心与 ROS 解耦**：协议字节解析、校验、坐标变换、时序/序号跟踪、合成场景全部放在纯 C++20 的 `rd2484r_core`，Windows/Linux 皆可独立编译测试；ROS 节点只做传输调度、消息映射和 QoS。
2. **真实数据优先、来源诚实**：真实在线通道首版只解析经真实夹具验证的 `DUML V2 + 0x00F0`；未知字段不填假值；缺省 `confidence=NaN` + `has_confidence=false`；仿真数据在数组、检测、状态消息和 RViz 文本里多处强制标注 `SIMULATION/SIMULATED`。
3. **异常不杀进程、不静默丢点**：传输/解析/校验失败计为 `rejected_packets` 并继续；序号缺口计为 `dropped_packets`；无数据超时使 `data_valid=false`；节点不从异常输入中恢复出猜测值。
4. **只读、安全边界优先**：代码中没有电机、CAN 写、内存读写、固件/驱动安装路径；在线模式只监听 UDP 40204 或连接上游只读 TCP 桥（仅发 HEARTBEAT）。非标接口与引脚安全在拿到实物并完成独立量测前视为 BLOCKED。
5. **可自动验证**：真实 60 帧夹具逐帧对拍；合成场景覆盖 360° 与四类标签；ROS 集成测试检查话题、QoS、Marker/PointCloud、动态参数、错误恢复；rosbag2 做真实录制→读取→回放闭环；RViz2 无头启动截图。
6. **简单可维护的依赖**：不使用 PCL/Eigen/自定义 DDS；PointCloud2 手动按标准布局生成；Marker 使用标准 `visualization_msgs`；参数/覆盖率使用少量有注释的纯函数。

## 2. 包与依赖

```text
dji_rd2484r_msgs            (ROS IDL: RadarDetection, RadarDetectionArray, RadarStatus)
       ▲
       │ (driver/visualization only)
rd2484r_core            (pure C++20: crc, dji_v2, blackbox_0x00f0, t40r_bridge,
       ▲                 coordinate, validator, simulator; GoogleTest)
       │
rd2484r_transport       (OfflineTransport, HardwareTransport: UDP 40204 / T40R bridge read-only)
       ▲
       │
rd2484r_driver          (radar_node, diagnostics_node)
       │
       ├───────────────► rd2484r_visualization (marker_publisher, pointcloud_publisher)
       │
rd2484r_bringup         (launch, config, rviz/radar.rviz, installed real fixture)
dji_rd2484r_tools           (data_inspector.py, bag_analyzer.py; independent Python)
test/                   (fixture, Python tests, ROS integration + bag + RViz smoke)
```

| 包 | 语言 | 依赖 | 主要文件/职责 |
|---|---|---|---|
| `dji_rd2484r_msgs` | ROS IDL | `std_msgs` | 3 个消息；常量在消息内定义 |
| `rd2484r_core` | C++20，无 ROS | 标准库；测试用 GoogleTest（找不到时 FetchContent） | `crc.cpp`、`dji_v2.cpp`、`blackbox_0x00f0.cpp`、`t40r_bridge.cpp`、`coordinate.cpp`、`validator.cpp`、`simulator.cpp` |
| `rd2484r_transport` | C++20 + POSIX sockets（非 POSIX 下硬件桩返回错误） | `rd2484r_core` | `offline_transport.cpp`（长度前缀文件节流/循环/EOF）、`hardware_transport.cpp`（非阻塞 UDP 监听；T40R TCP 客户端仅发心跳并重连） |
| `rd2484r_driver` | C++20 + rclcpp | core, transport, msgs, `diagnostic_msgs` | `radar_node.cpp`（模式/参数/计数/状态/发布）；`diagnostics_node.cpp`（映射 `/diagnostics`） |
| `rd2484r_visualization` | C++20 + rclcpp + tf2 | msgs, core, `visualization_msgs`, `sensor_msgs`, `geometry_msgs`, `tf2_ros` | `marker_publisher.cpp`、`pointcloud_publisher.cpp` |
| `rd2484r_bringup` | launch (Python) + YAML | 上面所有运行包 + `rviz2`, `tf2_ros` | 4 个 launch、3 个示例参数文件、`rviz/radar.rviz`、安装真实夹具到 share |
| `dji_rd2484r_tools` | Python 3（`data_inspector` 仅 stdlib；`bag_analyzer` 用 rosbag2_py/rosidl） | 无 ROS 脚本可独立运行；bag 需要 ROS 环境 | 安装到 `lib/dji_rd2484r_tools`，可 `ros2 run` 或直接 `python3` 调用 |

## 3. 核心库模块

### 3.1 字节与帧

- **`crc.cpp`**：CRC8（`0x8C/0x77`）、CRC16（`0x8408/0x3692`）、CRC32/IEEE、sum8。
- **`dji_v2.cpp`**：校验 magic/mask/长度/CRC8/CRC16，输出 `DjiV2Frame`（seq/sender/receiver/msg_id/payload 拷贝）；`build_dji_v2_frame` 仅用于合成/测试。
- **`blackbox_0x00f0.cpp`**：解析 19B 头；严格检查长度、记录数、记录 sum8、头 sum8、单记录物理范围；把 6×u16 变成 `RadarPoint`（az/el/range/intensity/secondary/source_time，Cartesian 由公式导出，`confidence=NaN`、`label=UNCLASSIFIED`、`label_known=false`）；`decode_radar_udp_datagram` 统一分类 `Accepted / IgnoredUnsupported / Rejected`。
- **`t40r_bridge.cpp`**：24B 头/CRC32 帧；`build_t40r_heartbeat`；`extract_radar_udp_40204`；`T40RStreamParser` 增量拆包/重同步。
- **`coordinate.cpp`**：`normalize_azimuth_rad`、`spherical_to_flu`、`apply_azimuth_offset`、`count_observed_azimuth_bins`、`find_azimuth_gaps`（跨 0° 的缺口，如真实数据的 121° 盲区）。
- **`validator.cpp`**：`RadarFrameValidator`（距离/角度/笛卡尔一致性/置信度/标签/点数）与 `SequenceTracker`（16 位序号缺口、重复、大跳变重同步）、`SourceTimestampTracker`（32 位微秒回绕/停滞/跳变 warning）。
- **`simulator.cpp`**：`SampleDataLoader` 确定性场景（每帧 360 个地面环点 + 6 簇障碍 × 8 + 2 段线缆 × 12 + 4 个未分类点 ≈ 436 点；全 360°；四类标签；固定 seed/seq 可复现）；`make_raw_datagram` 可将合成帧再编码成社区 `0x00F0` 帧以测试同一字节解析路径。

### 3.2 失败分类与语义

```text
transport.poll() ──► RawDatagram ──► decode_radar_udp_datagram()
                                         │ Accepted               ──► validate + seq/time tracking ──► publish
                                         ├ IgnoredUnsupported     ──► ignored_packets++ (合法但非 0x00F0)
                                         └ Rejected(error)        ──► rejected_packets++, last_error=error
```

- 校验器在应用 `azimuth_offset_rad` 后运行，以避免偏置造成不一致。
- 坏帧只影响本帧；设备/文件继续处理后续数据。重复序号帧不重复发布。
- 首次有效帧之前 `data_valid=false`；超过 `stale_timeout_ms` 无有效帧也置 false，但 `connected` 仍可保持 true（例如 UDP 套接字仍在监听），状态文本说明“等待/过期/错误”。

## 4. `radar_node` 调度

- 单线程 `rclcpp::Node` + wall timer，无额外线程；便于测试和退出清理。
- **仿真模式**：`sim_rate_hz` 定时器；每次 tick 序号加一，可选 `sim_drop_every_n` 跳过某 tick（由下一帧序号缺口反映为 `dropped_packets`）；调用 `SampleDataLoader::make_frame`，`source_kind=Simulation`，始终 `connected=true`。
- **离线模式**：`OfflineTransport` 在 10 ms 轮询定时器中返回到期帧；每个载荷走与在线相同的 V2→0x00F0→Validator 路径；`source_kind=RecordedReal`（或 `mark_simulated=true` 标的 `Simulation`）；到 EOF 且不循环 → `connected=false, finished=true`，仍继续周期发布状态。
- **在线 UDP/桥接**：`HardwareTransport` 非阻塞；`connected` 来自 PollResult；内容同上；收到 `0x1E61` 等有效非 0x00F0 消息计入 `ignored_packets`。桥接连接由传输层按退避重连，仅发送心跳； socket 断开会体现在 `connected=false`。
- **状态发布**：每个有效帧发布一次状态 + 5 Hz 周期定时器，使没有新帧时也能观察 stale/断线。状态中的 `data_age_ms` 在发布时由单调时钟计算；检测与状态 `header.stamp = now()`。
- **QoS**：`KeepLast(depth)`，默认 Reliable + Volatile，可参数配置；`radar_node` 发布者与可视化/测试的 Best-effort 订阅兼容。话题名参数、参数校验失败时使用文档化默认值/清晰错误日志。

## 5. 可视化管线

```text
/detections + /status ──► marker_publisher ──► MarkerArray
/detections ──────────────► pointcloud_publisher ──► PointCloud2
```

- MarkerArray 第一项 `DELETEALL` 清掉上一帧遗留的自定义 Marker（例如缺口扇区消失、点数减少时不会残留假点）；其余 Marker 每帧完整重建（几何环/辐条/标签 + 每个非空标签一个 `SPHERE_LIST` + 少量检测文本标签 + 缺口扇区/文本 + 状态/图例文本）。
- 真实 `0x00F0` 全部 `label_known=false`，所以真实回放只显示青色的 `UNCLASSIFIED` 点；Marker 状态明确显示来源、类别信息缺失与纯文本 `NO DATA 121 deg`；仿真有完整 360° 和不同颜色类别，但文本明显标注 `SIMULATED DATA - NOT REAL RADAR`。
- `pointcloud_publisher` 仅发布 `has_cartesian=true` 的检测；无此字段的输入不产生假点云。`target_frame` 为空时不做 TF 查询；非空时使用 `tf2::Buffer::lookupTransform` 做旋转平移，失败时限频告警并跳过本帧。
- 动态参数校验范围在节点参数回调中强制；`range_max_m` 等变化触发以最新消息重绘，不需要重启或重新录制。

## 6. RViz2 配置

`rviz/radar.rviz`：Fixed Frame `radar_world`，深色背景，Orbit 顶视；显示 MarkerArray（`/dji_radar/visualization`）、PointCloud2（`/dji_radar/points`，Flat Squares/Intensity 着色）、Grid；TF 默认关闭可按需启用。由于 Marker 以 ASCII 文本绘制距离环、30° 方位刻度、检测距离/方位和状态面板，360° 圆形图、盲区扇区和数据来源在静态截图/录屏中即可读取。RViz 无头启动冒烟由 `test/rviz_smoke.sh` 在 Xvfb 下执行并保存 `artifacts/rviz_simulation.png`（CI 结果为准）。

## 7. 测试层次

| 层 | 位置 | 环境 | 验证内容 |
|---|---|---|---|
| 核心单元 | `src/rd2484r_core/test/` | Windows/Linux/Debian 13/RoboStack/容器 | CRC、V2、真实 60 帧逐帧对拍、验证器、序号/时间戳、仿真、坐标、T40R |
| Python 工具 | `test/test_tools.py` | 任意 Python 3 | `data_inspector.py` 对真实夹具统计、异常输入、合成帧、CLI/JSON/CSV |
| ROS 话题/节点集成 | `test/test_ros_integration.py` | 官方 Lyrical 容器（Ubuntu 26.04）/RoboStack Lyrical | 仿真话题/消息/QoS、Marker/PointCloud、动态参数、诊断、真实抓包回放、断线/坏路径/UDP 监听、丢帧注入 |
| rosbag2 闭环 | `test/test_bag_roundtrip.py` | 同上 | 录制→`bag info`/`bag_analyzer`→`viewer.launch` + `ros2 bag play`→订阅验证 |
| RViz2 冒烟 | `test/rviz_smoke.sh` | 同上 + Xvfb/软件 GL | 加载 `radar.rviz`、启动整套仿真、截图 artifact、日志检查 |
| CI | `.github/workflows/ci.yml` | Debian 13 容器 + Lyrical 官方桌面容器 | 自动执行上述核心项；重型 Debian 13 源码构建为可选路径 |

## 8. 已知边界与后续扩展点

- 在线 UDP/T40R 客户端路径未在实物上验证；桥接协议可能随上游版本变化。
- `0x1E61`、顶面 `9876` 流、侧面 `9877` 流、CAN 遥测、驱动/固件安装不在首版；若将来实现，必须作为新模块并保持默认关闭/不控制。
- 真实语义分类、置信度、标定和时钟同步均未解决；当前字段设计预留 `subtype/label/confidence` 而不伪造。
- 若上游后续发布更完整的字段说明，优先修改 `docs/protocol.md` + `rd2484r_core` 单元测试，再更新驱动映射；ROS 消息兼容性变更需版本说明。
