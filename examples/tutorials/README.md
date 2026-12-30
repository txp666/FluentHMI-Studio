# FluentHMI Studio 教程工程 / Tutorial projects

[中文使用手册](../../docs/guide.zh.md) · [English user guide](../../docs/guide.en.md) · [UIDP 工程格式](../../docs/uidp-format.md)

第一次请打开 [17 数据收发与帧模板](17-数据收发与帧模板.uidp)。进入「预览运行」，点「运行预览」，先连右侧设备再连左侧上位机。点「发送转速」并确认，右侧应显示 `1500 rpm`。点「回送设备反馈」并确认，左侧也应显示 `1500 rpm`，曲线增加一个点。

Start with [Lesson 17](17-数据收发与帧模板.uidp). Choose **Preview → Run preview**, then connect the device on the right and the HMI on the left. Click **发送转速** (Send speed) and confirm to see `1500 rpm` on the right. Click **回送设备反馈** (Return device feedback) and confirm to see the same speed and a new chart point on the left. The supplied Series 17 projects have Chinese canvas labels. Lesson 13 also has a separate [English S7 project](13-S7-PLC-Monitor-en.uidp).

## 行业标杆与多协议综合工程 / Industry benchmarks & multi-protocol workstations

除下方分步实训外，也可在 Studio 按 `Ctrl+Shift+N`（macOS `⇧⌘N`）打开**「行业模板」**，或直接打开 `examples/` 目录中的综合标杆工程，配合预览内置的「数据模拟」无硬件体验全流程能力。

In addition to the step-by-step labs below, press `Ctrl+Shift+N` (`⇧⌘N` on macOS) in Studio to open **Industry Templates**, or open the turnkey benchmark workstations under `examples/` and test them hardware-free with the built-in **Data simulator** in Preview.

| 工程 / Project | 覆盖特性 / Capabilities demonstrated |
| --- | --- |
| [新能源 BMS / 程控电源 72h 老化台](../bms-ate-aging-bench.uidp) | 16S 电芯矩阵、CAN FD、SCPI 程控电源、双 Y 轴趋势、72h 循环 `Timer`（`timerExpired` 到期回调）与老化点检序列 / 16S cell matrix, CAN FD, SCPI PSU, Dual-Y trends, 72h `Timer` callbacks & burn-in sequencer |
| [电驱与伺服参数整定联调台](../servo-drive-commissioning-bench.uidp) | 三菱 MC 3E + EtherCAT CoE 参考插件（`demo.ethercat.slave`）、X-Y 轨迹包络、驻留计时器与 4D 故障录波 / Mitsubishi MC 3E + EtherCAT CoE plugin, X-Y envelope, dwell `Timer` & 4D fault recorder |
| [PLC + 机器视觉 + 扫码 EOL 终检站](../plc-vision-eol-station.uidp) | 西门子 S7 + OPC UA、`VisionView` 视觉外观判定、节拍计时器与扫码 EOL 自动测试序列 / Siemens S7 + OPC UA, `VisionView` inspection, takt `Timer` & barcode EOL sequencer |
| [ATE 伺服执行器 EOL 终检工位](../ate-eol-workstation-demo.uidp) | 倍福 Beckhoff ADS + EtherCAT CoE 插件 + SCPI 电源 + `VisionView` + 6 工步自动测试序列 / Beckhoff ADS, EtherCAT plugin, SCPI, `VisionView` & 6-step Test Sequencer |
| [智能多协议实验工位](../smart-lab-station-demo.uidp) | 三菱 MC 3E、SCPI（IEEE 488.2 二进制块）与 `demo.thermo.chamber` 温箱 Sidecar 插件同屏联调 / Mitsubishi MC 3E, SCPI binary blocks & `demo.thermo.chamber` sidecar plugin |
| [AOI 视觉检测与 4D 故障取证工作站](../vision-forensics-demo.uidp) | `VisionView` 视觉流、`.fhmipack` 扩展控件包与 4D 故障录波同步回放 / `VisionView`, `.fhmipack` SVG widget pack & 4D fault playback |
| [OPC UA 电机站综合示例](../opcua-demo.uidp) | 原生 `OpcUaConfigCard`（PKI 证书信任、在线地址空间浏览与 Subscription 推送） / Native OPC UA (`open62541` + `Mbed TLS`), online browser & Subscriptions |
| [S7 综合示例](../s7-demo.uidp) | 西门子经典 S7comm 连续块合并读写与工程数据点 / Classic Siemens S7comm block-coalesced reads & project points |

## 17 系列 / Series 17

[中文分步实训](../../docs/tutorials/17-frame-io.zh.md) · [English lab instructions](../../docs/tutorials/17-frame-io.en.md)

17–17.11 可在一台电脑练习，使用本机回环、虚拟串口或虚拟 CAN。17.12 需要 MQTT Broker，两张卡应使用同一个 Broker。每个工程的画布顶部有连接与发送步骤。

Labs 17 through 17.11 run on one computer using loopback, virtual serial, or virtual CAN. Lesson 17.12 needs an MQTT broker, which you can run locally or reach over the network. Set both cards to the same broker.

| 工程 / Project | 可以观察到什么 / What to look for |
| --- | --- |
| [17 数据收发与帧模板](17-数据收发与帧模板.uidp) | 转速从输入框发到设备，再从设备回到曲线 / Send one speed and plot the returned value |
| [17.1 文本键值与 CSV](17.1-文本键值与CSV.uidp) | 从同一组输入发键值报文或 CSV，分别启动和停止周期 / Send text or CSV from the same inputs and stop the two cycles independently |
| [17.2 UDP 嵌套 JSON](17.2-UDP嵌套JSON.uidp) | 从对象和数组读出转速、温度与就绪状态 / Read speed, temperature, and a Boolean from nested JSON |
| [17.3 固定长度与 CRC8](17.3-固定长度与CRC8.uidp) | 读取混合端序字段，改一个校验字节观察错误 / Decode mixed byte orders and change a checksum byte to see the error |
| [17.4 帧尾分帧与异或](17.4-帧尾分帧与异或.uidp) | 发短帧和长帧，观察额外字段何时更新 / Compare short and long frames and see when the extra field updates |
| [17.5 双字节长度与 CCITT](17.5-双字节长度与CCITT.uidp) | 检查位置、比例和 20 字节整帧长度 / Read position and ratio and verify the 20-byte frame length |
| [17.6 Modbus 混合寄存器](17.6-Modbus混合寄存器.uidp) | 写一项 Kp，再用 FC16 同时写三项，核对轮询回读 / Write Kp alone, then write three parameters with FC16 and check readback |
| [17.7 CAN 经典帧与 FD 信号](17.7-CAN经典帧与FD信号.uidp) | 在虚拟 CAN 发送转速并看回环，也可试 FD 与远程帧 / Send a speed on Virtual CAN and inspect loopback, FD, and remote frames · [位图实训](../../docs/tutorials/can-bit-map.zh.md) / [Bit-map tutorial](../../docs/tutorials/can-bit-map.en.md) |
| [17.8 空闲分帧与和校验](17.8-空闲分帧与和校验.uidp) | 发完采样，空闲约 150 ms 后检查读数 / Send a sample and see the reading after the 150 ms idle gap |
| [17.9 同连接多种 HEX 帧](17.9-同连接多种HEX帧.uidp) | 选择命令字，观察对应读数更新 / Choose a command and watch the corresponding point update |
| [17.10 同连接多接收模板](17.10-同连接多接收模板.uidp) | 同一连接上混发三种格式，观察三个独立读数 / Send three formats over one connection and check their separate readings |
| [17.11 串口收发与数据发送卡](17.11-串口收发与数据发送卡.uidp) | A 端填序号 1 和采样 −100，B 端看到两项 / Send sequence 1 and sample −100 from virtual port A and read both on B |
| [17.12 MQTT 发布订阅与主题取值](17.12-MQTT发布订阅与主题取值.uidp) | 两个主题含相同字段，按主题显示各自数据 / Read the same field independently from two topics |

## 设备与界面专题 / Device and interface labs

01–08 使用串口设备或虚拟串口对端的数据。10 需要提供寄存器数据的 Modbus 从站，11 自身是从站。12 可切到虚拟 CAN，13 使用下面的 S7 模拟器，14 需要 TCP 对端发送样例。15、16 和 19 可以直接离线预览。20 使用本机 Python 模拟器。

Labs 01–08 expect serial data from a device or virtual peer. Lab 10 connects to a Modbus slave and Lab 11 serves as one. Lab 12 can use Virtual CAN and Lab 13 uses the simulator below. Provide sample data from a TCP peer for Lab 14. Labs 15, 16, and 19 run offline. Lab 20 uses a local Python simulator.

| 工程 / Project | 练习 / What to verify |
| --- | --- |
| [01 温湿度采集](01-温湿度采集.uidp) | 文本读数与实时曲线 / Text readings and trends |
| [02 温控仪监控](02-温控仪监控.uidp) | 串口 Modbus RTU、温度和设置值 / Serial Modbus RTU and temperature |
| [03 电机控制板](03-电机控制板.uidp) | HEX 数据、数值换算和控制 / HEX data, scaling, and commands |
| [04 环境监测站](04-环境监测站.uidp) | JSON 数据路径、列表与曲线 / JSON paths, displays, and charts |
| [05 AT 指令调试助手](05-AT指令调试助手.uidp) | 串口 AT 命令、手动发送和文本日志 / AT commands and text logs |
| [06 PID 调参助手](06-PID调参助手.uidp) | 参数输入与响应趋势 / Parameter inputs and trends |
| [07 ADC 采集板](07-ADC采集板.uidp) | 文本键值采样、ADC 换算和状态字 / Text samples, ADC scaling, and status bits |
| [08 电池放电测试](08-电池放电测试.uidp) | 放电控制、电压曲线和电流、累计放电量记录 / Discharge control, voltage trends, and current and capacity records |
| [10 PLC 恒压供水](10-PLC恒压供水.uidp) | Modbus 地址轮询、输出设置 / Modbus polling and write settings |
| [11 温控仪模拟器](11-温控仪模拟器.uidp) | 从站寄存器表和应答 / Slave register tables and replies |
| [12 CAN 收发测试](12-CAN收发测试.uidp) | CAN 通道、[DBC](12-CAN收发测试.dbc) 与信号 / CAN channels, DBC, and signals |
| [18 CAN 多帧传输与 UDS 诊断](18-CAN多帧传输与UDS诊断.uidp) | J1939 TP / GB/T 27930 多帧（[DBC](18-CAN多帧传输与UDS诊断.dbc)、17B ASCII VIN、12 串电芯矩阵）与 ISO-TP / UDS（`0x78` 展期、`canPrefix` 同 ID 多 DID） / Multi-frame J1939 TP, GB/T 27930, ISO-TP, UDS reply wait, and prefix-filtered DIDs |
| [13 S7 PLC 联调](13-S7PLC联调.uidp) · [English project](13-S7-PLC-Monitor-en.uidp) | PLC 读数、曲线、BOOL 与 INT 写入 / S7 reads, trends, and writes |
| [14 工程数据与报警](14-工程数据与报警.uidp) | 两路来源、表达式、低电量与历史 / Two sources, expressions, alarms, and history |
| [15 分页与控件风格](15-分页与控件风格.uidp) | 四种分页导航、启动页、按钮和卡片 / Four navigation styles, the start page, buttons and cards |
| [16 输入与状态筛选](16-输入与状态筛选.uidp) | 小数输入、选择器、枚举徽标、自定义时间 / Decimal inputs, selectors, badges, and time filters |
| [19 点动自锁与联动规则](19-点动自锁与联动规则.uidp) | 按住点动、原生自锁按钮、条件表达式、超温单次联锁与页面局部定时循环 / Momentary jog, latching buttons, conditional expressions, edge interlocks, and page-scoped timers |
| [20 读卡与数值下发](20-读卡与数值下发.uidp) | 手动读卡与可调轮询、整数范围和 HEX 发送换算 / Manual reads and adjustable polling, integer bounds, and outgoing HEX conversion · [运行步骤 / Instructions](#card-reader-loopback) |
| [冷却站温控联调 / Cooling station](../industrial/冷却站温控联调.uidp) | TCP 对端向客户端发送 `temp100=999,mode=42,fault=3` 加换行，核对黄色的 9.99 ℃ 和“自动” / Send this line with a newline from a TCP server on port 15463 to see 9.99 °C in yellow and 自动 (Auto) |

### 06–08 和 12 的本地输入 / Local inputs for 06–08 and 12

- **06** 在虚拟串口对端依次发送 `kp=1.4,ki=0.4,kd=0.12,tgt=100,pos=82` 和 `tgt=100,pos=91`，各自以换行结束。检查三个参数读数、目标曲线和实际曲线。 / Send both lines with a newline and check the three parameter readings and the target and actual traces.
- **07** 在虚拟串口对端发送 `adc0=2048,adc1=3072,st=5`，末尾加换行，核对 ADC 换算和状态位。 / Send this line with a newline from the virtual serial peer and check the scaled ADC values and status bits.
- **08** 发送 `v=12.2,i=0.8,mah=120,run=1`，末尾加换行，核对电压曲线、记录表和放电指示。 / Send this line with a newline and check the voltage trend, the record table, and the discharge indicator.
- **12** 本机演练时，在运行预览把两张卡都切到「虚拟 CAN」，勾选 FD 再连接。确认示例工程与 DBC 在同一目录。演练 64 字节帧时，点击「发 CAN FD 报文 0x200」，核对 `FdLast` 为 `200`。 / With the project and DBC together, select **Virtual CAN** and enable **FD** on both cards before connecting. Send `0x200` and look for `FdLast` equal to `200` in the 64-byte example.

### 13 S7 模拟器 / S7 simulator

打开 [FluentPLC Simulator 工程](13-s7-first-plc.plcsim.json)，在 `127.0.0.1:1102` 启动服务。启动 HMI 预览后用机架 0、插槽 1、PG 连接。应读到 `23.5 °C`、`900 rpm` 和变化的压力。写入 `1500` 再恢复 `900`，同时检查 BOOL 邻位。

Open the simulator project and start it on `127.0.0.1:1102`. Connect from Preview with rack 0, slot 1, and PG. Expect `23.5 °C`, `900 rpm`, and a changing pressure. Write `1500` then reset to `900` and check that the adjacent BOOL bit retains its value.

[中文步骤](../../docs/tutorials/13-s7-plc.zh.md) · [English instructions](../../docs/tutorials/13-s7-plc.en.md) · [视频 / Video](https://hmi.modusignal.cn/tutorials/12-s7-plc/)

### 14–16 和 19 配置练习 / Setup exercises

- **14** 连接两路本机 TCP 服务端 `9201` 和 `9202`。给设备 A 发 `fault=0,soc=65`，给设备 B 发 `fault=0`。任一路先改为 `fault=1`，再把电量设为 `20`。在报警列表核对触发、恢复和确认。 / Connect to the two local servers, send the sample lines, then change the fault and charge values to inspect alarm transitions.
- **15** 无需连接设备。运行预览比较四种分页，返回设计器修改「当前编辑页」和「运行时启动页」。 / Compare four navigation styles offline and change the edit page and runtime start page.
- **16** 在预览比较选择器、数值框和状态徽标。用固定温度报警练习历史页的条件组合、自定义时间和导出。 / Compare input styles and use the simulated temperature alarm to filter and export history.
- **19** 无需连接设备。按住「点动输送」观察电机松开即停，点「按下升温至 62 °C」观察单次排风联锁与报警，再切到第 2 页核对进出页状态和 500 ms 页面局部心跳。 / Run offline: hold the jog button to see release-on-up, raise temperature past 55 °C to trigger the single-shot fan interlock, and switch to tab 2 to observe page-scoped periodic updates.

<a id="card-reader-loopback"></a>

### 20 读卡与数值下发 / Card reader and HEX output

将[工程](20-读卡与数值下发.uidp)和[模拟器](20-card-reader-loopback.py)放在同一目录。在该目录用 Python 3.8 或更新版本运行以下命令。Windows 也可以用 `py -3`。模拟器只监听本机回环，读写和回送记录显示在终端，按 `Ctrl+C` 停止。

Keep the [project](20-读卡与数值下发.uidp) and [simulator](20-card-reader-loopback.py) together. Run this command from that folder with Python 3.8 or later. On Windows you can use `py -3`. Both listeners bind to loopback. The simulator prints traffic to the terminal. Press `Ctrl+C` to stop it.

```sh
python3 20-card-reader-loopback.py --show-reads
```

| 参数 / Option | 默认值与用途 / Default and purpose |
| --- | --- |
| `--modbus-port` | `46168`，Modbus TCP 端口。从站 `1`，保持寄存器 `16–17`，大端 `uint32`。 / Modbus TCP port. Unit `1`, holding registers `16–17`, big-endian `uint32`. |
| `--raw-port` | `46170`，将收到的字节回送为 `RX …` 文本。 / HEX echo port. Returns received bytes as an `RX …` text line. |
| `--initial-card` | `0x12345678`（`305419896`），可填写十进制或 `0x` 开头的十六进制。 / Starting card number. Accepts decimal or `0x`-prefixed hex. |
| `--show-reads` | 在终端显示每次 FC03，方便查看轮询频率。 / Print each FC03 read to see the polling cadence. |

修改端口时，同时在设计器修改对应 TCP 卡片的默认端口，两路地址都为 `127.0.0.1`。

If you change a port, update the corresponding TCP card's default port in Design. Both cards use `127.0.0.1`.

**中文步骤**

1. 打开工程，进入「预览运行」并点「运行预览」，连接两张 TCP 卡片。保持「启用采集」关闭，点「读一次」，核对十进制 `305419896` 和十六进制 `0x12345678`。
2. 打开「启用采集」，终端开始持续打印 `FC03 read`。将「周期（ms）」改为 `500` 并回车，观察读取变慢。周期接受 `0–60000`，`0` 使用配置的 `100 ms` 周期。关闭采集后仍可手动读写。
3. 在「越界拒绝」输入 `300`，点「写入（拒绝）」时不会发送 FC16。在「边界修正」输入 `300`，点「写入（修正）」，终端显示 `FC16 write 255`。点「读一次」，核对 `255` 和 `0xFF`。
4. 保持「工程量」为 `12.3`，换算 `round(value * 10)` 得到 `123`。回车或点「大端 UINT16」回送 `RX 00 7B`，点「小端 UINT16」回送 `RX 7B 00`。在「设备回送」查看。将工程量改为 `26` 后直接点「UINT8」，换算出的 `260` 超出类型范围，不会收到新回送。

**English steps**

1. Open the project, choose **Preview → Run preview**, and connect both TCP cards. Leave **启用采集** (Enable polling) off and click **读一次** (Read once). Check for decimal `305419896` and hex `0x12345678`.
2. Enable polling and watch `FC03 read` in the terminal. Enter `500` in **周期（ms）** (Period) and press Enter to slow the reads. The range is `0–60000` and `0` selects the configured `100 ms` period. Manual reads and writes remain available with polling off.
3. Enter `300` in **越界拒绝** (Reject) and click **写入（拒绝）**. No FC16 is sent. Enter `300` in **边界修正** (Clamp) and click **写入（修正）**. The terminal shows `FC16 write 255`. Read once to verify `255` and `0xFF`.
4. With **工程量** (Engineering value) at `12.3`, `round(value * 10)` gives `123`. Press Enter or click **大端 UINT16** to see `RX 00 7B`, then click **小端 UINT16** to see `RX 7B 00` in **设备回送** (Device echo). Change the input to `26` and click **UINT8** without pressing Enter. The converted value `260` exceeds the type range and no new echo arrives.

[工程数据、报警和布局的详细操作](../../docs/guide.zh.md#工程数据与报警) · [Data points, alarms, and layouts](../../docs/guide.en.md#project-data-and-alarms)
