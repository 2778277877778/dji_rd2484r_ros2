# 协议与字段说明

> 状态：`0x00F0` 解析与校验 **IMPLEMENTED**；对上游 60 帧真实夹具 **TESTED**；真实在线模式 **IMPLEMENTED / UNVERIFIED-ON-HARDWARE**。  
> 重要：本项目实现的 `0x00F0`、T40R 桥接协议均是社区逆向成果，**不是 DJI 官方开放协议或 SDK**。字段语义依赖上游固件版本，未来/其他固件可能不同。

## 1. 数据进入软件的路径

```text
真实在线（未在硬件验证）:
  Radar ──UDP 40204──► 主机（直接监听）             ─┐
  Radar ──UDP 40204──► 上游 T40R 桥 ──TCP 46000──► 主机（只读客户端）─┤
                                                                     ├─► DJI V2 外层校验
离线回放（真实夹具已验证）:                                           │      │ 0x00F0
  capture.bin（u32le 长度 + 原始 UDP 负载）──────────────────────────┘      ▼
                                                                      19B 头 + N×12B
                                                                             │
                                                                             ▼
                                                                      Validator → RadarFrame → ROS 2
```

- **离线文件格式**（本项目/工具约定，非雷达协议）：重复 `u32 little-endian length` + `length` 字节原始 UDP 负载。`test/data/qiaoen_real_0x00f0_frames.bin` 即此格式。
- **硬件只读 UDP**：在 `udp_port`（默认 40204）监听，不发送任何包。
- **硬件只读 T40R 桥**：连接上游 `bridge/t40_bridge.py` 的 TCP 46000，读取 `T40R` 帧；本项目只发送 `HEARTBEAT (0x02)`，不发送 `CMD/ACK/CAN`。
- 收到合法的其他 V2 消息（例如 `0x1E61`）时计入 `ignored_packets`，不会当成解析错误，也不会伪造检测结果。

## 2. DJI V2 外层帧（UDP 40204 负载）

来源：`leommxj/dji-agras-radar/radar_client/radar_link_protocols.md`、`qiaoen_python/RD2484R/bridge/host/duml_v2.py` 与真实夹具独立验证。

| 偏移 | 长度 | 类型 | 含义 |
|---:|---:|---|---|
| 0 | 1 | u8 | SOF `0x55` |
| 1 | 1 | u8 | `(b & 0x3F) == 0x18` |
| 2 | 1 | u8 | `(b & 0xFC) == 0x08` |
| 3 | 2 | u16 LE | `total_len`，整帧字节数（含头、payload、CRC16） |
| 5 | 2 | — | 真实帧非零；本项目只校验/透传，不解释 |
| 7 | 4 | u32 LE | 外层序号 `seq` |
| 11 | 1 | — | 不解释 |
| 12 | 2 | u16 LE | `sender`（上游称 source id） |
| 14 | 4 | — | 不解释 |
| 18 | 2 | u16 LE | `receiver` |
| 20 | 3 | — | 不解释 |
| 23 | 1 | u8 | 头部 CRC8，覆盖字节 `[0, 23)` |
| 24 | 2 | u16 BE | `msg_id`（线上字节序大端）；`0x00F0` 为本文点云通道 |
| 26 | 1 | — | 不解释（真实帧为 `0x00`） |
| 27 | N | bytes | payload（`N = total_len - 29`） |
| 27+N | 2 | u16 LE | CRC16，覆盖字节 `[0, 27+N)` |

- **CRC8**：反射多项式 `0x8C`，初值 `0x77`，逐字节 LSB-first（实现见 `src/rd2484r_core/src/crc.cpp`）。
- **CRC16**：反射多项式 `0x8408`，初值 `0x3692`，逐字节 LSB-first。
- 本项目拒绝条件：长度 <29、magic/mask 不符、`total_len != 输入长度`、CRC8/CRC16 不符。上游 `duml_v2.py` 先检查 CRC 再返回；两端实现已由真实 60 帧回归验证。
- **构建函数仅用于仿真/测试/工具**：`build_dji_v2_frame` 将字节 5,6,11,14–17,20–22,26 置 0，并写入有效 mask、长度与校验；这类合成帧始终带 `simulated` 标记，不冒充真实采集。

## 3. T40R 桥接协议（TCP 46000，上游自定义）

来源：`qiaoen_python/RD2484R/bridge/protocol/PROTOCOL.md`、`bridge/t40_bridge.py`、`host/t40_cloud_view.py`。**本项目没有在真实桥接板上验证此客户端。**

| 偏移 | 长度 | 类型 | 含义 |
|---:|---:|---|---|
| 0 | 4 | bytes | 魔数 ASCII `T40R`（`54 34 30 52`） |
| 4 | 1 | u8 | 版本，`0x01` |
| 5 | 1 | u8 | 消息类型 |
| 6 | 2 | u16 LE | flags |
| 8 | 4 | u32 LE | 帧序号 `seq` |
| 12 | 8 | u64 LE | 桥接板 `CLOCK_MONOTONIC` 纳秒时间戳 |
| 20 | 4 | u32 LE | payload 长度 `N`（协议上限 65536） |
| 24 | N | bytes | payload |
| 24+N | 4 | u32 LE | CRC32/IEEE，覆盖字节 `[4, 24+N)` |

消息类型：`0x01 HELLO`、`0x02 HEARTBEAT`（双向，payload 为运行时间毫秒 u32）、`0x10 CAN_FRAME`、`0x20 RADAR_UDP`、`0x30 STATUS`、`0x40 CMD`、`0x41 CMD_ACK`、`0x50 LOG`。  
本项目仅消费 `0x20 RADAR_UDP`：payload 前 2 字节为 UDP 源端口 u16 LE；仅当端口为 `40204` 时取 `payload[2:]` 作为雷达 UDP 负载。其他端口/类型忽略。  
本项目发送的唯一帧类型为 `0x02 HEARTBEAT`（上游桥在 5 秒收不到心跳后会断开），用于只读保活。**从不发送 `CMD`、不接触 CAN、不控制电机。**  
`T40RStreamParser` 支持 TCP 拆包/粘包，按魔数重同步，丢弃垃圾字节计数，CRC 错误只丢弃该帧并继续扫描。

## 4. `0x00F0` 内层载荷（19 字节头 + N×12 字节记录）

来源：`qiaoen_python/RD2484R/bridge/skills/t40-radar-reverse/references/T40雷达0x00F0逆向总结_2026-11-10.md`、`T40雷达0x00F0头部与源数组补全_2026-11-10.md`、`bridge/host/t40_cloud_view.py`、`bridge/android/.../RadarDecoder.kt`。本项目仅对 60 帧真实夹具及合成帧执行独立回归。

### 4.1 19 字节头

| 偏移 | 长度 | 类型 | 含义 / 本项目处理 |
|---:|---:|---|---|
| 0..2 | 3 | bytes | 常量 `03 10 07`；不匹配拒绝 |
| 3..4 | 2 | u16 LE | 帧序号，模 65536；用于丢帧推断与 `source_seq` |
| 5..8 | 4 | u32 LE | 时间戳 A，µs，雷达本地 1 MHz 域（来源/同步关系未明）；仅保留在核心帧，不映射为 ROS 绝对时间 |
| 9..12 | 4 | u32 LE | 时间戳 B，µs，另一雷达本地 1 MHz 域；本项目用于跳变/停滞/回绕质量检查 |
| 13..14 | 2 | u16 LE | 记录区字节数 = `N×12`；必须整除 12 且 `19 + 字节数 == 载荷长度`；否则拒绝 |
| 15 | 1 | u8 | 环形缓冲头索引（真实值 1） |
| 16 | 1 | u8 | 批数 `ceil(点数/5000)`（真实值 1） |
| 17 | 1 | u8 | `sum8(记录区) & 0xFF` |
| 18 | 1 | u8 | `sum8(头[1..17]) & 0xFF`（包含字节 17） |
| 19.. | N×12 | bytes | 点记录 |

校验规则：空载荷、<19 字节、魔数错、长度不符、非 12 倍数、记录/头 sum8 任一不符 → 整帧拒绝。`N=0` 且头自洽时为**合法空帧**（发布 0 条检测，状态 `data_valid=true`，附带 warning）。上游真实数据每帧 N≈230–272；记录区上限由 u16 字段决定为 5461 条。本项目没有把“分片 + CRC32”的早期未证实说法用于实现。

### 4.2 12 字节记录（6 × u16 LE）

| 字节偏移 | 字段 | 原始类型/单位 | 转换 | 物理含义与证据等级 |
|---:|---|---|---|---|
| 0..1 | `c0` | u16，mrad | `az_raw = c0/1000` rad；规范到 `[-π, π)`；要求 `c0 ≤ 6283` | 方位角（旋转头角度）。固件/上游报告：一圈扫描中单调增加，268 方位格/圈（步进约 23.44 mrad）；真实夹具覆盖 1.031–5.204 rad，**约 121° 无数据**，零位在盲区中心附近。零位/手性/安装偏置没有真值标定。 |
| 2..3 | `c1` | u16，mrad | `el = c1/1000 - 6.28319` rad；要求 `el ∈ [-π/2, π/2]` | 俯仰角，存储时加 2π 偏移；真实夹具 −1.034…+0.921 rad。常量 `6.28319` 与上游解码器一致。 |
| 4..5 | `c2` | u16，mm | `r = c2/1000` m；要求 `c2 > 0` | 斜距；u16 在 65.536 m 回绕，超过 22.63 m 的混叠/回绕消歧未解决；本项目默认最大 65.535 m，不声称可无歧义解析 65.536 m 以上。 |
| 6..7 | `c3` | u16，原始计数 | `intensity = c3`（float，未校准） | 幅度类量；上游证据称源浮点幅度乘 100 后量化。**不是热力图最大值，不是 dBm/RCS**。 |
| 8..9 | `c4` | u16，原始计数 | `secondary_metric = c4`（float，未校准） | 次级幅度类量；早期称 SNR，后被上游撤回。**不发布 `confidence`**。 |
| 10..11 | `c5` | u16，µs | `source_time_us = c5` | 帧内探测时刻偏移（相对帧时间戳的低 16 位），65.536 ms 回绕；仅保留原始值，不用于 ROS 时间戳。 |

**几何转换（单位 m）：**

```text
x = r · cos(el) · cos(az)
y = r · cos(el) · sin(az)
z = r · sin(el)
```

坐标系为 `rd2484r_link`（FLU：+x 向前、+y 向左、+z 向上，方位从 +x 逆时针增加）。航线安装后如需整体旋转，用 `azimuth_offset_rad` 参数；该参数调整方位与 XYZ，并在文档中记录。  
**存疑说明**：上游某份逆向笔记把固件公式写成 `x=r·sin(el)·cos(az), z=r·cos(el)`；但所有实际运行的上游解码器（Python 的 `points_xy`、Kotlin `RadarDecoder.project`）、其单元测试以及真实数据的高度分布都使用上文公式。它更可能是笔记抄写时把“极角/仰角/余角”记号写反，而不是数据符号相反。本项目选可运行代码的语义，同时保留 `el` 原始定义，不使用该处固件公式解释点云。真实安装方向/手性仍需硬件真值标定。

### 4.3 每个字段如何进入 ROS 消息

| `RadarDetection` 字段 | `0x00F0` 真实帧 | 仿真结构化帧 |
|---|---|---|
| `range` | `c2/1000.0` m | 合成斜距 m |
| `azimuth` | `normalize(c0/1000.0 + azimuth_offset_rad)` ∈ `[-π,π)` | 合成方位（同样处理/偏移） |
| `elevation` | `c1/1000.0 - 6.28319` rad | 合成俯仰 |
| `x,y,z` | 由上式导出 | 同式 |
| `has_cartesian` | true | true |
| `confidence` / `has_confidence` | `NaN` / **false** | 合成值 ∈ [0,1] / true（仅标注簇）；未分类点为 false |
| `intensity` / `has_intensity` | `float(c3)` / true（未校准） | 合成值 / true；未分类点为 false |
| `secondary_metric` / `has_secondary_metric` | `float(c4)` / true（未校准） | 合成值 / true；未分类点为 false |
| `label` / `label_known` | `0 (UNCLASSIFIED)` / **false** | OBSTACLE/WIRE/GROUND 为对应值/true；未分类 0/false |
| `subtype` | 0（不适用） | 0 |
| `source_id` | 0（`0x00F0` 无 id） | 合成簇 id |
| `source_time_us` / `has_source_time` | `c5` / true | 合成时间偏移 / true |
| `simulated` | false | true |
| `header.stamp` | ROS 接收/发布时刻 `now()` | 同一规则（不是合成源时间） |
| `header.frame_id` | `frame_id` 参数（默认 `rd2484r_link`） | 同 |

**绝不**把 `0x00F0` 的 `c3/c4` 改名为 `confidence` 或将其归一化为“概率”。`RadarDetection.msg` 中缺失字段使用 `NaN` + 对应 `has_* = false`；消费者不得直接使用未检查的值。

### 4.4 `0x1E61`（未实现）

同一 UDP 40204 上的 `0x1E61 perception_v2` 由维基式逆向记录为：65 字节未完全解码头 + 子类型字节（@65: 0 ground / 1 wire / 2 pcla 候选）+ 3 字节保留/未知 + N×16 B `<u16 id, f32 x, f32 y, f32 z, u16 metric>`；上游报告其来自侧面阵列，帧率低于 `0x00F0`、方位与 `0x00F0` 相差约 180°，字段完整语义未定。首版**不解码、不发布**，仅在合法外层帧时计入 `ignored_packets`。它不应用作分类置信度来源。

## 5. 状态、计数与时间语义

`RadarStatus` 与 `RadarDetectionArray` 的 `source_kind` 数值与 `rd2484r_core::SourceKind` 一致：

| 值 | 名称 | 含义 |
|---:|---|---|
| 0 | `SOURCE_UNKNOWN` | 未知 |
| 1 | `SOURCE_SIMULATION` | 合成场景（`simulated=true`） |
| 2 | `SOURCE_RECORDED_REAL` | 回放上游提供的真实雷达抓包；真实性依赖上游来源声明，本项目未实物复测 |
| 3 | `SOURCE_LIVE_READ_ONLY` | 只读在线接入；本项目未在真实硬件验证 |

- `header.stamp` = 节点发布时刻（ROS 时钟）。离线回放与真实在线均如此；原始雷达时间字段单独保留。多传感器融合时应明确这**不是**雷达硬件采样时刻，也不能直接与 UTC 对齐。
- `packet_count`：已通过解析+校验并发布的雷达帧数（含仿真/离线/在线）。
- `dropped_packets`：由 16 位帧序号缺口推断的丢失帧数；回绕/重复/大跳变处理见 `SequenceTracker`（相邻序号差 >1001 时视为重同步，不计为大量丢帧）。
- `rejected_packets`：外层/内层解析失败、校验错、字段越界、验证失败的帧数；坏帧不会终止节点，后续好帧继续处理。
- `ignored_packets`：格式合法但非 `0x00F0` 的消息（如 `0x1E61`）或 T40R 非 40204 雷达 UDP 包。
- `connected`：传输通道状态（仿真是逻辑连接；离线为捕获文件未结束；UDP 为套接字监听成功；桥接为 TCP 已连接）。**`connected=true` 不代表收到雷达点云**。
- `data_valid`：最近 `stale_timeout_ms` 内收到并验证过有效帧；超时或无帧则为 false。一次坏帧不会清除此前未过期的有效数据，但会计数并记录 `last_error`。
- `data_age_ms`：发布该状态时距最近有效帧的墙钟时长；在 rosbag 回放时保留当时值，Marker 不重新用当前墙钟计算。
- `observed_azimuth_bins` / `azimuth_bin_count(360)`：最近有效帧命中的 1° 方位 bin 数。仿真地面环填满 360；真实夹具因 121° 盲区预计约 180–240，不会被填满。
- `has_rate` / `measured_rate_hz`：软件实际接受/发布帧的墙钟测量值（最近约 2 秒），不是雷达标称速率；回放时是配置的回放速率。
- 仿真状态消息带 `SIMULATED DATA - NOT REAL RADAR`；真实回放带 `RECORDED_REAL`；在线带 `LIVE_READ_ONLY`，明确区分来源。

## 6. 验证规则与异常恢复

| 条件 | 行为 |
|---|---|
| 空输入、长度截断 | 拒绝该数据报，`rejected_packets++`，继续 |
| 外层 magic/mask/length/CRC8/CRC16 错 | 拒绝，继续 |
| 外层合法但 msg_id 非 `0x00F0` | `ignored_packets++`，继续 |
| 内层 magic/长度/非 12 倍数/头或记录校验错 | 拒绝，继续 |
| 任一点 `c0>6283`、`el` 超出 ±π/2、`range=0` | 整帧拒绝（不做静默丢点或填假值） |
| 校验后 `range > validate_max_range_m`、`el` 越界、点数 > `max_points_per_frame`、笛卡尔/球坐标不一致、无效置信度/标签 | Validator 整帧拒绝，计数 |
| 帧序号重复 | 不重复发布；更新状态信息 |
| 帧序号缺口 | `dropped_packets` 累加缺口数，继续 |
| 帧时间戳跳变/回绕/停滞 | 记录 warning 与回绕计数，不改变 ROS 时间戳；帧数据仍按几何校验 |
| 真实数据中的 `NaN`（如未提供置信度） | 对 `has_*=false` 的字段为预期状态，不是错误 |
| 连续错误或超时 | 保持运行重试/继续监听；`data_valid=false` 并给出原因 |

所有字段在实现中的精确匹配见 `src/rd2484r_core/test/` 及 `test/data/qiaoen_real_0x00f0_expected.txt`；实际测试结果见 `docs/development_status.md`。
