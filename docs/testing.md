# 测试说明与证据口径

> 实际测试通过数、运行链接与日期见 [development_status.md](development_status.md)。本文件说明“测什么、怎么测、没测什么”。

## 1. 测试分层

| 层 | 命令/位置 | 覆盖 | 不覆盖 |
|---|---|---|---|
| C++ 核心单元测试（GoogleTest） | `ctest --test-dir build_core --output-on-failure` 或 colcon test | 87 项：CRC、DUML V2、`0x00F0`、T40R、校验、序号/时间戳、坐标、仿真 | 真实硬件、ROS、RViz、性能极限 |
| Python 工具测试（pytest） | `python3 -m pytest test/test_tools.py -q` | `data_inspector.py` 真实夹具统计、CLI/JSON/CSV、坏输入、未知 msg、合法空帧、可选 bag analyzer 基础；43 项 | `bag_analyzer.py` 需 ROS 环境的实际读取（由 rosbag 集成测试覆盖） |
| ROS 2 集成测试（pytest + rclpy + `ros2 launch`） | `python3 -m pytest test/test_ros_integration.py -q -s` | 仿真全链路、话题/字段/QoS、Marker/PointCloud、动态参数、诊断、真实抓包回放及 EOF/stale、坏路径、丢帧注入、UDP 被动监听 | 真实雷达、真实 T40R 桥、GUI 交互 |
| rosbag2 闭环 | `python3 -m pytest test/test_bag_roundtrip.py -q -s` | `ros2 bag record` → `bag info`/`bag_analyzer --json` → `viewer.launch` + `ros2 bag play` 重建 Marker/PointCloud/诊断 | 长期录制、存储写满、MCAP 损坏恢复 |
| RViz2 冒烟 | `bash test/rviz_smoke.sh` | 在 Xvfb 下启动完整仿真 + RViz2（`radar.rviz`）、截图非空/非纯色、关键错误日志检查 | 人工视觉审美、交互操作、真实 GPU 兼容矩阵 |
| 硬件只读传输 | 集成测试中的 `hardware_udp` 监听；核心单测 T40R | 无雷达时监听/等待状态、T40R 帧构建/解析/心跳、重同步 | **任何真实 RD2484R 联调** |

## 2. 核心测试的真实数据依据

- 输入：`test/data/qiaoen_real_0x00f0_frames.bin`，SHA-256 `b25de0c97d16fca45dded0016f32d4e036d9330a58a1de1803f211d55692081a`；期望值 `test/data/qiaoen_real_0x00f0_expected.txt`，SHA-256 `fde3251753ad870105ce467ceea97577b6aad63e0cc6b766e70b3c897a1fed85`。两个文件原样来自 `qiaoen_python/RD2484R`（MIT），本项目没有修改其内容；来源说明见 `THIRD_PARTY_NOTICES.md`。
- 60 个长度为前缀的 UDP 负载全部外层 V2 CRC、内层 19 字节头/记录 sum8 校验通过；总数 15,418 点；seq 37960–38019；逐帧对拍 `expected.txt` 的 seq/点数/`az0/el0/r0/c30/c50/rpm`。
- 关键语义断言：真实点无类别/置信度（`label_known=false`、`confidence=NaN`、`has_confidence=false`）；真实覆盖仅 239° 左右，1° bin 命中 77–95/帧（合并 178）；最大缺口约 121° 跨 0°。
- 异常测试不依赖真实坏抓包：空输入、截断、magic/mask/长度/CRC 错误、坏 sum8、非法方位/俯仰/距离、超限点数、序号缺口/回绕/重复、时间戳回绕/停滞/跳变等由明确构造的输入验证。

## 3. “通过”的标准

- C++ 测试：CTest 0 失败退出；Python pytest 所有收集项通过；不允许 skip 被当成 pass。
- ROS 集成：真实进程经 `ros2 launch` 启动；测试节点只通过 DDS 话题观察，不使用 mock 注入替代全链路；失败时打印完整 launch log 尾部与话题计数。测试结束必须清理进程组（SIGINT→TERM→KILL）。
- rosbag2：必须由 `ros2 bag record` 真正生成 bag 目录，`ros2 bag info` 和 `bag_analyzer.py --json` 读取成功，`rosbag2_py` 实际解码无错误；随后用 `viewer.launch.py` + `ros2 bag play` 重建派生话题并断言内容。
- RViz：`rviz_smoke.sh` 必须生成真实 Xvfb 截图（`artifacts/rviz_simulation.png`），`identify` 统计唯一颜色数 ≥100，且 launch 日志无关键错误（进程死亡/配置载入失败/Traceback 等）。Mesa/Xvfb 的无害 GL 警告不判失败，但日志原样上传 artifact 供审查。

## 4. 如何本地运行

```bash
# Linux/macOS，纯核心 + 工具
bash scripts/run_core_checks.sh
# 需要 curl/网络拉取 GTest 或使用系统 libgtest-dev；Windows 用同等 cmake/ctest + Python pytest

# ROS 环境（source 后）
source install/setup.bash
python3 -m pytest test/test_ros_integration.py -q -s
python3 -m pytest test/test_bag_roundtrip.py -q -s
bash test/rviz_smoke.sh
```

CI（`.github/workflows/ci.yml`）在每次 push/PR 执行 `debian13-core`（Debian 13 容器中的纯 C++/Python 检查）与 `ros-lyrical`（官方 Lyrical desktop-full 容器中的构建、colcon test、ROS 集成、rosbag2 闭环、RViz 冒烟），并把截图/日志/测试 bag 作为 `ros-lyrical-artifacts` 上传。

## 5. 明确未验证（不得写成通过）

- 任何真实 RD2484R 硬件：在线收包、真实旋转、CAN、T40R 桥固件版本、Wi-Fi 驱动、温度/功耗、真实点云标定/性能。
- 真实点云方位零位、手性、安装偏置；`c2` 回绕消歧；`c1`/`c2` 在极端值下的物理解释。
- RViz2 在真实桌面 GPU/不同 Qt 主题下的外观；CI 只证明 Xvfb + 软件 GL 下可加载并渲染出非空白画面（若最终运行结果如此）。
- 长期稳定性、内存/CPU 上限、DDS 多机/无线性能、安全认证。
- Debian 13 原生 Tier 3 全量源码构建（若未完成，状态中明确标出）。
