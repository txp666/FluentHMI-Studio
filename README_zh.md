<p align="center"><img src="resources/logo.png" width="108" alt="FluentHMI Studio 标志"></p>
<h1 align="center">FluentHMI Studio</h1>
<p align="center">基于 C++/Qt 的原生工业上位机与测控工作台，集可视化多协议组态、音画波帧 4D 故障取证、自动工步测试、L1/L2 插件扩展与 `.uidpk` 加密签封独立交付于一体。</p>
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
  <a href="docs/release-notes/v1.0.0.md#本版更新">v1.0.0 更新说明</a> ·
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

| 核心能力 | FluentHMI Studio v1.0.0 提供的能力 |
| --- | --- |
| **原生多协议与 Sidecar 插件引擎** | 零外部依赖开箱支持 **串口**、多设备 **TCP/UDP**、**MQTT**、**Modbus RTU/TCP**（主/从站与 `.mbmap.json`）、**CAN / CAN FD**（PCAN / ZLG / SocketCAN / 虚拟总线、DBC、J1939、GB/T 27930、ISO-TP/UDS）、**西门子 S7comm**、原生 **OPC UA**（`open62541` + `Mbed TLS`、`Basic256Sha256` PKI 与在线浏览）、**三菱 MC（3E Binary TCP）**、零 VISA **SCPI**（IEEE 488.2 二进制块）、**倍福 ADS**，以及 **L2 `.fhmiplugin` 进程外 Sidecar 协议插件**（NDJSON-RPC 2.0，内置 EtherCAT CoE 从站与温箱参考插件）。 |
| **工程数据、自动测试序列、配方与模拟器** | 双屏三栏**工程数据**工作台、计算表达式与上下游引用追踪、报警防抖与恢复回差、7 种触发联动 + 原生 **`Timer`**（`timerExpired` + `sendCommand`）、可视化**自动测试序列引擎（`TestSequencer`）**（扫码 `SN`、失败安全收尾、离线 HTML/CSV/JSON 质检报告）、**参数配方管理**，以及默认开启硬件写入隔离的**内置数据点模拟器**。 |
| **4D 视觉故障取证、SQLite 历史与双 Y / X-Y 曲线** | **`VisionView`** 工业视觉流（MJPEG / 快照 / 目录监听 / 插件帧、ROI 叠加与 OK/NG 徽标）、**4D 故障录波与多源同步回放**（`0.0s` 锚点联动波形、报文/CAN 帧、报警操作与视觉关键帧）、单文件 **SQLite WAL** + 自动分卷 CSV 数据记录器、**双 Y 轴与 X-Y 轨迹包络** `RealtimeChart`，以及**通信诊断面板**（分块/分节点 RTT 与 UI 抖动）。 |
| **120 种内置控件、行业模板库与 `.uidpk` 加密签封** | **120 种内置控件**（42 种 Fluent/布局/图表/视觉/计时/通信控件 + 78 种自解释工业与电子动态控件）+ **L1 `.fhmipack` SVG 动态图元包**、Studio 内置**「行业标杆模板库」**（6 套开箱工位）、**Kiosk / 三级权限**与 Ed25519 签名 `audit.sqlite` 审计账本，以及 **Monocypher `.uidpk` 加密签封只读交付**与 `expectedPublicKey` 公钥钉扎。 |

## 核心工作流：从组态联调到可信独立交付

### 1. 可视化画布、行业标杆模板库与多协议接入

既可从空画布拖拽搭建，也可按 `Ctrl+Shift+N` 打开内置**「行业标杆模板库」**，直接基于 6 套开箱即用的行业工位（新能源 BMS 72h 老化台、电驱伺服联调台、PLC + 机器视觉 EOL 终检站、ATE 伺服执行器终检、智能多协议实验台、AOI 4D 故障取证）新建工程副本。画布支持从 **OPC UA 地址空间**、**CAN DBC** 或 **Modbus `.mbmap.json`** 批量建点，并可通过 **L1 `.fhmipack` SVG 图元包**与 **L2 `.fhmiplugin` 进程外协议插件**按需扩展。[从空工程搭建收发链路](docs/guide.zh.md#从空工程搭建一条收发链路) · [连接与收发方向](docs/guide.zh.md#配置连接与收发方向) · [多协议与插件系统](docs/uidp/protocols-and-plugins.md)

### 2. 大规模工程数据、自动测试序列与参数配方工作台

打开「工程数据」按业务分类或通信拓扑管理 2,000+ 点表不卡顿，内联试算计算表达式（如 `3674 - 3633 = 41 mV`）、追踪上下游引用、配置防抖回差报警，并可在同一工作台编排带扫码 `SN` 校验与离线 HTML/CSV/JSON 质检报告的**自动测试序列（`TestSequencer`）**及多套**参数配方**。工作台支持双屏独立窗口，与画布共用保存、撤销与重做。[工程数据与报警](docs/guide.zh.md#工程数据与报警) · [自动测试序列与 ADS](docs/uidp/test-sequencer-and-ads.md)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/workspace-zh-dark.jpg">
  <img src="docs/images/workspace-zh-light.jpg" alt="四个业务分类、十个工程数据点。右栏显示单体压差的两个试算输入、41 mV 的结果及上下游引用。">
</picture>

### 3. 实时联调、4D 故障取证与 `.uidpk` 加密签封交付

在「预览运行」直连真实设备或通过**内置数据点模拟器**（默认隔离真实硬件写入）完成无硬件验证；使用**双 Y 轴 / X-Y 包络曲线**追踪趋势、在「通信诊断」定位轮询耗时与 UI 抖动、开启 **SQLite WAL + 分卷 CSV 后台记录**，并用 **4D 故障录波**在异常时原子锁定故障前后波形、报文/CAN 帧、报警操作与 `VisionView` 视觉关键帧。

调试完成后，通过「签封与导出应用」一键打包原生运行器 `FluentHMIRuntime`、资源、协议栈、Sidecar 插件、Kiosk/三级权限策略以及基于 **Monocypher（Ed25519 + Argon2id + XChaCha20-Poly1305）** 的只读加密 **`.uidpk`** 运行包（零明文 `.uidp` 落地、`deployment.json` 自动钉扎 `expectedPublicKey`、macOS 内嵌插件由内向外 `codesign` 加固）。[核对报文与排错](docs/guide.zh.md#核对报文与排错) · [`.uidpk` 加密签封交付](docs/uidp/sealed-delivery.md) · [导出独立应用](docs/build.zh.md#导出独立应用)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/preview-zh-dark.jpg">
  <img src="docs/images/preview-zh-light.jpg" alt="运行中的试验台。两路虚拟 CAN 已连接，冷却回路显示 Modbus 读数、两条温度曲线、泵控制反馈及报警记录。">
</picture>

<details>
<summary>展开查看 v1.0.0 核心特性界面（.uidpk 加密签封、行业模板库、自动测试序列、4D 视觉取证、双 Y / X-Y 曲线与 OPC UA）</summary>

![签封与导出应用对话框（SealedExportDialog）与 .uidpk 加密签封工作流](docs/images/v0.19.0/sealed-export-and-uidpk.png)

![Studio 内置行业标杆模板库（TemplateGalleryDialog）：6 套开箱即用行业工位](docs/images/v0.19.0/industry-template-gallery.png)

![新能源 BMS / 程控电源 72h 老化测试台（bms-ate-aging-bench.uidp）](docs/images/v0.19.0/bms-ate-aging-bench.png)

![电驱与伺服参数整定联调台与 PLC + 机器视觉 EOL 终检站](docs/images/v0.19.0/servo-and-vision-eol-templates.png)

![可视化工步测试序列执行与离线质检报告](docs/images/v0.18.0/test-sequencer-execution.png)

![原生 Timer 定时器 / 倒计时器控件与到期回调配置](docs/images/v0.18.0/timer-widget-showcase.png)

![4D 故障录波与多源同步回放：波形、报文、报警操作与视觉关键帧 0.0s 对齐](docs/images/v0.16.0/fault-playback-4d-vision.png)

![RealtimeChart 双 Y 轴多量纲趋势与 X-Y 轨迹包络线判定](docs/images/v0.15.0/multi-axis-and-xy-charts.png)

![OPC UA 在线地址空间浏览与一键批量导入工程数据点](docs/images/v0.14.0/opcua-node-browser.png)

</details>

## 协议与能力矩阵

| 类别 | 支持的配置与能力 | 参考 |
| --- | --- | --- |
| **串口、TCP/UDP 与 MQTT** | 串口、支持 IPv4/IPv6 端点的多设备 TCP 客户端、TCP 服务端、UDP 节点，以及 MQTT 主题发布与订阅。 | [连接配置](docs/guide.zh.md#配置连接与收发方向) · [一张 TCP 卡连接多台设备](docs/guide.zh.md#一张-tcp-卡连接多台设备) |
| **CAN / CAN FD 与诊断** | 经典 CAN 与 CAN FD，按平台支持 PCAN、ZLG、SocketCAN。单卡支持 `CAN0`–`CAN7`，进程内共享虚拟总线 `vcan0`–`vcan3`；支持 DBC 解码、位图编辑、SAE J1939 / GB/T 27930 多帧传输与 ISO-TP UDS 诊断。 | [多通道](docs/uidp/can.md#can-multichannel) · [位图实训](docs/tutorials/can-bit-map.zh.md#在-can-配置卡上查看信号) · [多帧传输](docs/uidp/can.md#can-multiframe) |
| **Modbus、S7、OPC UA、三菱 MC、SCPI 与倍福 ADS** | **Modbus RTU/TCP**（`.mbmap.json`、16/32/64 位、本机从站、FC16）、**西门子 S7comm**（连续块合并读）、原生 **OPC UA**（`open62541` + `Mbed TLS`、`Basic256Sha256` PKI、在线浏览与订阅）、**三菱 MELSEC MC（3E Binary TCP）**、零 VISA **SCPI**（IEEE 488.2 `#1..#9` 二进制块）与零驱动 **倍福 TwinCAT ADS Pure TCP**。 | [Modbus 点表](docs/uidp/modbus-map.md) · [S7 实训](docs/tutorials/13-s7-plc.zh.md) · [MC / SCPI / 插件](docs/uidp/protocols-and-plugins.md) · [ADS 与测试序列](docs/uidp/test-sequencer-and-ads.md) |
| **L1 `.fhmipack` 与 L2 `.fhmiplugin` 插件扩展** | **L1 `.fhmipack`**：声明式 SVG 动态图元包。**L2 `.fhmiplugin`**：进程外 `NDJSON-RPC 2.0` 协议插件（`ProviderHost` 守护、熔断与导出自动随包打包；附温湿度箱与 EtherCAT CoE 从站参考插件）。 | [视觉与图元包](docs/uidp/vision-and-packs.md) · [Sidecar 插件](docs/uidp/protocols-and-plugins.md) |
| **工程数据、报警、测试序列与 `Timer`** | 双屏三栏工作台、DBC/OPC UA/Modbus 批量建点、防抖回差报警、7 种触发联动 + 原生 **`Timer`**（`timerExpired` + `sendCommand`），以及可视化 **Test Sequencer**（设值回读、范围/文本判定、等待、延时、视觉抓拍、扫码 `SN`、离线 HTML/CSV/JSON 报告）。 | [工程数据](docs/guide.zh.md#工程数据与报警) · [报警防抖与回差](docs/uidp/alarms.md#报警防抖与回差) · [自动测试序列](docs/uidp/test-sequencer-and-ads.md) |
| **4D 视觉故障取证、SQLite 历史与配方** | **`VisionView`**（MJPEG / 快照 / 目录监听 / 插件帧、ROI 与 OK/NG）、**4D 故障录波**（波形 + 报文/CAN + 报警操作 + 视觉关键帧）、单文件 **SQLite WAL** + 分卷 CSV 数据记录器、**参数配方管理**、**通信诊断面板**与硬件写入隔离**数据点模拟器**。 | [视觉与 4D 取证](docs/uidp/vision-and-packs.md) · [v1.0.0 更新说明](docs/release-notes/v1.0.0.md#本版更新) |
| **120 种控件、曲线、Kiosk 审计与 `.uidpk` 交付** | **120 种内置控件**（42 种 Fluent/布局/图表/视觉/计时/通信 + 78 种工业与电子动态控件）、双 Y / `X-Y` 包络 `RealtimeChart`、搜索排序 `DataTable`、**Kiosk / 三级权限**与 Ed25519 签名 `audit.sqlite` 账本，以及 **Monocypher `.uidpk` 加密签封交付**与公钥钉扎。 | [控件属性参考](docs/uidp-widgets.md) · [权限与审计](docs/uidp/runtime-policy.md) · [`.uidpk` 签封交付](docs/uidp/sealed-delivery.md) |

## 快速开始

下载对应平台的 Windows x64 ZIP、macOS 通用版应用或 Linux x64/arm64 DEB 安装包。安装包随附 `examples/` 与 `examples/tutorials/` 下 **45+ 个工程数据点驱动的示例与实训工程**及 Studio 内置**「行业标杆模板库」**（`Ctrl+Shift+N`），无需外设即可通过本机回环或预览内置的**数据点模拟器**直接上手。[安装与示例位置](docs/build.zh.md#安装)

| 标杆模板 / 实训 | 操作 | 可核对的结果 |
| --- | --- | --- |
| [新能源 BMS / 程控电源 72h 老化台](examples/bms-ate-aging-bench.uidp) | 在工具栏点「行业模板」（`Ctrl+Shift+N`）打开，启动预览内置模拟器，运行 72h 循环 `Timer` 与老化前点检序列。 | 16S 电芯矩阵、双 Y 轴总压/总流曲线、72h 倒计时到期回调与自动点检报告开箱即用。 |
| [电驱与伺服参数整定联调台](examples/servo-drive-commissioning-bench.uidp) | 从「行业模板」打开，连接三菱 MC 3E / EtherCAT CoE 参考插件（或模拟器），查看 X-Y 轨迹包络与 4D 故障录波。 | 转速仪表、X-Y 包络线合格判定、驻留计时器与故障录波协同运行。 |
| [PLC + 机器视觉 + 扫码 EOL 终检站](examples/plc-vision-eol-station.uidp) | 从「行业模板」打开，扫码或输入 `SN`，运行含 `VisionView` 外观判定的 EOL 自动测试序列。 | 依次校验夹紧、气压、泄漏率、视觉判定（`Vision_Verdict == 1`）与绝缘电阻，自动生成离线质检报告。 |
| [17 · TCP 回环与帧模板](examples/tutorials/17-数据收发与帧模板.uidp) | 先连接右侧模拟设备，再连接左侧上位机。用「发送转速」下发 `1500`，再点「回送设备反馈」。 | 两端均显示 `1500 rpm`，曲线增加一个采样点。[分步实训](docs/tutorials/17-frame-io.zh.md#17-入门共用一份帧模板) |
| [18 · 虚拟 CAN 多帧与 UDS](examples/tutorials/18-CAN多帧传输与UDS诊断.uidp) | 在第一页连接虚拟 CAN 并发送 BMV 单体电压报文；在诊断页请求 VIN 并依次模拟 `0x78` 延迟响应与肯定响应。 | 四个数据包重组出单体电压，`0x78` 延长 UDS 等待并由最终回复给出 VIN。 |

用命令行校验明文 `.uidp` 或签封 `.uidpk` 运行包，并一键导出独立桌面应用，将完整导出目录复制到同系统同架构的目标机即可运行。[命令行与部署](docs/build.zh.md#导出独立应用)

```sh
FluentHMIRuntime project.uidp --check
FluentHMIRuntime station.uidpk --check-runtime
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
| 接入 CAN / CAN FD、S7、OPC UA、三菱 MC、SCPI 或倍福 ADS | [CAN 适配器](docs/build.zh.md#can-适配器) · [S7 实训](docs/tutorials/13-s7-plc.zh.md) · [OPC UA 示例](examples/opcua-demo.uidp) · [MC / SCPI / 插件](docs/uidp/protocols-and-plugins.md) |
| 配置 4D 视觉取证、自动测试序列或 SVG / Sidecar 插件 | [视觉与图元包](docs/uidp/vision-and-packs.md) · [测试序列与 ADS](docs/uidp/test-sequencer-and-ads.md) · [插件系统](docs/uidp/protocols-and-plugins.md) |
| 启用 Kiosk/三级权限、签名审计或导出 `.uidpk` 加密运行包 | [交付与权限策略](docs/uidp/runtime-policy.md) · [`.uidpk` 签封交付](docs/uidp/sealed-delivery.md) · [导出独立应用](docs/build.zh.md#导出独立应用) |
| 从源码自行构建 Studio 或了解软件架构 | [从源码构建](docs/build.zh.md#从源码构建) · [软件架构](docs/architecture.md) |

## AI 辅助搭建与开放 UIDP 格式

在「设置 → AI 助手」配置并测试 OpenAI 兼容接口或本地 Ollama 模型。回到「界面设计 → AI 助手」，选中控件，提供设备协议、一条样例报文和预期读数。核对变更差异，点「应用到工程」后运行预览验证，一次撤销即可还原本次修改。[内置助手操作步骤](docs/guide.zh.md#用-ai-助手修改工程)

`.uidp` 是可编辑的 UTF-8 JSON 文件。使用外部大模型时，可将下面的格式参考原文地址和样例报文一起提供给模型。生成后先运行 `FluentHMIRuntime project.uidp --check`，再在预览里核对解析值与下发目标。[格式说明与完整示例](docs/uidp-format.md)

```text
https://raw.githubusercontent.com/txp666/FluentHMI-Studio/main/docs/uidp-format.md
```

<a id="与-python-版相比"></a>

## 相关工具与工程兼容

Studio **v1.0.0** 完整保持 **UIDP 1.0 至 1.6** 工程格式兼容；已有工程按所用功能继续保留最低格式版本。使用 v1.0.0 重新导出独立应用，即可更新随包运行器 `FluentHMIRuntime`，一次获得 Monocypher `.uidpk` 加密签封交付与公钥钉扎、Kiosk/三级权限与 Ed25519 签名审计、自动测试序列与原生 `Timer`、4D 视觉故障取证、双 Y / X-Y 曲线、三菱 MC 3E / SCPI / 倍福 ADS / 原生 OPC UA 以及 L1/L2 插件能力。[查看 v1.0.0 正式版完整更新说明（含 v0.15–v0.19）](docs/release-notes/v1.0.0.md#本版更新)

| 工具 | 与 Studio 的关系 |
| --- | --- |
| FluentQtWidgets | 设计器和导出运行器使用的原生 C++/Qt 6 控件库（`v0.3.3`）。[FluentQtWidgets](https://github.com/txp666/FluentQtWidgets) |
| PyQt UI Designer | 两款设计器可交换仅使用双方共有功能的 UIDP 工程。Python 版可导出可编辑的 Python 源码或用 Nuitka 打包。使用 Studio 专有功能时，随工程交付 Studio 导出的运行器。[PyQt UI Designer](https://github.com/txp666/PyQt-UI-Designer) |
| modusignal 自定义设备 | 可在浏览器中运行受支持的工程。串口设备通过 Web Serial 接入，网络连接使用 WebSocket 端点。[modusignal 自定义设备](https://modusignal.cn/#custom) |
| FluentPLC Simulator | 提供经典 S7 服务端，用于本机 PLC 读写测试。[FluentPLC Simulator](https://github.com/txp666/FluentPLC-Simulator) |

## 开源许可

FluentHMI Studio 采用 **GPL-3.0** 许可，随包第三方工业协议与密码学库均集成自未修改的上游开源版本并附带完整许可说明：

- **FluentHMI Studio**：GPL-3.0 — [LICENSE](LICENSE)
- **Snap7 1.4.3**（动态链接）：LGPL-3.0-or-later — [Snap7 许可、源码与补丁说明](third_party/SNAP7-NOTICE.md)
- **open62541 v1.4.9**（静态链接）：MPL-2.0 — [open62541 许可、源码与构建期补丁说明](third_party/OPEN62541-NOTICE.md)
- **Mbed TLS 3.6.5 LTS**（静态链接）：Apache-2.0 — [Mbed TLS 许可与源码说明](third_party/MBEDTLS-NOTICE.md)
- **Monocypher 4.0.2**（静态链接）：CC0-1.0 OR BSD-2-Clause — [Monocypher 许可说明](third_party/monocypher/LICENCE.md)
