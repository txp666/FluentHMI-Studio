# UIDP 1.6：三菱 MC 3E、零依赖 SCPI 与外置协议插件

[使用手册](../guide.zh.md) · [UIDP 工程格式](../uidp-format.md) · [控件属性](../uidp-widgets.md) · [智能实验工位示例](../../examples/smart-lab-station-demo.uidp)

## 能力声明（`requiredFeatures`）

工程使用 v0.17.0 协议连接卡片或对应读写绑定时，Studio 自动保存为 `"version": "1.6"` 并写入对应的 `requiredFeatures` 能力标识：

| 能力标识 | 触发条件 |
| --- | --- |
| `comm.mitsubishiMc.v1` | 工程包含 `McConfigCard`，或控件/数据点/曲线使用 `三菱 MC` 绑定或命令 |
| `comm.scpi.v1` | 工程包含 `ScpiConfigCard`，或控件/数据点/曲线使用 `SCPI` 绑定或命令 |
| `comm.sidecarPlugin.v1` | 工程包含 `PluginConfigCard`，或控件/数据点/曲线使用 `协议插件` 绑定或命令 |

在自检模式（`RuntimeMode::SelfCheck`，如 `--check`、`--screenshot`）下，`McClient` 与 `ScpiClient` 严格禁止打开任何 TCP/串口连接，`ProviderHost` 严格禁止派生任何外部插件进程。

---

## 三菱 MC 3E 协议（`McConfigCard`）

支持通过标准以太网口直接连接三菱 **iQ-R / Q / L** 与 **iQ-F (FX5U)** PLC，内置 **3E Binary** 与 **3E ASCII** 双帧格式，无需额外驱动。

### 软元件寻址与位操作

| 类别 | 软元件 | 进制 | 示例 |
| --- | --- | --- | --- |
| 十进制字软元件 | `D`、`R`、`SD`、`TN`、`CN` | 十进制（0–999999） | `D100`、`R100` |
| 十六进制字软元件 | `W`、`SW`、`ZR` | 十六进制（0–FFFFFF，按 MELSEC QnA 3E MC 规范 `SH(NA)-080008` 编码） | `W1A0`、`ZR1A0` |
| 十进制位软元件 | `M`、`L`、`F`、`SM`、`TS`、`CS` | 十进制（0–999999） | `M0`、`M100` |
| 十六进制位软元件 | `X`、`Y`、`B`、`SB` | 十六进制（0–FFFFFF） | `X1F`、`Y0A` |
| 字内位访问 | 任意字软元件 + `.0`–`.15` / `.A`–`.F` | 0–15 或十六进制 A–F | `D100.5`、`D100.A` |

- **数据类型与字序**：支持 `bool`、`int16`、`uint16`、`int32`、`uint32`、`float32`、`float64`、`string`（长度 `1–128` 字节）。32/64 位多字类型支持 `低字在前(CD AB)`（三菱默认）与 `高字在前(AB CD)`。位软元件与字内位地址只能使用 `bool`。
- **字内位读-改-写（RMW）**：写入 `D100.5` 等字内位时，`McClient` 在主机侧先读取目标字寄存器，仅修改目标位后再写回。注意该操作为主机侧读-改-写，对 PLC 侧并发修改同字内其他兄弟位**不具备原子性**；若需多端并发原子位控，建议使用原生位软元件（如 `M` / `B` / `Y`）。

### 块合并（Block Coalescing）与诊断

`Mc::planReadBlocks` 按软元件类型与采样周期自动合并相邻与小间隔点位，减少 PLC 往返次数：

- **字软元件**：单块最大跨度 **960 字**，允许合并间隔 **≤ 16 字**；超过跨度上限自动拆分为多个批量读请求（命令 `0x0401` / 子命令 `0x0000`）。
- **位软元件**：单块最大跨度 **3584 位**，允许合并间隔 **≤ 64 位**（命令 `0x0401` / 子命令 `0x0001`）。
- **响应校验与诊断**：接收缓冲区硬上限 `64 KiB`。PLC 返回非零结束码（如 `0xC059`）时，自动标记关联点位异常、触发 `errorOccurred` 并将失败 RTT 与错误码上报 `CommDiagnostics`。

---

## 零依赖 SCPI 仪器控制（`ScpiConfigCard`）

无需安装 NI-VISA / PyVISA，直接通过 **TCP Raw**（默认端口 `5025`）或 **Serial** 串口收发标准 SCPI 文本与二进制块响应，支持示波器、万用表、可编程电源与电子负载。

### 传输、标识与错误检查

- **终止符**：支持 `LF (\n)`、`CRLF (\r\n)` 与 `CR (\r)`；发送前严格校验查询/写入命令中不得包含 `\r` 或 `\n`，防止命令注入。
- **连接握手与写后校验**：可选开启 `queryIdnOnConnect`（连接后自动查询 `*IDN?` 并展示仪器标识）与 `checkSystErr`（写入后自动查询 `SYST:ERR?`，仅 `+0,...` 视为成功，非零错误码拒绝本次写入并上报错误）。
- **写入模板**：写入命令通过 `writeTemplate` 中的 `{value}` 占位符格式化（例如 `:SOUR:VOLT {value}`）。

### 数据解析、过载哨兵与 IEEE 488.2 二进制块

| `dataType` | 说明 |
| --- | --- |
| `float64` / `int64` / `bool` / `string` | 标准文本数值/布尔/字符串解析，支持 `scale` 与 `offset` 线性换算 |
| `csv_index` | 按逗号拆分响应并读取第 `fieldIndex`（`0–63`）列数值 |
| `ieee488_block` | 解析 IEEE 488.2 定长（`#1`–`#9`）与不定长（`#0`）二进制波形块 |

- **SCPI 过载/无效值哨兵**：当 `float64` 或 `csv_index` 解析结果的绝对值 `≥ 9.9E+36`（如 Keysight / Agilent / Tektronix 常见的 `9.91E+37`）时，自动将工程数据点质量标为 `DataQuality::Invalid`，避免异常极大值污染曲线与报警。
- **IEEE 488.2 二进制块防截断与内存保护**：
  - 定长头 `#<n><len><bytes><terminator>`（`n ∈ [1..9]`）严格按字节长度消费载荷，即使二进制波形中任意包含 `0x0A`（`\n`）或 `0x0D`（`\r`）字节也绝不会提前截断。
  - 二进制块单帧硬上限 **`4 MiB`**（文本行上限 `256 KiB`），超过上限立即拒绝帧并保护内存不发生 OOM。
  - 支持 `uint8`、`int8`、`int16_le`、`int16_be`、`float32_le`、`float32_be`、`float64_le` 元素解码，并归约为 `peak_to_peak`、`rms`、`mean`、`min`、`max`、`first`、`count` 指标输出。

---

## L2 进程外协议插件（`.fhmiplugin` + NDJSON-RPC 2.0）

外置协议插件以独立子进程方式运行在 `ProviderHost` 托管之下，通过 **stdin / stdout 换行分隔 JSON-RPC 2.0（NDJSON-RPC 2.0）** 与 FluentHMI 通信，可在不重新编译 Studio/Runtime 的前提下接入任意私有协议或第三方 SDK（Python 3 或平台原生可执行文件）。

### 目录结构与 `plugin.json` 清单

插件目录命名为 `<pluginId>.fhmiplugin/`，根目录必须包含 `plugin.json`：

```json
{
  "formatVersion": 1,
  "protocolVersion": "1.0",
  "pluginId": "demo.thermo.chamber",
  "name": "高低温湿热试验箱",
  "nameEn": "Thermal Humidity Chamber",
  "version": "1.0.0",
  "author": "FluentHMI",
  "description": "NDJSON-RPC 2.0 参考协议插件",
  "defaultEndpoint": "127.0.0.1:9100",
  "defaultPeriodMs": 250,
  "entry": {
    "type": "python3",
    "command": "chamber_provider.py",
    "args": []
  },
  "points": [
    {"address": "chamber.temp_pv", "label": "温箱当前温度", "dataType": "float64", "access": "R", "unit": "°C"},
    {"address": "chamber.temp_sv", "label": "温箱目标温度", "dataType": "float64", "access": "RW", "unit": "°C"}
  ]
}
```

- **安全与合法性校验（`SidecarPluginRegistry::validatePluginDir`）**：
  - `formatVersion` 必须为整数 `1`，`protocolVersion` 必须为 `"1.0"`。
  - `pluginId` 须为至少两段小写字母数字标识（如 `acme.beckhoff`，长度 `≤ 64`），禁止 Windows 保留设备名（`con`、`prn`、`aux`、`nul`、`com1`–`com9`、`lpt1`–`lpt9`）。
  - `entry.type` 仅允许 `"python3"` 或 `"executable"`；入口命令与可选 `entry.platformCommands`（`windows`/`macos`/`linux`）必须为插件目录内的相对路径，严格拒绝 `..` 路径穿越、绝对路径/盘符/UNC 路径及任何逃逸插件根目录的符号链接。
  - 清单上限 `512 KiB`，插件目录总大小上限 `64 MiB`，文件数上限 `256`。
- **发现优先级**：工程目录 `plugins/`（`project`）> 应用内置（`bundled`）> 用户目录（`user`）> 显式加载（`explicit`）。参考示例见 `examples/plugins/demo.thermo.chamber.fhmiplugin/`。

### NDJSON-RPC 2.0 通信契约

每条消息为单行紧凑 JSON + `\n`（stdout 单行硬上限 `1 MiB`，stderr 环形缓冲 `4 KiB`）：

| 方法 / 通知 | 方向 | 说明 |
| --- | --- | --- |
| `hello` | Host → Plugin | 启动后握手，传入 `protocolVersion`、`connectionId`、`endpoint`、`options`；返回 `capabilities`（如 `["poll", "write"]` 或 `["push", "write"]`） |
| `set_needs` | Host → Plugin | 下发当前活跃订阅点位列表 `points: [{address, dataType, periodMs}]` |
| `poll` / `read` | Host → Plugin | 周期轮询采样，返回 `{"samples": [{"address", "value", "quality", "detail", "timestamp"}]}` |
| `write` | Host → Plugin | 写入点位 `{address, dataType, value}`，返回 `{"ok": true}` 或 JSON-RPC `error` |
| `ping` | Host → Plugin | 推送模式保活探测（返回 `-32601` 时自动关闭心跳） |
| `shutdown` | Host → Plugin | 优雅停机通知，随后关闭 stdin 并在超时后终止子进程 |
| `samples` / `log` | Plugin → Host | 无 `id` 的异步通知，用于主动推送采样数组或诊断日志 |

### 故障隔离、另存与导出门禁

- **崩溃隔离与熔断器**：插件子进程崩溃不会影响 Runtime 主进程，关联点位立即置为断开/陈旧状态，并按 `500 ms → 1 s → 2 s → 5 s` 指数退避自动拉起；若 **60 秒内连续崩溃 5 次**，熔断器自动断开（`circuit_open`）停止重启循环，直到用户手动重连（`open()`）重置计数。
- **缺失插件故障隔离**：工程引用的 `pluginId` 未安装时，Runtime 不崩溃，相关点位统一标记为 `DataQuality::ConfigurationError`。
- **另存为迁移与导出 Fail-Closed 门禁**：在 Studio 执行「另存为」迁往新目录时，自动将工程本地 `plugins/<pluginId>.fhmiplugin/` 复制到目标工程目录；导出独立应用（`ExportService::exportApplication`）前会静态扫描所有引用的 `pluginId` 并校验目录完整性——任一插件缺失或损坏均直接拒绝导出，校验通过后自动随包打入运行器 `plugins/<pluginId>.fhmiplugin/`。
