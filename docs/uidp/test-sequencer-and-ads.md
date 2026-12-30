# UIDP 1.6：倍福 ADS/AMS 协议、自动测试序列引擎与 EtherCAT CoE 闭环示例

[使用手册](../guide.zh.md) · [UIDP 工程格式](../uidp-format.md) · [控件属性](../uidp-widgets.md) · [ATE EOL 终检工位示例](../../examples/ate-eol-workstation-demo.uidp)

## 能力声明（`requiredFeatures`）

工程使用倍福 ADS 连接或可视化自动测试序列时，Studio 仍保存为 `"version": "1.6"` 并自动写入对应的 `requiredFeatures` 能力标识：

| 能力标识 | 触发条件 |
| --- | --- |
| `comm.beckhoffAds.v1` | 工程包含 `AdsConfigCard`，或控件/数据点/曲线使用 `倍福 ADS` 绑定或写入命令 |
| `runtime.testSequencer.v1` | 工程 `logic.testSequences` 包含至少一条自动测试与质检序列 |

在自检模式（`RuntimeMode::SelfCheck`，如 `--check`、`--screenshot`）下，`AdsClient` 严格禁止打开任何 TCP 套接字或发送写入请求。

---

## 纯 TCP 倍福 ADS/AMS 协议（`AdsConfigCard`）

`AdsClient` 通过标准 TCP 端口 `48898` 直接收发 **AMS/TCP** 二进制帧，无需安装 TwinCAT ADS Router 或任何厂商 DLL，可在 Windows / macOS / Linux 跨平台运行，直连 Beckhoff TwinCAT 2 / TwinCAT 3 PLC（默认目标 AMS 端口 `851`）。

### 连接参数与 AmsNetId

| 属性 | 默认值 | 说明 |
| --- | --- | --- |
| `host` | `127.0.0.1` | TwinCAT 路由或 PLC IP / 主机名 |
| `port` | `48898` | AMS/TCP 端口（1–65535） |
| `targetNetId` | `auto` | 6 段十进制目标 `AmsNetId`（如 `192.168.1.10.1.1`），`auto` 时由 `host` 的 IPv4 自动派生 `<ip>.1.1` |
| `amsPort` | `851` | 目标 AMS 端口（TwinCAT 3 PLC Runtime 1 为 `851`，TwinCAT 2 为 `801`） |
| `sourceNetId` | `auto` | 本机 6 段 `AmsNetId`，`auto` 时由本机连接 IPv4 自动派生 |
| `periodMs` / `timeoutMs` | `250` / `1500` | 默认轮询周期（ms）与请求超时（ms） |

连接建立后自动查询 `ReadDeviceInfo (0x0001)` 与 `ReadState (0x0004)`，在卡片徽标展示设备名称、固件版本及 PLC 运行状态（如 `TwinCAT PLC 3.1.4024 · RUN`）。

### 三种地址写法与数据类型

| 寻址方式 | 示例 | 内部映射 |
| --- | --- | --- |
| 符号路径（推荐） | `MAIN.fSpeed`、`GVL.aAxis[0].nPos`、`.bGlobalRun` | 启动时经 `ReadWrite (0xF003)` 换取 32 位符号句柄，读写使用 `IndexGroup = 0xF005`；关闭时自动通过 `0xF006` 释放 |
| 直接地址（Hex/Dec） | `0x4020:0x0010`、`0x4020:16.3` | 直接指定 `IndexGroup:IndexOffset`；字节区可附加 `.0`–`.7` 位号 |
| IEC 简写 | `%MB100`、`%MW100`、`%MD100`、`%MX10.3`、`%IB0`、`%IX2.5`、`%QW4`、`%QX1.7` | 自动映射至 `0x4020`/`0x4021`（M 区）、`0xF020`/`0xF021`（I 区）、`0xF030`/`0xF031`（Q 区）；遵循 Beckhoff TwinCAT 3 规范按字/双字步长换算字节偏移（`%MBn` → `n`、`%MWn` → `n×2`、`%MDn` → `n×4`） |

- **支持类型**：`bool`、`int8`、`uint8`、`int16`、`uint16`、`int32`、`uint32`、`int64`、`uint64`、`float32`、`float64`、`string`（长度 `1–255`，线上长度 `stringLen + 1` 含 NUL 终止符）。位地址仅允许 `bool`。
- **双向线性换算（`scale` / `offset`）**：读取时按 `eng = raw * scale + offset` 换算为工程值；写入时按 `raw = (eng - offset) / scale` 逆换算并做范围与溢出校验后编码下发。
- **批量读取（`0xF080` SumUp Read）与自动降级**：轮询时按采样周期把最多 64 个点位打包为单次 `ReadWrite (0xF080)` 批量读取（兼容固定步长与 TwinCAT 紧凑部分错误布局），极大降低网络往返延迟；若目标设备返回 `0x0700`/`0x0701`/`0x0702` 不支持 SumUp，客户端自动平滑回退为逐点 `CmdRead (0x0002)`。
- **在线下载句柄自愈**：PLC 在线变更后旧句柄返回 `0x070E` / `0x0710` / `0x0711` 时，客户端自动失效本地句柄缓存并重新向 `0xF003` 解析恢复采样（而 `0x0708` 设备忙等瞬态错误不会误删句柄）。
- **字节内位写入（RMW）**：写入带 `.0`–`.7` 后缀的直接字节地址时，先读回目标字节仅修改目标位再写回，保留同字节其余 7 个兄弟位。
- **帧长度与内存保护**：AMS/TCP 帧头严格校验 `reserved == 0`、`length >= 32` 且载荷不超过 `256 KiB`，拒绝异常畸形帧防止 OOM。

---

## 可视化自动测试与质检序列（`logic.testSequences`）

Studio 在「工程数据 → 测试序列」提供无代码 ATE/EOL 自动测试编排器；预览页与独立运行器检测到工程存在测试序列时，自动在工具栏显示「自动测试」入口，打开交互式执行面板（扫码枪 SN 输入、实时工步进度、急停中止、历史批次与一键导出报告）。

### 6 种工步类型（`TestStepKind`）

| `kind` | 中文名 | 行为与判定 |
| --- | --- | --- |
| `writePoint` | 写入数据点 | 向指定工程数据点下发 `targetValue`；开启 `verifyReadback` 后在 `timeoutMs` 内轮询回读并按 `readbackTolerance` 校验到位 |
| `waitCondition` | 等待条件 | 轮询计算条件表达式（使用 `T["点名"]` 引用工程数据点），直到结果为真或达到 `timeoutMs` 超时 |
| `checkRange` | 范围判定 | 可选等待 `settleMs` 稳态延时后，校验目标点位是否落在 `[minLimit, maxLimit]` 区间内或匹配 `expectedText` |
| `delay` | 延时等待 | 保持等待 `durationMs`（1–600000 ms），可用于稳压、热平衡或机械到位稳定 |
| `captureVision` | 视觉抓拍 | 从指定 `VisionView` 控件（留空自动取首个）抓取当前画面编码为 PNG 嵌入质检报告；可勾选 `requireLiveFrame` 强制要求实时帧 |
| `checkExpression` | 表达式判定 | 计算 `T["点名"]` 组合表达式（如差值、效率、功耗），支持布尔真假或上下限区间判定 |

每个工步均支持独立开关（`enabled`）、失败重试次数与间隔（`retryCount` / `retryDelayMs`）及单步容错继续（`continueOnFail`）。在设计器中重命名数据点或视觉控件时，序列中的 `pointName`、表达式 `T["..."]` 与 `visionWidgetId` 均会自动同步更新。

### 安全清理保障（`cleanupSteps`）、故障录波与审计联动

- **安全收尾不可跳过**：每条测试序列均可配置独立的 `cleanupSteps`（如关闭直流母线电源、松开工装夹具、伺服回零）。无论主测试全部通过、因 `stopOnFirstFail` 失败中断，还是操作员中途点击「急停中止（`abort()`）」，状态机都会强制进入 `Cleanup` 阶段顺序执行全部清理工步，将设备复位至安全状态后再结算最终结论（`PASS` / `FAIL` / `ABORTED`）。
- **4D 故障录波联动**：开启 `triggerFaultRecorderOnFail` 后，任一主工步失败时自动触发 `FaultRecorder` 落盘保留触发前后的高速波形与视觉关键帧，并将故障记录摘要写入测试报告。
- **审计日志联动**：序列启动（`test_sequence.start`）与结束（`test_sequence.finish`）自动写入 `AuditStore`，记录序列 ID、SN、操作员、结论及耗时。

### 离线质检报告（HTML / JSON / CSV）与安全防护

序列完成时（开启 `autoExportReport` 或手动点击「导出报告」），在运行器报告目录下生成三份可离线归档文件：

1. **自包含 HTML 报告（`.html`）**：内嵌 CSS 与所有 `captureVision` 抓拍图（`data:image/png;base64,...`），零外链依赖，可直接离线打开或打印为 PDF；所有用户字段（SN、工步名、实测值等）均经 HTML 实体转义，杜绝 XSS 注入。
2. **结构化 JSON 报告（`.json`）**：完整保存元数据、结论、故障录波联动状态与主/清理工步实测明细，便于对接 MES / ERP。
3. **批次追加 CSV 汇总（`test_log.csv`）**：按批次追加一行记录；对以 `=`、`+`、`-`、`@` 或控制字符开头的单元格自动加前缀转义，防止表格公式注入（CSV Injection）。
4. **文件名安全过滤**：所有导出文件名均经 `sanitizeFileToken` 净化，禁止 `..` 路径穿越及 Windows 保留设备名，确保文件严格落在指定输出目录内。

---

## L2 EtherCAT CoE 参考插件与旗舰示例

- **EtherCAT CoE 从站调参参考插件**：位于 `examples/plugins/demo.ethercat.slave.fhmiplugin/`，演示通过 L2 外置协议插件（NDJSON-RPC 2.0）接入 CiA-402 伺服驱动与分布式 IO，提供 AL 状态机（`ecat.al_state`）、WKC（`ecat.wkc`）、DC 时钟抖动（`ecat.dc_jitter_ns`）、SDO 控制/状态字与目标/实际位置转矩（`sdo.0x6040.0`、`sdo.0x6041.0`、`sdo.0x607A.0`、`sdo.0x6064.0`、`sdo.0x6077.0`）以及 PDO 数字量 IO（`pdo.do_clamp`、`pdo.di_ready`）。
- **ATE 伺服执行器 EOL 终检工位示例**：[打开 `ate-eol-workstation-demo.uidp`](../../examples/ate-eol-workstation-demo.uidp)，在单个工程内整合 **Beckhoff ADS 工装 PLC + EtherCAT CoE 伺服插件 + SCPI 直流母线电源 + VisionView 外观检测 + 含安全清理工步的 EOL 自动测试序列**，开箱体验完整的产线终检闭环。
