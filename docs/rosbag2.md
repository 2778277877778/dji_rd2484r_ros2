# rosbag2 录制、分析与回放

> 状态：录制/回放命令与 `bag_analyzer` 已实现；在 CI 的 ROS 2 Lyrical 环境中执行真实录制-读取-回放集成测试（结果见 `docs/development_status.md`）。

## 1. 录制哪些话题

| 话题 | 类型 | 是否建议录制 | 说明 |
|---|---|---|---|
| `/dji_radar/detections` | `dji_rd2484r_msgs/msg/RadarDetectionArray` | **是** | 完整检测、来源信息与缺失标记，是回放的核心 |
| `/dji_radar/status` | `dji_rd2484r_msgs/msg/RadarStatus` | **是** | 连接/有效/丢包/拒绝/更新时刻/来源 |
| `/dji_radar/points` | `sensor_msgs/msg/PointCloud2` | 可选 | 可由检测和录制时的可视化节点重建，但录制它可直接用于其它点云工具 |
| `/dji_radar/visualization` | `visualization_msgs/msg/MarkerArray` | 否 | 由 `marker_publisher` 根据前两个话题重建，体积大且含显示参数；需要精确复现视图时可额外录 |
| `/diagnostics` | `diagnostic_msgs/msg/DiagnosticArray` | 否 | 派生健康状态 |

所有消息的 `header.stamp` 都是发布时的 ROS 接收/处理时间；真实雷达硬件时间并未同步到 UTC。录制使用系统当前 ROS 时间源；如果用户在自己的环境中启用了 `use_sim_time`，应在录制和回放两端一致设置。

## 2. 快速录制

终端 1（先 source 工作区）：

```bash
source install/setup.bash
ros2 launch dji_rd2484r_bringup simulation.launch.py rviz:=false
```

终端 2（仓库根目录；新的 bag 目录不能已存在）：

```bash
source install/setup.bash
mkdir -p bags
ros2 bag record -o bags/simulation_demo \
  --topics /dji_radar/status /dji_radar/detections /dji_radar/points
# 录制数秒后按 Ctrl-C；默认存储插件由发行版决定（Lyrical 默认 mcap）。
```

回放真实抓包并录制（可选，验证真实来源数据）：

```bash
ros2 launch dji_rd2484r_bringup replay.launch.py rviz:=false loop:=true
# 另一终端：
ros2 bag record -o bags/real_capture_replay --topics /dji_radar/status /dji_radar/detections /dji_radar/points
```

注意：这录制的是“真实抓包的回放经过 ROS 发布后的结果”，`source_kind=RECORDED_REAL`；它不是现场在线雷达的原始 UDP 包。若需保存原始 UDP 负载，应另行使用网络抓包工具，本项目不提供抓包/注入工具。

## 3. 查看 bag 内容

```bash
ros2 bag info bags/simulation_demo
ros2 run dji_rd2484r_tools bag_analyzer.py bags/simulation_demo
ros2 run dji_rd2484r_tools bag_analyzer.py bags/simulation_demo --json
# 也可以直接运行源码脚本（无需 colcon 安装）：
python3 src/rd2484r_tools/scripts/bag_analyzer.py bags/simulation_demo --expect-topic /dji_radar/detections
```

`bag_analyzer.py` 基于 `rosbag2_py` + `rosidl_runtime_py`，读取 bag 后统计每个话题的类型/消息数/时间范围，并针对 `RadarStatus`、`RadarDetectionArray`、`PointCloud2`、`MarkerArray` 汇总有效帧数、丢包计数、来源、标签分布、点数、点云字段等；`--expect-topic` 可重复，用于脚本化检查。没有匹配的预期话题、bag 为空或无法打开时退出非零。它不修改 bag。

## 4. 回放并重建 RViz2 可视化

`/dji_radar/visualization` 与 `/diagnostics` 是派生话题，不依赖 bag 里存有它们：`viewer.launch.py` 只启动可视化、点云、诊断与静态 TF 节点，等待回放的数据话题。

终端 1：

```bash
source install/setup.bash
ros2 launch dji_rd2484r_bringup viewer.launch.py
```

终端 2：

```bash
source install/setup.bash
ros2 bag play bags/simulation_demo
# 可循环/变速：
ros2 bag play bags/simulation_demo --loop --rate 2.0
```

- Marker 状态文本里的时间截、`data_age_ms`、丢包计数等是**录制当时**的状态，不随回放当前时间重新计算；因此回放中“data age”显示的是当时值，不会被误报为一直在增长。
- 回放的 `/dji_radar/points` 若在 bag 中被录制，会直接重放；若没有录制，`pointcloud_publisher` 会从回放的 `/dji_radar/detections` 重新生成。
- RViz2 Fixed Frame 默认 `radar_world`，`viewer.launch.py` 启动 `radar_world -> rd2484r_link` 静态 TF。
- bag 中消息的 `header.stamp` 是过去时间；RViz 默认使用当前 ROS 时间且 TF 静态，所以显示正常。若使用 `--clock`/`use_sim_time`，请确保所有节点的时间源一致；本项目集成测试使用默认墙钟模式。

## 5. 录制与回放的可重复性

- 仿真场景由 `sim_seed` 与帧序号确定；相同 seed/rate/运行时序下，点内容可重复，但 bag 中的实际墙钟时间戳与帧数取决于运行时间。
- 真实抓包夹具固定为 60 帧；`replay.launch.py` 默认循环。录制它得到的帧数取决于启动/停止时机；集成测试用 `loop:=false` 精确验证 60 帧、seq 37960–38019、15,418 个点。
- rosbag2 的底层存储默认在 Lyrical 为 MCAP（`rosbag2_storage_default_plugins` 提供 `mcap`/`sqlite3`）；`bag_analyzer.py` 自动探测默认存储并带有 `sqlite3` 回退。若你的安装缺少 MCAP 插件，可显式指定 `ros2 bag record --storage sqlite3 ...`。

## 6. 自动化测试覆盖

`test/test_bag_roundtrip.py`（在官方 Lyrical 容器或用户真实 Lyrical 环境中执行）：

1. 启动仿真 → 录制 `/dji_radar/status`、`/dji_radar/detections`、`/dji_radar/points`；
2. 用 `ros2 bag info` 与 `bag_analyzer.py --json` 验证消息数、类型、`simulated=true` 与标签；
3. 启动 `viewer.launch.py rviz:=false` 并用 `ros2 bag play` 回放，被动订阅确认收到并重建了 MarkerArray、PointCloud2 和 DiagnosticArray。

实际通过情况与运行环境记录在 `docs/development_status.md`，不会把未执行步骤写成通过。
