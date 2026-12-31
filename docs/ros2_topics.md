# ROS 2 接口：节点、话题、消息与参数

> 目标发行版：ROS 2 Lyrical Luth；消息字段以 `src/rd2484r_msgs/msg/` 为准，本文随实现同步维护。

## 1. 节点拓扑

```text
                    rd2484r_driver: radar_node
   [simulation] ─┐                │
   [offline .bin]┼─► transport ─► core decode/validate ─┬─► /dji_radar/detections
   [hardware UDP]│                                      └─► /dji_radar/status
   [T40R bridge] ┘                                             │   │
                                                               │   └─► diagnostics_node ─► /diagnostics
                                                               ▼
                                              rd2484r_visualization:
                                                marker_publisher     ─► /dji_radar/visualization (MarkerArray)
                                                pointcloud_publisher ─► /dji_radar/points (PointCloud2)
                                                               │
                                                               ▼
                                                              rviz2 (radar.rviz)
```

| 可执行文件 | 包 | 节点名（默认） | 说明 |
|---|---|---|---|
| `radar_node` | `dji_rd2484r_driver` | `radar_node` | 仿真/离线/只读在线数据源 → 统一检测与状态话题 |
| `diagnostics_node` | `dji_rd2484r_driver` | `diagnostics_node` | 将 `RadarStatus` 映射为标准 `/diagnostics`（OK/WARN/ERROR），不产生数据 |
| `marker_publisher` | `dji_rd2484r_visualization` | `marker_publisher` | 360° 几何、检测、类别/强度颜色、标签、盲区、状态/图例文本 |
| `pointcloud_publisher` | `dji_rd2484r_visualization` | `pointcloud_publisher` | 把具备 `has_cartesian` 的检测发布为 PointCloud2；可选 TF 变换 |
| `data_inspector.py` | `dji_rd2484r_tools` | — | 无 ROS 依赖的 `.bin`/`.jsonl` 原始数据检查工具 |
| `bag_analyzer.py` | `dji_rd2484r_tools` | — | 读取 rosbag2 并汇总数据质量/内容 |

Launcher：`dji_rd2484r_bringup/simulation.launch.py`、`replay.launch.py`、`viewer.launch.py`、`hardware.launch.py`。RViz 配置：`share/rd2484r_bringup/rviz/radar.rviz`。

## 2. 话题

| 话题 | 类型 | 发布者 | 默认 QoS | 说明 |
|---|---|---|---|---|
| `/dji_radar/detections` | `dji_rd2484r_msgs/msg/RadarDetectionArray` | `radar_node` | Reliable / Volatile / KeepLast(10)，可参数切换 | 一帧一次；每帧 `header.stamp` = 发布时刻；仿真为 10 Hz 合成（可配），离线为回放节奏 |
| `/dji_radar/status` | `dji_rd2484r_msgs/msg/RadarStatus` | `radar_node` | 同上 | 每次有效帧后发布 + 周期（默认 5 Hz）发布，便于在无数据/断线时显示状态 |
| `/dji_radar/points` | `sensor_msgs/msg/PointCloud2` | `pointcloud_publisher` | Reliable / Volatile / KeepLast(10) | 仅当至少一条检测 `has_cartesian=true` 且坐标有限才发布；字段 `x,y,z,intensity`（float32） |
| `/dji_radar/visualization` | `visualization_msgs/msg/MarkerArray` | `marker_publisher` | Reliable / Volatile / KeepLast(5) | 首个 Marker 为 `DELETEALL`，随后为几何、检测、文本、缺口扇区等 |
| `/diagnostics` | `diagnostic_msgs/msg/DiagnosticArray` | `diagnostics_node` | Reliable / Volatile / KeepLast(10) | 1 Hz，名称形如 `dji_rd2484r: radar`（以实际实现为准） |

> QoS 参数 `qos_reliability` 默认 `reliable`、`qos_durability` 默认 `volatile`、`qos_depth` 默认 `10`，用于 `radar_node` 的两个发布者。订阅端（可视化和集成测试）采用 `SensorDataQoS`/Best-effort 深度订阅，与 Reliable 发布者兼容。更换 QoS 时需保证发布/订阅匹配。

## 3. 消息

### 3.1 `RadarDetection.msg`

见 [源码](../src/rd2484r_msgs/msg/RadarDetection.msg)。要点：

- 几何：`range`（m，斜距）、`azimuth`（rad，`[-π,π)`，从 +X 逆时针）、`elevation`（rad，相对水平面）、`x,y,z`（m，FLU）及 `has_cartesian`。
- 缺失值：`confidence`/`intensity`/`secondary_metric` 未提供时为 `NaN` 且 `has_*=false`；不要直接把 NaN 当数值使用。
- `label` 常量：`LABEL_UNCLASSIFIED=0`、`LABEL_GROUND=1`、`LABEL_WIRE=2`、`LABEL_OBSTACLE=3`；`label_known=false` 表示该值只是缺省，不是语义分类结果。
- `subtype`、`source_id`、`source_time_us` 保留来源；`simulated` 标识是否含合成数据。
- `header.stamp` 是发布时刻，`header.frame_id` 来自 `frame_id` 参数。

### 3.2 `RadarDetectionArray.msg`

`source_kind`（0 UNKNOWN / 1 SIMULATION / 2 RECORDED_REAL / 3 LIVE_READ_ONLY）、`simulated`、`source_seq`（`0x00F0` 的 16 位帧序号或仿真序号）、`detections[]`。

### 3.3 `RadarStatus.msg`

| 字段 | 含义 |
|---|---|
| `connected` | 传输通道就绪（不等于收到雷达数据） |
| `data_valid` | 最近 `stale_timeout_ms` 内有有效帧 |
| `packet_count` | 已接受并发布的帧数 |
| `dropped_packets` | 由序号缺口推断的丢失帧数 |
| `rejected_packets` | 被拒绝的坏帧/无效字段帧数 |
| `ignored_packets` | 合法但非本解码器的消息（例如 `0x1E61`） |
| `source_frame_seq` / `last_frame_points` | 最近有效帧的源序号/点数 |
| `observed_azimuth_bins` / `azimuth_bin_count` | 最近有效帧 1° 方位覆盖率（360 bins） |
| `has_rate` / `measured_rate_hz` | 最近窗口内实际接受帧率（软件测得的发布速率） |
| `data_age_ms` | 发布该状态时距最近有效帧的毫秒数 |
| `source_kind` / `simulated` | 数据来源类型与合成标识 |
| `status_message` / `last_error` | 文本状态（含 `SIMULATED DATA - NOT REAL RADAR`、`RECORDED_REAL`、`LIVE_READ_ONLY` 等）与最近错误 |

字段定义、计数语义和异常条件详见 [protocol.md](protocol.md) 第 5–6 节。

## 4. `radar_node` 参数

| 参数 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `mode` | string | `simulation` | `simulation` / `offline` / `hardware_udp` / `hardware_bridge`（后两者 UNVERIFIED-ON-HARDWARE，只读） |
| `frame_id` | string | `rd2484r_link` | 消息坐标系 |
| `status_topic` / `detections_topic` | string | `/dji_radar/status` / `/dji_radar/detections` | 可在 Node 中 remap；参数名按代码为准 |
| `qos_reliability` / `qos_durability` / `qos_depth` | string/string/int | `reliable` / `volatile` / `10` | 发布 QoS |
| `stale_timeout_ms` | int | `1500` | 数据过期阈值（ms） |
| `sim_rate_hz` | double | `10.0` | **合成发布速率**，不是雷达指标 |
| `sim_seed` | int | `2484` | 合成场景确定性种子 |
| `sim_drop_every_n` | int | `0` | 测试丢帧：每 N 个 tick 丢 1 帧（0 关） |
| `offline_path` | string | `""` | 离线捕获 `.bin` 路径（u32le 长度 + 负载） |
| `offline_rate_hz` | double | `10.0` | 回放速率（`<=0` 表示不节流） |
| `loop` | bool | `true` | 离线文件到 EOF 后循环 |
| `mark_simulated` | bool | `false` | 把离线输入强制标为仿真（仅用于自制合成 `.bin`） |
| `bridge_host` / `bridge_port` | string/int | `192.168.9.1` / `46000` | 上游 T40R 桥只读客户端 |
| `udp_bind_address` / `udp_port` | string/int | `0.0.0.0` / `40204` | 被动 UDP 监听 |
| `azimuth_offset_rad` | double | `0.0` | 安装方位偏置（rad）；未标定 |
| `validate_max_range_m` | double | `65.535` | 校验用最大斜距 |
| `max_points_per_frame` | int | `8192` | 校验用最大点数 |
| `status_rate_hz` | double | `5.0` | 周期状态发布频率（若实现暴露；以节点参数列表为准） |

完整实际参数表可在运行后 `ros2 param list /radar_node` 查看。

## 5. 可视化节点参数与行为

### 5.1 `marker_publisher`

| 参数 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `detections_topic` / `status_topic` / `visualization_topic` | string | `/dji_radar/detections` / `/dji_radar/status` / `/dji_radar/visualization` | 订阅/发布 |
| `frame_id` | string | `rd2484r_link` | Marker 坐标系 |
| `range_max_m` | double | `70.0` | 显示半径（动态可调，`>0.5`、`≤200`）；与数据校验上限无关 |
| `ring_step_m` | double | `10.0` | 距离环间隔；环数上限 100 |
| `gap_threshold_deg` | double | `10.0` | 缺口扇区阈值；`[0.1, 180]` |
| `max_detection_labels` | int | `12` | 最多标注多少个检测的距离/方位；`0..64` |

Marker 内容（都是 ASCII 文本，避免 RViz/Ogre 字体缺字）：

- `radar_geometry`：同心距离环 + 每 30° 辐条；`range_labels`：`10 m`、`20 m`…；`azimuth_labels`：`0`, `30`, …（相对 +X 逆时针，单位 deg，图例说明）。
- `detections`：每个存在的标签一个 `SPHERE_LIST`，点色按类别基色（UNCLASSIFIED 青、GROUND 绿、WIRE 琥珀、OBSTACLE 红），同标签内亮度随 `intensity` 归一化；仅包含 `has_cartesian=true` 的点。
- `detection_labels`：按方位等间隔抽取至多 `max_detection_labels` 个点，标注 `R <range>m A <azimuth>deg <class>`。
- `no_data`：由 `find_azimuth_gaps(points, gap_threshold_deg)` 得到缺口，绘制半透明灰色扇区；`no_data_labels`：`NO DATA <width> deg`。全 360° 覆盖的仿真不产生。
- `status_text`：来源（`SIMULATED DATA - NOT REAL RADAR` / `RECORDED REAL` / `LIVE READ ONLY`）、连接/有效状态、数据年龄、发布时刻（来自 `header.stamp`）、序号/点数/1° bin、帧率、丢包/拒绝/忽略、范围与缺口阈值、状态消息；若所有检测均为未分类则明确说明来源没有类别。
- `legend_text`：类别颜色、亮度规则、缺口说明。

Marker 状态由收到的消息内容决定；不会用当前墙钟重新估算历史数据的年龄。动态调整 `range_max_m`（以及 `ring_step_m`/`gap_threshold_deg`/`max_detection_labels`）会立即重绘，无需重启：

```bash
ros2 param set /marker_publisher range_max_m 30.0
ros2 param get /marker_publisher range_max_m
```

RViz 中若调整过 Fixed Frame/显示项，请确保使用随包安装的 `radar.rviz`；Fixed Frame 默认 `radar_world`，包含 TF 静态变换；可将 Fixed Frame 改为其他已有 TF 坐标系验证切换。

### 5.2 `pointcloud_publisher`

| 参数 | 默认 | 说明 |
|---|---|---|
| `detections_topic` | `/dji_radar/detections` | 输入 |
| `points_topic` | `/dji_radar/points` | 输出 |
| `target_frame` | `""` | 空 = 保持输入 `header.frame_id`；设置时用 tf2 查询 `target_frame <- source_frame` 并变换，查询失败则跳过该帧并限频告警 |

PointCloud2 字段：`x`, `y`, `z`, `intensity`（均 FLOAT32，little-endian，point_step=16）；无 intensity 的点写 NaN；`is_dense` 只有全部强度均有限时才为 true。不会为没有笛卡尔坐标的检测捏造点。

## 6. `diagnostics_node`

订阅 `/dji_radar/status`，每 1 s 发布 `/diagnostics`。状态级别：

- ERROR：超过 `status_timeout_ms` 未收到状态，或 `connected=false`；
- WARN：`data_valid=false`、丢帧/拒绝帧 > 0、或状态异常；
- OK：通道连接、数据有效、无丢帧/拒绝。

`values` 包含 `source_kind`、`simulated`、`connected`、`data_valid`、计数、覆盖 bin、数据年龄、点数等（以实际实现为准）。它不会把仿真/离线显示成真实雷达；`simulated` 值可用于监控区分。
