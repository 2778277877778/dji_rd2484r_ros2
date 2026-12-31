# 贡献指南

感谢你关注 RD2484R ROS 2 研究项目。提交前请先读本文件；项目欢迎**可复现、来源诚实**的协议修正、测试、文档和可视化改进。

## 1. 安全与范围红线

- 不提交或执行会**发送飞控/电机控制命令、写 CAN、写雷达内存、刷写固件、部署到雷达板卡**的代码或脚本。
- 不在未解决 `docs/hardware.md` 中引脚矛盾与供电/防护要求前，鼓励或声称可以给实物上电。
- 不提交任何 DJI 固件、固件密钥、厂商二进制、个人 Wi-Fi 凭据、抓包中的隐私信息。
- 只读在线测试也必须在你自己拥有/被授权且已做好机械与电气防护的设备上进行，并自行承担风险；本项目不提供控制路径。

## 2. 证据规则（最重要）

1. **不得伪造数据或测试结果。** 抓包必须说明来源、许可、设备/固件条件；合成数据必须带 `simulated=true` / `SIMULATION`，不得放进“真实捕获”目录。
2. **不得把推断写成事实。** 未验证字段用 `UNVERIFIED` 标记；有冲突时记录冲突来源（如连接器引脚博客 vs 网表），不要静默选择。
3. **不得伪造缺失字段。** `0x00F0` 无置信度/类别；保持 `has_confidence=false`、`NaN`、`label_known=false`，不要用幅度量改名替代。
4. **时间语义保持一致。** `header.stamp` 当前为 ROS 发布/接收时刻；真实雷达本地时钟只作为源时间字段，不伪造 UTC/硬件同步时间。
5. 修改协议时同步更新：`docs/protocol.md` + `rd2484r_core` 单元测试 + 夹具/期望值来源；若改变 ROS 消息字段，说明兼容性影响。

## 3. 开发环境与检查

- ROS 2 Lyrical Luth、C++20、Python 3.12+；不使用已 EOL 的发行版替代。
- 纯核心/工具检查（本地可用）：
  ```bash
  bash scripts/run_core_checks.sh
  ```
- ROS 工作区（已 source Lyrical 环境）：
  ```bash
  bash scripts/build_ros_workspace.sh
  source install/setup.bash
  python3 -m pytest test/test_ros_integration.py test/test_bag_roundtrip.py -q -s
  bash test/rviz_smoke.sh
  ```
- 允许的 C++ 编译器警告需清零（`-Wall -Wextra -Wpedantic`）；Python 工具优先标准库，不引入运行时网络依赖。
- 提交前 `git status` 检查：不要提交 `build/`、`install/`、`log/`、`bags/`、抓包或截图临时产物（CI artifact 除外；文档所需截图放 `docs/images/`）。

## 4. 代码组织约定

| 目录 | 约定 |
|---|---|
| `src/rd2484r_core` | 不依赖 ROS；纯函数优先；返回值 `Result<T>`；错误带 `ErrorCode` 与 offset；新增行为先写 GoogleTest |
| `src/rd2484r_core/test` | 真实夹具测试引用 `test/data/`；任何容差修改必须说明理由 |
| `src/rd2484r_msgs` | 修改字段时更新注释、`docs/ros2_topics.md`、集成测试 |
| `src/rd2484r_transport` | `open()` 以 `error` 返回失败、不抛异常；`poll()` 有界；在线传输只读（T40R 仅 HEARTBEAT） |
| `src/rd2484r_driver` | 不在回调里阻塞；坏帧/断线/EOF 不崩溃；状态必须明确来源与有效/过期原因 |
| `src/rd2484r_visualization` | Marker 文本仅 ASCII；首 Marker 为 DELETEALL；不从缺失字段造点；动态参数需校验并重绘 |
| `src/rd2484r_bringup` | 默认仿真/离线；在线入口显式、注释标明未实物验证；RViz 配置随包安装 |
| `src/dji_rd2484r_tools` | `data_inspector.py` 不依赖 ROS；`bag_analyzer.py` 优雅处理坏消息/存储回退，退出码有文档 |
| `test/` | 集成测试通过真实 `ros2 launch` 进程；不允许用 mock 消息替代全部链路；清理所有子进程；`rviz_smoke.sh` 生成截图 artifact |

## 5. 提交与 PR

- 一个提交/PR 解决一个主题；提交信息建议 `feat:`/`fix:`/`test:`/`docs:`/`chore:` 前缀。
- PR 描述请附：修改内容、影响范围、实际执行的命令与结果、**未验证项**、硬件相关变更的安全说明。
- 新增第三方资料必须更新 `THIRD_PARTY_NOTICES.md`（来源、commit、许可、SHA-256、是否修改）。
- 维护者会以“是否可复现、是否诚实标注状态、是否越过只读/安全边界”为首要审查标准。

## 6. 报告问题

请提供：环境（OS/ROS 发行版/镜像或 commit）、`ros2 --version` 或发行版版本、执行命令、最小输入/日志、期望/实际结果；若涉及硬件，说明是否真实设备（无实物时请标注 `UNVERIFIED`，不要推断为驱动缺陷）。
