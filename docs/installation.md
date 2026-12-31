# 安装与运行环境（Debian 13 / ROS 2 Lyrical）

> 事实核查日期：2026-12-28 至 2026-12-31。环境状态会变化；以下区分“已实际验证”“文档建议”“未执行”。

## 1. 结论速览

| 环境 | 状态 | 说明 |
|---|---|---|
| Windows + MinGW g++ 16.2 + CMake/Ninja | **TESTED（仅纯核心 + Python 工具）** | 87 GoogleTests、43 pytest；没有 ROS |
| Debian 13 Trixie 容器 + g++/CMake/Ninja/libgtest-dev | **TESTED（纯核心 + Python 工具）** | GitHub Actions `debian13-core` job 实际构建/测试；不安装 ROS |
| 官方 `osrf/ros:lyrical-desktop-full` 容器（Ubuntu 26.04） | **TESTED（完整 ROS 栈，CI）** | 官方 Tier 1 Lyrical 环境；结果见 `development_status.md` |
| 用户提供的 Debian 13 主机（`homelab-dev`，100.104.186.78） | **部分验证 / 限制见 §4** | 无 sudo；系统 apt 无 `ros-lyrical-*` 核心二进制包；不能把它写成“系统级 ROS 已安装” |
| Debian 13 + RoboStack `robostack-lyrical` | **用户态可选路径** | 社区 conda 包，非 Debian 原生包；见 §3.2 与实际状态 |
| Debian 13 + 官方 Tier 3 源码构建（Pixi） | **未在本项目执行；官方认可路径** | 见 §3.1；不可把容器通过等同于源码构建通过 |

## 2. 为什么 Debian 13 不能直接 `apt install ros-lyrical-*`

- ROS 2 Lyrical Luth（2026-05 发布，LTS 至 2031-05）官方 *Supported Platforms* 把 **Debian Trixie 13 amd64 列为 Tier 3**，并写明 **Tier 3 必须从源码构建**。REP 2000 定义 Tier 3：开发团队不在该平台运行单元测试或其他测试。
- 直接查询 `http://packages.ros.org/ros2/ubuntu/dists/trixie/main/binary-amd64/Packages.gz`（2026-12-28）：只有 **78 个基础设施/构建工具/ros-apt-source 包**，没有任何 `ros-lyrical-*` 核心包（无 `ros-lyrical-rclcpp` / `ros-lyrical-rviz2` / `ros-lyrical-rosbag2` / `ros-lyrical-ros-base`）。`ros2-apt-source` 的 README 也写明 Trixie 仅为 “Testing with Infra pkgs since no debs available”。
- **不要**在 Debian 13 上尝试 `sudo apt install ros-lyrical-desktop` 并期望成功。官方 Docker 镜像 `ros:lyrical*` / `osrf/ros:lyrical-desktop-full` 的根文件系统是 **Ubuntu 26.04 Resolute**，不是 Debian 13。
- 其他发行版：Jazzy/Kilted 不官方支持 Debian Trixie；Kilted 已于 2026-11-30 EOL；Humble/Iron 已 EOL 或临近 EOL。因此目标仍为 Lyrical。

## 3. 在 Debian 13 上获得可用 Lyrical 的三种方式

### 3.1 官方 Tier 3 源码构建（推荐用于“真正 Debian 13 原生 Lyrical”目标；本项目未执行）

按官方文档的 Pixi 路径（来源：ROS 2 Lyrical *Ubuntu-Development-Setup-Pixi*，明确列出 Debian Trixie 13 为 Tier 3）：

- 文档：<https://docs.ros.org/en/lyrical/Get-Started/Installation/Alternatives/Ubuntu-Development-Setup-Pixi.html>
- 上游 `pixi.toml`：<https://github.com/ros2/ros2/blob/lyrical/pixi.toml>
- 上游 `ros2.repos`：<https://github.com/ros2/ros2/blob/lyrical/ros2.repos>

要点（执行前请以官方文档当前版本为准，本项目**没有实际完成**这一整套构建）：

1. 安装 Pixi 与 `vcstool`/`colcon`/`rosdep`（Pixi 环境提供 conda-forge 依赖）。
2. 获取 Lyrical 的 `pixi.toml` + `ros2.repos`，`pixi install` 后 `vcs import --input ros2.repos src`。
3. 在 Pixi 环境中 `rosdep install --from-paths src --ignore-src --rosdistro lyrical -y`（Debian 上按官方说明跳过不适用项），然后 `colcon build --merge-install`。
4. 在该环境中 source 构建出的 `install/setup.bash`，再按 §5 构建本项目工作区并运行测试。

风险/说明：官方 Tier 3 平台没有上游测试保证；首次构建耗时长（Qt6/RViz/Ogre 等）；上游无随仓库 lockfile，不是逐位可复现；源码构建仍可能需要安装 Debian 开发包（无 sudo 主机无法完成系统依赖部分）。

### 3.2 RoboStack Lyrical（免 sudo、用户态、社区二进制）

RoboStack 当前提供独立频道 `https://prefix.dev/robostack-lyrical`，包含 `ros-lyrical-desktop 0.13.0`（Linux x86-64，glibc ≥2.28；Debian 13 glibc 2.41 满足）。2026-12-28 观察到的版本略滞后上游：rviz2 15.3.1、rosbag2 0.33.4、rclcpp 32.0.4（上游分别 15.3.3、0.33.6、32.0.8）；其 Python 构建为 3.12/3.14，不是系统 3.13。**这是社区 conda 构建，不是 Debian 官方包，也不能验证 Debian 的 apt 依赖解析/ABI。**

示例（`micromamba` 已安装时；本仓库附 `scripts/setup_robostack_lyrical.sh` 作为起点）：

```bash
micromamba create -y -p "$HOME/ros-lyrical-env" \
  -c https://prefix.dev/robostack-lyrical -c conda-forge ros-lyrical-desktop
# 进入该环境（shell hook 方式之一）：
eval "$(micromamba shell hook --shell bash)"
micromamba activate "$HOME/ros-lyrical-env"
ros2 --help
```

同一前缀还需 `colcon-common-extensions`、`ninja`、`gxx_linux-64`、`gcc_linux-64`、`pytest` 才能编译本项目（本仓库的 `scripts/setup_robostack_lyrical.sh` 已把这些放进同一条 `micromamba create` 命令；`ros-lyrical-desktop` 本身不含编译器/colcon）。启用该环境后，`scripts/build_ros_workspace.sh` 会自动选用 Ninja。

首次下载约 762 MB 安装包（实际缓存更大），视网络条件可能非常慢。若你的网络无法完成，请改用官方容器或自行配置镜像，不要把未完成的安装报告为成功。**本机/主机的实际完成情况见 `development_status.md`。**

### 3.3 官方容器（CI 使用；最省事，适合验证 ROS 接口，不是 Debian 13 原生）

```bash
docker run --rm -it --name rd2484r-lyrical \
  -v "$PWD":/workspace -w /workspace \
  osrf/ros:lyrical-desktop-full bash
# 容器内：
apt-get update && apt-get install -y python3-pytest xvfb imagemagick x11-apps mesa-utils libgl1-mesa-dri
source /opt/ros/lyrical/setup.bash
colcon build --symlink-install --cmake-args -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_TESTING=ON
source install/setup.bash
```

- 官方镜像标签（Docker Hub 查询存在）：`ros:lyrical`、`ros:lyrical-ros-base`、`osrf/ros:lyrical-desktop`、`osrf/ros:lyrical-desktop-full`。
- 本仓库 CI 的 `ros-lyrical` job 使用此镜像（需要 Docker daemon；用户提供的 Debian 13 主机上 `dev` 用户不在 docker 组，且无 sudo）。
- 在 Ubuntu 26.04 Tier 1 容器中通过，说明 ROS 接口/代码在该官方 Lyrical 环境可用；**不证明 Debian 13 原生桌面栈已验证**。

## 4. 用户提供的 Debian 13 主机：环境记录

主机（2026-12-28 核查）：`homelab-dev` = `100.104.186.78`，Debian GNU/Linux 13 trixie（13.8），内核 `6.12.122+deb13-amd64`，4 核、约 14 GiB 内存、约 93 GB 可用磁盘；用户 `dev`；**没有免密 sudo**，不在 `docker` 组；初始无 gcc/g++/cmake/colcon/ROS/pip。

- 已安装用户态 `micromamba 2.10.0`（`~/.local/bin/micromamba`，`MAMBA_ROOT_PREFIX=~/.local/share/mamba`）。
- `packages.ros.org`、conda-forge、prefix.dev 可访问；GitHub Release 大文件极慢。最终在 2026-12-31 成功完成用户态 RoboStack 安装：`~/rd2484r-work/rosenv` 中 `ros-lyrical-desktop 0.13.0`（rclcpp 32.0.4、rosbag2 0.33.4、rviz2 15.3.1、Python 3.14.10），并补装 `colcon-common-extensions`、`ninja`、`gxx_linux-64 16.2.0`、`pytest`。
- 在该环境用 `micromamba run -p ~/rd2484r-work/rosenv <command>` 成功构建全部 7 个包，并运行 `colcon test`（88 tests）与集成/rosbag 测试全部通过；过程与版本见 `development_status.md`。
- 首次安装曾因会话/网络中断未完成，清理前缀后重试成功；如遇下载失败可重试，不要把它误报为已安装。
- 因无 sudo、无 Docker 权限且 Trixie 无 ROS 核心二进制包，未在该主机完成系统级 ROS 2 安装；不冒充完成。
- 系统级源码构建（§3.1）需要 sudo 安装大量 Debian 开发依赖；本轮未执行。

## 5. 在本项目工作区构建与测试

### 5.1 仅纯核心 + Python 工具（无需 ROS）

```bash
# Debian/Ubuntu 系统依赖（需管理员）：
sudo apt-get install -y build-essential cmake ninja-build libgtest-dev python3-pytest
bash scripts/run_core_checks.sh
```

CMake 配置若找不到系统 GTest，会自动通过 FetchContent 拉取 googletest v1.18.0（需网络；离线环境可用 `-DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=<路径>`）。Windows 上用 Ninja + MinGW g++ 同理。

### 5.2 完整 ROS 2 Lyrical 工作区

在已 source Lyrical 环境（官方容器 / 源码构建 / RoboStack）的 shell 中：

```bash
cd dji_rd2484r_ros2
bash scripts/build_ros_workspace.sh
source install/setup.bash
ros2 launch dji_rd2484r_bringup simulation.launch.py
```

`scripts/build_ros_workspace.sh` 执行 `colcon build --symlink-install --cmake-args -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_TESTING=ON`，随后 `colcon test` 与 `colcon test-result --verbose`。C++20 必需；`rd2484r_core` 不依赖 ROS，可在任何 C++20 工具链构建。

### 5.3 检查项目

```bash
source install/setup.bash
python3 -m pytest test/test_ros_integration.py -q -s
python3 -m pytest test/test_bag_roundtrip.py -q -s
bash test/rviz_smoke.sh
```

需要 Xvfb、ImageMagick（`import`、`identify`）和软件 GL 库；无显示环境时 `rviz_smoke.sh` 自动用 `xvfb-run`。真实仿真启动与调试见 README。

## 6. 常见问题

- **`ros2` 找不到**：未 source 环境；RoboStack 需先激活环境。
- **colcon 报未知命令 `ament_target_dependencies`**：Lyrical 已移除该旧宏；本项目已改用 `target_link_libraries` + `${pkg_TARGETS}` / `rclcpp::rclcpp`。
- **RViz 打开但窗口黑/空**：检查 `radar.rviz` 的 Fixed Frame `radar_world`、TF 静态变换是否启动、`/dji_radar/visualization` 是否有 Marker；无 GPU 时用 Xvfb + `LIBGL_ALWAYS_SOFTWARE=1`。
- **`ros2 bag record` 无数据**：确认启动的是仿真/回放，且录制的话题是 `/dji_radar/status`、`/dji_radar/detections`、`/dji_radar/points`；QoS 默认 Reliable/Volatile 与录制器兼容。
- **真实硬件设备名/IP**：上游资料仅作参考；本项目不包含驱动/网络配置自动化；未验证前不要上电。
