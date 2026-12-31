# 开发状态、测试结果与未决问题

> 快照时间：2026-12-31（Asia/Shanghai）  
> 仓库：<https://github.com/2778277877778/dji_rd2484r_ros2>（public，MIT）  
> 本文件只记录**实际执行过**的构建/测试及其环境；未执行的明确标为未验证。

## 1. 验证环境矩阵

| 编号 | 环境 | 用途/结果 |
|---|---|---|
| E1 | Windows 10.0.26300 / MinGW g++ 16.2.0 / CMake + Ninja / Python 3.14 | 纯核心 + Python 工具：**87/87** GoogleTests、**43/43** pytest 通过（无 ROS） |
| E2 | Debian 13 Trixie 容器（`debian:13`，GitHub Actions `debian13-core`） | `apt` 安装 g++/CMake/Ninja/GTest；核心 + Python 工具：**通过** |
| E3 | 用户提供的 Debian 13 主机 HomeLAB（13.8，内核 6.12.122+deb13-amd64，无 sudo） | 用户态 RoboStack `ros-lyrical-desktop 0.13.0`：rclcpp 32.0.4、rosbag2 0.33.4（mcap/sqlite3）、rviz2 15.3.1、Python 3.14.10；conda g++ 16.2.0；colcon build **7/7 包成功**；`colcon test` **88 tests, 0 errors, 0 failures, 0 skipped**；ROS 集成 **5 passed**；rosbag2 闭环 **1 passed**。RViz 冒烟未在该主机运行（无 Xvfb/ImageMagick）。 |
| E4 | GitHub Actions `ubuntu-latest` + 官方 `osrf/ros:lyrical-desktop-full` 容器（Ubuntu 26.04 / Tier 1 官方二进制） | colcon 构建全部 7 包；`colcon test` 通过；ROS 集成、rosbag2、RViz 冒烟见 §3。**不是 Debian 13 原生安装。** |
| E5 | Debian 13 原生 Tier 3 模式 2 源码构建（Pixi，官方指引） | **未执行（UNVERIFIED）**；仅见于 `docs/installation.md` 的指引。 |

说明：E3 是“在 Debian 13 用户空间运行社区 RoboStack Lyrical 构建”，验证的是 Debian 13 内核/用户环境与这些二进制、g++、Python 的互操作；**不是** Debian 官方包或 Tier 3 源码构建。E4 是官方支持的 Ubuntu 26.04 Lyrical 环境，**不是** Debian 13。

## 2. 各阶段状态（按用户要求的顺序）

| 阶段 | 状态 | 实际交付与证据 |
|---|---|---|
| 1 研究 | **完成（RESEARCHED）** | 两上游仓库完整克隆、只读研究；`docs/upstream_research.md`、`docs/hardware.md`、`docs/protocol.md`、`docs/procurement_checklist.md`；没有运行上游主动控制脚本。 |
| 2 技术可行性报告 | **完成** | `docs/feasibility_report.md`（预算、风险、阶段计划、结论）。 |
| 3 环境验证 | **完成到可验证边界** | E1/E2/E3/E4 已执行；Debian 13 上无 sudo、Trixie 无 `ros-lyrical-*` 核心 apt 包；E3 用用户态 RoboStack 实际完成构建与测试；E5 官方 Tier 3 源码构建未执行并明确标注。 |
| 4 项目目录 | **完成（IMPLEMENTED）** | Git 仓库已初始化并推送 GitHub；7 个 colcon 包 + `test/` + `docs/` + `scripts/` + CI；MIT 许可与第三方声明。 |
| 5 消息 | **IMPLEMENTED / TESTED** | `dji_rd2484r_msgs`：`RadarDetection`、`RadarDetectionArray`、`RadarStatus`；包含 `has_confidence`、`has_intensity`、`has_secondary_metric`、`has_cartesian`、`label_known`、`simulated`、`source_kind`、`data_age_ms` 等缺失/来源标记；所有 ROS 环境编译生成并通过集成测试。 |
| 6 离线读取 + 核心解析 | **IMPLEMENTED / TESTED** | `rd2484r_core` C++20：CRC8/CRC16/CRC32、DUML V2、`0x00F0` 19+12N、T40R、校验、坐标、序号/时间戳跟踪、仿真；真实 60 帧夹具 **60/60** 解析且逐帧对拍上游期望值。`data_inspector.py` 独立 Python 实现检测真实夹具 **60 accepted / 0 rejected / 15,418 点**。 |
| 7 解析框架 | **IMPLEMENTED / TESTED** | 空/截断/错 magic/错长度/坏 CRC8/CRC16/坏 sum8/非法字段/超限点数/重复与缺口/时间戳回绕与跳变均有自动化测试；坏帧计数并继续，不崩溃；软件异常恢复验证：离线坏路径仍发布错误状态（集成测试）。 |
| 8 仿真发布 | **IMPLEMENTED / SIMULATED / TESTED** | `radar_node`（`simulation` 模式，10 Hz 默认，可配 seed/rate/drop）；436 合成点/帧、360° 覆盖、4 类标签（UNCLASSIFIED/GROUND/WIRE/OBSTACLE）；状态标明 `SIMULATED DATA - NOT REAL RADAR`。**所有合成数据均为 SIMULATED，不是真实雷达结果或性能。** |
| 9 RViz2 可视化 | **IMPLEMENTED / TESTED（内容与冒烟）** | `marker_publisher`：距离环、30° 方位刻度、SPHERE_LIST 类别色 + 强度亮度、距离/方位文本、盲区扇区、状态/来源/更新时间/数据年龄/计数、图例；`range_max_m` 等动态参数经标准参数服务修改后即时重绘（集成测试验证成功与非法值拒绝）。`pointcloud_publisher`：仅发布 `has_cartesian` 有限点，字段 x/y/z/intensity，支持可选 tf2 重定位。Marker/PointCloud 断言在 E3/E4 通过；RViz 截图见 §3。 |
| 10 rosbag2 | **IMPLEMENTED / TESTED** | 真实 `ros2 bag record --topics ...` → `ros2 bag info` → `bag_analyzer.py --json`（含兼容 `read_next_ext` 与 `rclpy.serialization`）→ `viewer.launch.py` + `ros2 bag play` 重建 Marker/PointCloud/诊断；E3/E4 通过。 |
| 11 测试 | **IMPLEMENTED / TESTED（本地/主机/CI）** | 核心 GoogleTest 87；工具 pytest 43；ROS 集成 5；rosbag 闭环 1；RViz 冒烟脚本；CI workflow。见 §3。 |
| 12 采购/硬件文档 | **文档完成；硬件阶段未启动** | `docs/procurement_checklist.md`（BOM、价格日期、预算）、`docs/hardware.md`（接口、未知项、安全与 bring-up 前提）。不购买、不上电。 |

### 2.1 相对最初愿望已交付 / 缩减 / 未做

- **已交付**：ROS 2 标准消息与 rclcpp 驱动、离线真实解析、合成仿真、RViz2 360° Marker+PointCloud、rosbag2 闭环、诊断、核心/工具/集成/冒烟测试、完整研究/采购文档、CI。
- **仅代码/未实物验证**：在线被动 UDP 40204 与 T40R 桥只读客户端（仅 HEARTBEAT）；集成测试验证了“无雷达时监听/等待/拒绝伪造数据”的行为及仅构建心跳/解析帧，**没有真实雷达或桥接板联调**。
- **未实现**：`0x1E61` 解码、顶面 9876 热力图、侧面 9877 内存流、CAN/motor、驱动/固件安装、Web UI、硬件自动配置、运动补偿、类别分类器。它们不在首版数据链路内，未用猜测接口填充。
- **环境限制**：Debian 13 官方 Tier 3 全量源码构建未执行；用户主机无 sudo/Docker 权限，改用用户态 RoboStack 达到实际构建与测试；主机未运行 RViz 冒烟。

## 3. 实测结果与可复现证据

### 3.1 本地 Windows（E1）

```text
cmake -S src/rd2484r_core -B build_local -G Ninja -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build_local
ctest --test-dir build_local --output-on-failure
  -> 100% tests passed, 0 tests failed out of 87   (Total Test time real 2.53 sec)

python -m pytest test/test_tools.py -q
  -> 43 passed in 5.66 sec
```

覆盖重点：真实夹具 60 帧外层 CRC、内层 sum8、逐帧 expected 对拍；非法输入；T40R 拆包/重同步；序号/时间戳；仿真确定性、四类、360°；`data_inspector` JSON/CSV/退出码。

### 3.2 Debian 13 主机 HomeLAB（E3，RoboStack）

- 环境实际版本：`ros-lyrical-desktop 0.13.0`、`ros2-rclcpp 32.0.4`、`ros2-rosbag2 0.33.4`、`ros2-rviz2 15.3.1`、`ros2-desktop 0.13.0`、`python 3.14.10`、`gxx_linux-64 16.2.0`、`ros2-ament-cmake 2.8.9`。安装来源 `https://prefix.dev/robostack-lyrical` + `conda-forge`，安装到 `~/rd2484r-work/rosenv`；`micromamba run -p <env>` 可运行。
- 构建（g++ 16.2 + Ninja；工作区从该 commit 的 `git archive` 复制）：
  ```text
  Finished <<< dji_rd2484r_msgs [45.7s]
  Finished <<< dji_rd2484r_tools [5.13s]
  Finished <<< dji_rd2484r_core [1min 2s]
  Finished <<< dji_rd2484r_transport [11.5s]
  Finished <<< dji_rd2484r_driver [51.4s]
  Finished <<< dji_rd2484r_visualization [1min 8s]
  Finished <<< dji_rd2484r_bringup [0.90s]
  Summary: 7 packages finished
  ```
- `colcon test`：`Summary: 88 tests, 0 errors, 0 failures, 0 skipped`，`TEST_RC=0`（87 core GoogleTests + `test_offline_transport`）。
- `python -m pytest test/test_ros_integration.py -q -s`：`5 passed`（仿真全链路、真实抓包回放、坏路径、丢帧注入、只读 UDP 监听）。
- `python -m pytest test/test_bag_roundtrip.py -q -s`：`1 passed`（真实录制→分析→回放重建）。
- 限制：主机无 X 显示、Xvfb 与 ImageMagick，未在此运行 `rviz_smoke.sh`；无真实雷达硬件。

### 3.3 GitHub Actions（E2/E4）

- CI 工作流：[ci.yml](../.github/workflows/ci.yml)。**代码验证运行**：[run 52965267147](https://github.com/2778277877778/dji_rd2484r_ros2/actions/runs/52965267147)，commit `200d91ff45d7dbb6c325b876e622dd657180fec6`，两个 job **全部 success**。其后提交只涉及文档、截图、`.gitignore` 与辅助安装/检查脚本，不修改任何包源码、消息或测试文件；最终 HEAD 可能领先于该验证提交。
  - `debian13-core`：**success**（Debian 13 容器内核心 87 项 GoogleTest + Python 工具 43 项 pytest）。
  - `ros-lyrical`：**success**（官方 Lyrical desktop-full 容器内构建 7 包、`colcon test` 88 tests、ROS 集成 5 passed、rosbag2 闭环 1 passed、RViz 冒烟通过）。
- `debian13-core` job：Debian 13 容器内执行 `cmake`/`cmake --build`/`ctest` 与 `python3 -m pytest test/test_tools.py -q`。
- `ros-lyrical` job：官方 `osrf/ros:lyrical-desktop-full` 容器内 `colcon build --symlink-install`、`colcon test`、`pytest test/test_ros_integration.py`、`pytest test/test_bag_roundtrip.py`、`bash test/rviz_smoke.sh`。
- **RViz 冒烟实际结果**：`test/rviz_smoke.sh` 在私有 Xvfb（1600×1000×24）下启动完整仿真 + RViz2 并成功截图；artifact `ros-lyrical-artifacts` 中原始截图为 `rviz_simulation.png`（1600×1000，206,432 bytes），唯一颜色数检查通过并归档为 [docs/images/rviz_simulation.png](images/rviz_simulation.png)（裁剪 RViz 窗口 1500×900）。RViz 日志（[docs/testing_rviz_ci.log](testing_rviz_ci.log)）显示 MarkerArray 与 PointCloud2 状态 OK、订阅 `/dji_radar/visualization` 与 `/dji_radar/points`、OpenGL 4.6、所有进程正常退出；截图实际可见类别色点、360° 环/刻度、检测距离/方位标注、图例与 `SIMULATED DATA - NOT REAL RADAR` 状态块（截图底部显示 31 fps）。日志中有一条首次启动 `/github/home/.rviz2/persistent_settings` 不存在的非致命提示，不影响图形渲染；这是 Xvfb + 软件 GL 环境的结果，不代表真实 GPU/桌面验收。
- artifact 中还包含 3.9 秒录制生成的 `simulation_demo_bag/0_simulation_demo_bag_*.mcap`（1,979,527 bytes）与 `metadata.yaml`、录制/回放日志；本地下载产物不提交仓库（`artifacts/` 已忽略）。

## 4. 真实夹具复核（独立于上游测试）

- 文件：`test/data/qiaoen_real_0x00f0_frames.bin`（SHA-256 `b25de0c97d16fca45dded0016f32d4e036d9330a58a1de1803f211d55692081a`），`..._expected.txt`（`fde3251753ad870105ce467ceea97577b6aad63e0cc6b766e70b3c897a1fed85`）。来源见 `THIRD_PARTY_NOTICES.md`。上游声称该夹具来自真实 pcap；本项目无法访问私有 pcap，但可验证其字节与期望值一致。
- 结果：60 datagrams → 60 accepted / 0 ignored / 0 rejected；15,418 点；seq 37960–38019；每帧 230–281 点（均值 ≈256.97）；60/60 外层 CRC8+CRC16 与内层两道 sum8 通过。
- 统计：原始方位 1.031–5.204 rad（59.07°–298.17°）→ 121° 左右无数据弧；规范化方位 −3.118…3.141 rad；俯仰 −1.03419…+0.92081 rad；斜距 1.308–62.691 m；c3 28–6978；c4 4–652；c5 7610–39863 µs；z>0 8315 点、z<0 7103 点。
- 覆盖率：1° bin 单帧命中 77–95 个（点云在 239° 范围内较稀疏），60 帧合并 178 个；最大回波间隔 120.9°（跨 0°）；与“121° 无数据扇区”一致。Marker 的缺口阈值 10° 会把稀疏采样产生的 >10° 间隔也画出来，这是数据缺口而非硬件损坏结论。
- 字段：全部 `UNCLASSIFIED`、`label_known=false`、`confidence=NaN`、`has_confidence=false`、`has_intensity=true`（c3 原值）、`has_secondary_metric=true`（c4 原值）、`has_source_time=true`（c5）。`x,y,z` 由 az/el/range 按 FLU 公式计算。**没有真实类别/置信度/UTC 时间。**

## 5. 未验证 / 未决问题（必须保留）

1. **真实雷达在线接入未验证**：`hardware_udp` / `hardware_bridge` 未连接真实 RD2484R 或 T40R 桥；协议/时序/重连/UDP 分片/防火墙/网卡配置均可能需调整。上游 T40R 桥的 `send_heartbeat` 语义以现有源码为准，未与实物核对。
2. **物理接口/安全**：引脚定义博客 vs 网表矛盾；供电峰值/瞬态未知；电机上电风险；防护罩/急停/隔离未验证。未购买、未接线、未上电。
3. **字段未决**：`c3`/`c4` 物理意义与校准；`c1` 文档里的极角 vs 仰角历史错误；安装零位/手性/偏置；`c2` 在 65.536 m 的回绕；360° 内 121° 缺口的原因；不同固件版本兼容性。
4. **`0x1E61`/顶面/侧面内存流**：首版不解码，也不以它们作为真实数据源；`1E61` 子类型不能当分类真值。
5. **Debian 13 官方 Tier 3 源码构建**：未执行；RoboStack 构建不是 Debian 原生包，版本稍滞后（rclcpp 32.0.4 等）。官方 Ubuntu 26.04 容器结果不等价于 Debian 13 原生桌面测试。
6. **RViz 截图只证明** Xvfb + 软件 GL 下的加载与画面非空；不代表真实 GPU/桌面视觉质量或人工验收；若 CI 最终未通过，会在 §3 更新失败原因，而不是标记完成。
7. **性能/稳定性**：未做长时间运行、内存泄漏、CPU/队列饱和、DDS 跨机/丢包压力、10 Hz 以上/高密度点云性能测量；当前 436 点/帧仿真与 60 帧回放仅用于功能验证。不可把 `rate_hz` 当雷达性能。
8. **Windows 仅纯核心/Python 工具**；ROS 2 节点/launch/RViz 不在 Windows 上构建或运行。

## 6. 复现命令汇总

```bash
# 核心与工具（任何 C++20 / Python 3 环境）
bash scripts/run_core_checks.sh

# 已 source ROS 2 Lyrical 环境（官方容器 / RoboStack / 源码构建）
bash scripts/build_ros_workspace.sh
source install/setup.bash
python3 -m pytest test/test_ros_integration.py -q -s
python3 -m pytest test/test_bag_roundtrip.py -q -s
bash test/rviz_smoke.sh

# 手工演示
ros2 launch dji_rd2484r_bringup simulation.launch.py
ros2 launch dji_rd2484r_bringup replay.launch.py
```

CI 中实际执行的是等价命令，并上传 `artifacts/**`（录制 bag、launch 日志、RViz 截图）。详细测试定义见 `docs/testing.md`。

## 7. 许可与来源

- 本项目代码 MIT（`LICENSE`）。
- 真实夹具来自 `qiaoen_python/RD2484R`（MIT），版权与来源见 `test/data/LICENSE.qiaoen_RD2484R` 与 `THIRD_PARTY_NOTICES.md`；夹具未修改。
- 不包含 DJI 固件/厂商二进制/凭据；上游代码未复制到本仓库（仅作为逆向事实来源并引用）；上游控制脚本从未在本项目执行。
