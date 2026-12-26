<p align="center"><img src="resources/logo.png" width="108" alt="FluentHMI Studio 标志"></p>
<h1 align="center">FluentHMI Studio</h1>
<p align="center">基于 C++/Qt 的原生上位机工作台，集可视化界面组态、多协议工业联调、SQLite 数据与故障录波、独立桌面应用交付于一体。</p>
<p align="center">
  <a href="https://github.com/txp666/FluentHMI-Studio/releases/latest"><img src="https://img.shields.io/github/v/release/txp666/FluentHMI-Studio?label=release" alt="GitHub 发行版本"></a>
  <a href="https://github.com/txp666/FluentHMI-Studio/actions/workflows/ci.yml"><img src="https://img.shields.io/github/actions/workflow/status/txp666/FluentHMI-Studio/ci.yml?branch=main&amp;label=CI" alt="main 分支 CI 状态"></a>
  <a href="docs/build.zh.md#安装"><img src="https://img.shields.io/static/v1?label=platforms&amp;message=Windows%20x64%20%7C%20macOS%20universal%20%7C%20Linux%20x64%2Farm64&amp;color=496577" alt="Windows x64 | macOS 通用版 | Linux x64/arm64"></a>
  <img src="https://img.shields.io/static/v1?label=Qt&amp;message=6.12.1&amp;color=41cd52" alt="Qt 6.12.1">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-blue" alt="GPL-3.0 许可"></a>
</p>
<p align="center">
  <a href="README.md">English</a> ·
  <a href="docs/guide.zh.md">使用手册</a> ·
  <a href="examples/tutorials/README.md">示例与实训</a> ·
  <a href="docs/release-notes/v0.14.0.md#本版更新">v0.14.0 更新说明</a> ·
  <a href="https://hmi.modusignal.cn/">官网</a> ·
  <a href="https://github.com/txp666/FluentHMI-Studio/releases">下载</a>
</p>
<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/designer-zh-dark.jpg">
    <img src="docs/images/designer-zh-light.jpg" alt="界面设计中的电池管理与冷却试验台。画布已选中荷电状态仪表，右侧属性栏显示数据绑定。">
  </picture>
</p>

## 核心特性一览

| 核心能力 | FluentHMI Studio v0.14.0 提供的能力 |
| --- | --- |
| **原生多协议通信引擎** | 开箱即用支持 **串口**、多设备 **TCP/UDP**、**MQTT**、**Modbus RTU/TCP**（主站/从站与 `.mbmap.json` 点表）、**CAN / CAN FD**（PCAN / ZLG / SocketCAN / 虚拟总线、DBC、J1939、GB/T 27930、ISO-TP/UDS）、**西门子 S7comm** 以及原生 **OPC UA**（内置 `open62541` + `Mbed TLS`、`Basic256Sha256` PKI 证书信任与在线地址空间浏览）。 |
| **工程数据、配方与无硬件模拟** | 支持双屏独立窗口的三栏**工程数据**工作台、计算表达式与上下游引用追踪、报警防抖与恢复回差、7 种触发时机的联动规则、**参数配方管理**（差异对比、失败即停保护、自动回读校验），以及默认开启硬件写入隔离的**内置数据点模拟器**。 |
| **SQLite 数据记录、故障录波与诊断** | 内置零依赖单文件 **SQLite WAL** 本地历史库与自动分卷 **CSV** 通用数据记录器（界面暂停时后台照常采集）、前后窗**故障录波与多源同步回放**（`0.0s` 锚点联动波形、原始报文/CAN 帧、报警与操作记录），以及**通信诊断面板**（分块/分节点 RTT 与 UI 主线程抖动监测）。 |
| **110+ 控件与零依赖独立交付** | 内置 **114 种控件**（36 种 Fluent/布局/图表/通信控件 + 78 种自解释工业与电子动态控件，支持可视化 `stateMap` 协议映射、真实时间轴 `RealtimeChart`、搜索/排序/冻结首列 `DataTable`），一键**导出独立应用**（原生 `FluentHMIRuntime`，无需 Python 或外部数据库）与 AI 友好的 UTF-8 JSON `.uidp` 工程格式。 |

## 核心工作流：从组态联调到独立交付

### 1. 可视化画布与多协议快速建点

在画布放置连接卡片，为显示控件绑定工程数据点、为操作控件指定下发目标，也可直接通过 **OPC UA 在线地址空间浏览**、**CAN DBC 文件**或 **Modbus `.mbmap.json` 点表**一键批量导入工程数据点。上图试验台中，`CAN0` 采集电池包总压、总流与 SOC，`CAN1` 采集单体电压，Modbus RTU 从站负责冷却回路，各控件独立路由互不干扰。[从空工程搭建收发链路](docs/guide.zh.md#从空工程搭建一条收发链路) · [连接与收发方向](docs/guide.zh.md#配置连接与收发方向)

### 2. 工程数据、防抖报警与参数配方工作台

打开「工程数据」，按业务分类或通信拓扑浏览、在大点表中高速搜索与编辑。用表达式试算实时校验计算点（如输入 `3674` 与 `3633` mV 得到 `41` mV 单体压差），沿上下游引用快速定位界面控件与报警，配置触发/恢复延时与恢复回差抑制抖动刷屏，并在运行中管理多套设备参数配方。工作台可拖到第二块屏幕独立操作，与画布共用保存、撤销与重做。[工程数据与报警](docs/guide.zh.md#工程数据与报警)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/workspace-zh-dark.jpg">
  <img src="docs/images/workspace-zh-light.jpg" alt="四个业务分类、十个工程数据点。右栏显示单体压差的两个试算输入、41 mV 的结果及上下游引用。">
</picture>

### 3. 实时联调、录波诊断与独立应用导出

在「预览运行」直接联调真实设备，或借助**内置数据点模拟器**（默认隔离真实硬件写入）完成无硬件验证。在真实时间轴曲线上追踪趋势、在「通信诊断」定位轮询耗时与 UI 抖动、开启后台 **SQLite + 自动分卷 CSV 数据记录**，并启用**故障录波**在异常发生时自动锁定故障前 30 秒与后 10 秒的波形、原始报文、报警与操作全链路证据。

调试完成后，点「导出应用」即可将原生运行器 `FluentHMIRuntime`、工程、资源、内置 SQLite 历史库、原生 OPC UA 客户端与主题配置一并打包交付同平台目标机。[核对报文与排错](docs/guide.zh.md#核对报文与排错) · [导出独立应用](docs/build.zh.md#导出独立应用)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/preview-zh-dark.jpg">
  <img src="docs/images/preview-zh-light.jpg" alt="运行中的试验台。两路虚拟 CAN 已连接，冷却回路显示 Modbus 读数、两条温度曲线、泵控制反馈及报警记录。">
</picture>

<details>
<summary>展开查看 v0.11–v0.14 现场联调与 OPC UA 核心界面（OPC UA 浏览、故障同步回放、参数配方、SQLite 历史回看、通信诊断）</summary>

![OPC UA 实时运行总览：OpcUaConfigCard 在线连接、工程数据点仪表与真实时间轴曲线](docs/images/v0.14.0/opcua-runtime-overview.png)

![OPC UA 在线地址空间浏览与一键批量导入工程数据点](docs/images/v0.14.0/opcua-node-browser.png)

![故障录波与多源同步回放：0.0s 故障锚点波形与报文/报警/操作双向联动时间轴](docs/images/v0.13.0/fault-synchronized-playback.png)

![参数配方管理：当前值与目标值差异对比、失败即停保护与自动回读校验](docs/images/v0.13.0/parameter-recipe-manager.png)

![SQLite WAL 历史查询与多曲线真实时间轴回看](docs/images/v0.12.0/history-trend-playback.png)

![通信诊断面板：连接 RTT、轮询块明细与 UI 主线程抖动](docs/images/v0.11.0/comm-diagnostics.png)

</details>

## 协议与能力矩阵

| 类别 | 支持的配置与能力 | 参考 |
| --- | --- | --- |
| **串口、TCP/UDP 与 MQTT** | 串口、支持 IPv4/IPv6 端点的多设备 TCP 客户端、TCP 服务端、UDP 节点，以及 MQTT 主题发布与订阅。 | [连接配置](docs/guide.zh.md#配置连接与收发方向) · [一张 TCP 卡连接多台设备](docs/guide.zh.md#一张-tcp-卡连接多台设备) |
| **CAN / CAN FD 与诊断** | 经典 CAN 与 CAN FD，按平台支持 PCAN、ZLG、SocketCAN。单卡支持 `CAN0`–`CAN7`，进程内共享虚拟总线可选 `vcan0`–`vcan3`。支持 DBC 解码、信号位图编辑、SAE J1939 与 GB/T 27930 多帧传输，以及基于 ISO-TP 的 UDS 诊断。 | [多通道](docs/uidp/can.md#can-multichannel) · [位图实训](docs/tutorials/can-bit-map.zh.md#在-can-配置卡上查看信号) · [多帧传输](docs/uidp/can.md#can-multiframe) |
| **Modbus、西门子 S7 与原生 OPC UA** | **Modbus RTU/TCP**：工程参数启停与动态周期、本机从站模拟、16/32/64 位字节序/字序、`.mbmap.json` 点表挂载、双向换算与 FC16 单寄存器写入。**西门子 S7**：经典 S7comm 绝对地址读写。**原生 OPC UA**：静态内置 `open62541` + `Mbed TLS`、`None`/`Basic256Sha256`（签名/加密）PKI 证书信任、匿名/用户名密码认证、在线地址空间浏览与批量建点、每连接独立线程 `Subscription` 推送与 `Auto` 写入类型自动发现。 | [Modbus 设备点表](docs/uidp/modbus-map.md) · [S7 联调](docs/tutorials/13-s7-plc.zh.md) · [S7 示例](examples/s7-demo.uidp) · [OPC UA 示例](examples/opcua-demo.uidp) |
| **帧格式、命令与回复校验** | 接收和发送共用 HEX、ASCII 文本、JSON 帧模板。输入框支持数值范围校验，HEX 发送支持先表达式换算再编码。按钮支持点动、开关支持自锁，命令支持等待设备回复并按条件判成败及周期任务下发。 | [共用帧格式模板](docs/guide.zh.md#共用帧格式模板) · [发送、确认与周期任务](docs/guide.zh.md#发送确认与周期任务) |
| **工程数据、报警与联动** | 支持双屏独立窗口的三栏工作台、业务分类与通信拓扑、批量迁移路由、DBC/OPC UA/Modbus 批量建点、报警触发/恢复延时防抖与回差（`raiseDelayMs`/`clearDelayMs`/`clearCondition`），以及 7 种触发时机的联动规则。 | [工作台与批量操作](docs/guide.zh.md#工程数据与报警) · [报警防抖与回差](docs/uidp/alarms.md#报警防抖与回差) · [规则触发时机](docs/uidp/alarms.md#触发时机与执行动作) |
| **数据记录、故障录波、配方与诊断** | 内置单文件 **SQLite WAL** + 自动分卷 CSV **通用数据记录器**（定时/变化/条件触发，界面暂停不丢数据）及历史曲线回看；前后窗**故障录波与多源同步回放**（波形 + 报文/CAN + 报警 + 操作）；**参数配方管理**（差异对比、失败即停、自动回读校验）；**通信诊断面板**（分块/分节点 RTT 与 UI 抖动）；**内置工程数据点模拟器**（硬件写入隔离）。 | [v0.14.0 更新说明](docs/release-notes/v0.14.0.md#本版更新) |
| **110+ 控件、曲线与外观** | **114 种内置控件**（36 种 Fluent/布局/图表/通信控件 + 78 种自解释工业与电子动态控件，支持 `stateMap` 可视化协议映射与 `DcPowerSupply`/`BmsCellMatrix` 多点直驱）、`RealtimeChart` 采样序号/相对时间/真实时间三横轴、`DataTable` 内联搜索/数值排序/冻结首列/Excel TSV 复制、按位宽补零 HEX/BIN 显示、共享枚举、区间颜色与浅/深色主题。 | [分页与控件外观](docs/guide.zh.md#分页导航与控件外观) · [控件属性参考](docs/uidp-widgets.md) |

## 快速开始

下载对应平台的 Windows x64 ZIP、macOS 通用版应用或 Linux x64/arm64 DEB 安装包。安装包随附 `examples/` 与 `examples/tutorials/` 下 **40+ 个工程数据点驱动的示例与实训工程**，既可直接运行下列本机回环实训，也能用预览内置的**数据点模拟器**无硬件上手。[安装与示例位置](docs/build.zh.md#安装)

| 实训 / 示例 | 操作 | 可核对的结果 |
| --- | --- | --- |
| [17 · TCP 回环与帧模板](examples/tutorials/17-数据收发与帧模板.uidp) | 先连接右侧模拟设备，再连接左侧上位机。用「发送转速」下发 `1500`，再点「回送设备反馈」，两次均确认发送。 | 两端均显示 `1500 rpm`，曲线增加一个采样点。[分步实训](docs/tutorials/17-frame-io.zh.md#17-入门共用一份帧模板) |
| [18 · 虚拟 CAN 多帧与 UDS](examples/tutorials/18-CAN多帧传输与UDS诊断.uidp) | 在第一页连接虚拟 CAN，发送 BMV 单体电压报文。在诊断页连接后请求 VIN，依次模拟延迟响应和肯定响应。 | 四个数据包重组出单体电压。收到 `0x78` 后，UDS 等待时间延长，最终回复给出 VIN。 |
| [19 · 点动、自锁与联动规则](examples/tutorials/19-点动自锁与联动规则.uidp) | 按住再松开输送电机点动按钮。确认自动排风联锁已投入，再将模拟温度升至 62 °C。 | 松手即停机。温度越过阈值时，排风联锁触发一次。 |
| [OPC UA 电机站综合示例](examples/opcua-demo.uidp) | 打开示例工程，将 `OpcUaConfigCard` 指向本机或局域网 OPC UA 服务器（或直接用预览内置模拟器），并在「工程数据」中体验「浏览 OPC UA 节点」。 | 实时订阅值驱动仪表、真实时间轴趋势与指示灯，可写节点支持按钮下发与参数配方自动回读校验。 |

用命令行校验已保存的工程并一键导出独立应用，将完整导出目录复制到同系统同架构的目标机即可运行。[命令行与部署](docs/build.zh.md#导出独立应用)

```sh
FluentHMIRuntime project.uidp --check
FluentHMIStudio --export out project.uidp
```

## 控件与动态组态一览

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/widgets-zh-dark.jpg">
  <img src="docs/images/widgets-zh-light.jpg" alt="可编辑的控件工程，包含 Fluent 输入控件、指示灯、分页容器、图表、通信卡片和报警。">
</picture>

动态工程用样例报文驱动泵、储罐、传送带、电池和数字时序图。打开工程即可查看每个控件的绑定与 `stateMap` 协议映射。[中文控件一览](docs/images/widgets.uidp) · [英文控件一览](docs/images/widgets-en.uidp) · [动态控件全景](examples/industrial/动态控件全景.uidp)

![工业控件随回放的样例报文更新状态](docs/images/widgets-dynamic-zh.gif)

## 按任务查文档与实训

在 Studio 侧栏点「使用帮助」或按 **F1**，即可打开随包提供的离线使用手册。

| 任务 | 文档或实训 |
| --- | --- |
| 搭建界面并绑定第一个设备读数 | [从空工程搭建](docs/guide.zh.md#从空工程搭建一条收发链路) · [绑定设备读数](docs/guide.zh.md#把设备读数显示出来) |
| 解析报文或排查字段缺失 | [同连接多接收模板](docs/tutorials/17-frame-io.zh.md#1710-同连接多接收模板) · [核对报文](docs/guide.zh.md#核对报文与排错) |
| 接入 CAN / CAN FD、西门子 S7 或 OPC UA | [适配器驱动](docs/build.zh.md#can-适配器) · [CAN FD 位图实训](docs/tutorials/can-bit-map.zh.md#看-12-字节的-can-fd-样例) · [S7 模拟器实训](docs/tutorials/13-s7-plc.zh.md) · [OPC UA 示例](examples/opcua-demo.uidp) |
| 配置表达式、防抖报警或联动规则 | [工程数据与报警](docs/guide.zh.md#工程数据与报警) · [报警防抖与回差](docs/uidp/alarms.md#报警防抖与回差) · [联动规则](docs/guide.zh.md#联动规则) |
| 部署操作站或从源码自行构建 Studio | [安装与部署](docs/build.zh.md#导出独立应用) · [从源码构建](docs/build.zh.md#从源码构建) · [软件架构](docs/architecture.md) |

## AI 辅助搭建与开放 UIDP 格式

在「设置 → AI 助手」配置并测试 OpenAI 兼容接口或本地 Ollama 模型。回到「界面设计 → AI 助手」，选中控件，提供设备协议、一条样例报文和预期读数。核对变更差异，点「应用到工程」后运行预览验证，一次撤销即可还原本次修改。[内置助手操作步骤](docs/guide.zh.md#用-ai-助手修改工程)

`.uidp` 是可编辑的 UTF-8 JSON 文件。使用外部大模型时，可将下面的格式参考原文地址和样例报文一起提供给模型。生成后先运行 `FluentHMIRuntime project.uidp --check`，再在预览里核对解析值与下发目标。[格式说明与完整示例](docs/uidp-format.md)

```text
https://raw.githubusercontent.com/txp666/FluentHMI-Studio/main/docs/uidp-format.md
```

<a id="与-python-版相比"></a>

## 相关工具与工程兼容

Studio **v0.14.0** 完整保持 **UIDP 1.0 至 1.5** 工程格式兼容，无新增格式版本；已有工程按所用功能继续保留最低格式版本。使用 v0.14.0 重新导出独立应用，即可更新随包运行器 `FluentHMIRuntime`，一次获得原生 OPC UA 客户端（`open62541` + `Mbed TLS`）、故障录波与多源同步回放、参数配方管理、内置 SQLite WAL 通用数据记录器与历史曲线回看、`RealtimeChart` 真实时间轴、通信诊断面板、报警防抖/回差以及增强版 `DataTable`。[查看 v0.14.0 正式版完整更新说明（含 v0.11–v0.14）](docs/release-notes/v0.14.0.md#本版更新)

| 工具 | 与 Studio 的关系 |
| --- | --- |
| FluentQtWidgets | 设计器和导出运行器使用的原生 C++/Qt 6 控件库（`v0.3.3`）。[FluentQtWidgets](https://github.com/txp666/FluentQtWidgets) |
| PyQt UI Designer | 两款设计器可交换仅使用双方共有功能的 UIDP 工程。Python 版可导出可编辑的 Python 源码或用 Nuitka 打包。使用 Studio 专有功能时，随工程交付 Studio 导出的运行器。[PyQt UI Designer](https://github.com/txp666/PyQt-UI-Designer) |
| modusignal 自定义设备 | 可在浏览器中运行受支持的工程。串口设备通过 Web Serial 接入，网络连接使用 WebSocket 端点。[modusignal 自定义设备](https://modusignal.cn/#custom) |
| FluentPLC Simulator | 提供经典 S7 服务端，用于本机 PLC 读写测试。[FluentPLC Simulator](https://github.com/txp666/FluentPLC-Simulator) |

## 开源许可

FluentHMI Studio 采用 **GPL-3.0** 许可，随包第三方工业协议库均通过未修改的官方 Git 子模块集成并附带完整许可说明：

- **FluentHMI Studio**：GPL-3.0 — [LICENSE](LICENSE)
- **Snap7 1.4.3**（动态链接）：LGPL-3.0-or-later — [Snap7 许可、源码与补丁说明](third_party/SNAP7-NOTICE.md)
- **open62541 v1.4.9**（静态链接）：MPL-2.0 — [open62541 许可、源码与构建期补丁说明](third_party/OPEN62541-NOTICE.md)
- **Mbed TLS 3.6.5 LTS**（静态链接）：Apache-2.0 — [Mbed TLS 许可与源码说明](third_party/MBEDTLS-NOTICE.md)
