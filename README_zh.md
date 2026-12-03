<p align="center"><img src="resources/logo.png" width="108" alt="FluentHMI Studio 标志"></p>
<h1 align="center">FluentHMI Studio</h1>
<p align="center">基于 C++/Qt 的原生上位机工作台，用于界面组态、设备协议联调与独立桌面应用交付。</p>
<p align="center">
  <a href="https://github.com/txp666/FluentHMI-Studio/releases/latest"><img src="https://img.shields.io/github/v/release/txp666/FluentHMI-Studio?label=release" alt="GitHub 发行版本"></a>
  <a href="https://github.com/txp666/FluentHMI-Studio/actions/workflows/ci.yml"><img src="https://github.com/txp666/FluentHMI-Studio/actions/workflows/ci.yml/badge.svg?branch=main" alt="main 分支 CI 状态"></a>
  <a href="docs/build.zh.md#安装"><img src="https://img.shields.io/static/v1?label=platforms&amp;message=Windows%20x64%20%7C%20macOS%20universal%20%7C%20Linux%20x64%2Farm64&amp;color=496577" alt="Windows x64 | macOS 通用版 | Linux x64/arm64"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-blue" alt="GPL-3.0 许可"></a>
</p>
<p align="center">
  <a href="README.md">English</a> ·
  <a href="docs/guide.zh.md">使用手册</a> ·
  <a href="examples/tutorials/README.md">示例与实训</a> ·
  <a href="docs/release-notes/v0.10.5.md#本版更新">v0.10.5 更新说明</a> ·
  <a href="https://hmi.modusignal.cn/">官网</a> ·
  <a href="https://github.com/txp666/FluentHMI-Studio/releases">下载</a>
</p>
<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/designer-zh-dark.jpg">
    <img src="docs/images/designer-zh-light.jpg" alt="界面设计中的电池管理与冷却试验台。画布已选中荷电状态仪表，右侧属性栏显示数据绑定。">
  </picture>
</p>

## 核心工作流：从画布设计到独立交付

### 可视化组态与多协议接入

在画布上放置连接卡片，为显示控件绑定读数，为操作控件指定下发目标。上图的 CAN0 采集电池包总电压、总电流和荷电状态，CAN1 采集单体电压。冷却回路通过 Modbus RTU 从站提供进出口温度，并接收泵的控制命令。每个控件可以单独指定连接和子通道。[从空工程搭建收发链路](docs/guide.zh.md#从空工程搭建一条收发链路) · [连接与收发方向](docs/guide.zh.md#配置连接与收发方向)

### 工程数据与自动化工作台

打开「工程数据」，左侧按业务分类或通信拓扑浏览，中间搜索点表，右侧编辑选中的点。试验台用单体最高电压减去最低电压，得到单体压差。在「表达式试算」输入 `3674` 和 `3633` mV，结果为 `41` mV。沿下游引用可定位到使用该结果的显示控件和报警。工作台可以移到第二块屏幕，与画布共用保存、撤销和重做。[工程数据与报警](docs/guide.zh.md#工程数据与报警)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/workspace-zh-dark.jpg">
  <img src="docs/images/workspace-zh-light.jpg" alt="四个业务分类、十个工程数据点。右栏显示单体压差的两个试算输入、41 mV 的结果及上下游引用。">
</picture>

### 实时联调、报文透视与独立应用导出

在「预览运行」启动工程，观察同一张图上的进出口温度曲线，在「工程数据监视」核对采样质量，在「周期任务」查看运行中的 CAN 心跳。读数未刷新时，可在接收卡查看原始字节，选中一帧核对长度和校验。CAN 监视器可将总线帧和重组后的完整报文一起记录为 CSV。[核对报文与排错](docs/guide.zh.md#核对报文与排错)

「导出应用」将同一运行器、工程、引用资源和外观设置一起打包，可交付给同平台的目标机。[导出独立应用](docs/build.zh.md#导出独立应用)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/preview-zh-dark.jpg">
  <img src="docs/images/preview-zh-light.jpg" alt="运行中的试验台。两路虚拟 CAN 已连接，冷却回路显示 Modbus 读数、两条温度曲线、泵控制反馈及报警记录。">
</picture>

## 协议与核心能力矩阵

| 类别 | 支持的配置与操作 | 参考 |
| --- | --- | --- |
| 串口与网络 | 串口、支持 IPv4/IPv6 端点的多设备 TCP 客户端、TCP 服务端、UDP 节点，以及 MQTT 主题发布与订阅。 | [连接配置](docs/guide.zh.md#配置连接与收发方向) · [一张 TCP 卡连接多台设备](docs/guide.zh.md#一张-tcp-卡连接多台设备) |
| CAN 与诊断 | 经典 CAN 与 CAN FD，按平台支持 PCAN、ZLG、SocketCAN。一张卡可配置 `CAN0`–`CAN7`，进程内共享虚拟总线可选 `vcan0`–`vcan3`。支持 DBC 解码、信号位图编辑、SAE J1939 与 GB/T 27930 多帧传输，以及基于 ISO-TP 的 UDS 诊断。 | [多通道](docs/uidp/can.md#can-multichannel) · [位图实训](docs/tutorials/can-bit-map.zh.md#在-can-配置卡上查看信号) · [多帧传输](docs/uidp/can.md#can-multiframe) |
| Modbus 与西门子 PLC | Modbus RTU/TCP 主站轮询与从站模拟，支持线圈和寄存器表。可按四种字节序与字序组合读写 16、32、64 位数值。可挂载点表（`modbusMapFile`），设置双向换算（`mbScale`、`mbOffset`）、读写权限（`mbAccess`）和单寄存器 FC16 写入（`mbWriteFunc`）。经典西门子 S7comm 支持按 PLC 地址读写。 | [Modbus 设备点表](docs/uidp/modbus-map.md) · [混合寄存器实训](docs/tutorials/17-frame-io.zh.md#176-modbus-混合寄存器) · [S7 联调](docs/tutorials/13-s7-plc.zh.md) |
| 帧格式与控制 | 接收和发送共用 HEX、ASCII 文本、JSON 帧模板。按钮可按住点动，开关可自锁。命令支持等待回复、按条件判定成功或失败，以及周期下发。 | [共用帧格式模板](docs/guide.zh.md#共用帧格式模板) · [发送、确认与周期任务](docs/guide.zh.md#发送确认与周期任务) |
| 工程数据与逻辑 | 三栏工作台支持双屏独立窗口、业务分类与通信拓扑、批量路由迁移、从 DBC 批量建点和报警。联动规则有七种触发时机，覆盖工程启停、页签进出、条件成立或恢复，以及定时循环。 | [工作台与批量操作](docs/guide.zh.md#工程数据与报警) · [规则触发时机](docs/uidp/alarms.md#触发时机与执行动作) |
| 控件与外观 | 35 种以上 Fluent 与工业控件、分页容器、跨控件共享的枚举文字和指示颜色、随读数变化的区间颜色，以及浅色和深色主题。 | [分页与控件外观](docs/guide.zh.md#分页导航与控件外观) · [控件属性参考](docs/uidp-widgets.md) |

## 快速开始

选择 Windows x64 ZIP、macOS 通用版应用或 Linux x64/arm64 DEB 安装包。下列实训均随包提供，位于 `examples/tutorials`。在 Studio 打开任一工程，进入「预览运行」并点「运行预览」即可在本机练习，无需外设。[安装与示例位置](docs/build.zh.md#安装)

| 实训 | 操作 | 可核对的结果 |
| --- | --- | --- |
| [17 · TCP 回环与帧模板](examples/tutorials/17-数据收发与帧模板.uidp) | 先连接右侧模拟设备，再连接左侧上位机。用「发送转速」下发 `1500`，再点「回送设备反馈」，两次均确认发送。 | 两端均显示 `1500 rpm`，曲线增加一个采样点。[分步实训](docs/tutorials/17-frame-io.zh.md#17-入门共用一份帧模板) |
| [18 · 虚拟 CAN 多帧与 UDS](examples/tutorials/18-CAN多帧传输与UDS诊断.uidp) | 在第一页连接虚拟 CAN，发送 BMV 单体电压报文。在诊断页连接后请求 VIN，依次模拟延迟响应和肯定响应。 | 四个数据包重组出单体电压。收到 `0x78` 后，UDS 等待时间延长，最终回复给出 VIN。 |
| [19 · 点动、自锁与联动规则](examples/tutorials/19-点动自锁与联动规则.uidp) | 按住再松开输送电机点动按钮。确认自动排风联锁已投入，再将模拟温度升至 62 °C。 | 松手即停机。温度越过阈值时，排风联锁触发一次。 |

用命令行校验已保存的工程并导出应用。将完整导出包复制到操作系统和架构匹配的目标机。[命令行与部署](docs/build.zh.md#导出独立应用)

```sh
FluentHMIRuntime project.uidp --check
FluentHMIStudio --export out project.uidp
```

## 控件与动态组态一览

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/widgets-zh-dark.jpg">
  <img src="docs/images/widgets-zh-light.jpg" alt="可编辑的控件工程，包含 Fluent 输入控件、指示灯、分页容器、图表、通信卡片和报警。">
</picture>

动态工程用样例报文驱动泵、储罐、传送带、电池和数字时序图。打开工程即可查看每个控件的绑定。[中文控件一览](docs/images/widgets.uidp) · [英文控件一览](docs/images/widgets-en.uidp) · [动态控件全景](examples/industrial/动态控件全景.uidp)

![工业控件随回放的样例报文更新状态](docs/images/widgets-dynamic-zh.gif)

## 按任务查文档与实训

在 Studio 侧栏点「使用帮助」或按 **F1**，即可打开随包提供的使用手册。

| 任务 | 文档或实训 |
| --- | --- |
| 搭建界面并绑定第一个设备读数 | [从空工程搭建](docs/guide.zh.md#从空工程搭建一条收发链路) · [绑定设备读数](docs/guide.zh.md#把设备读数显示出来) |
| 解析报文或排查字段缺失 | [同连接多接收模板](docs/tutorials/17-frame-io.zh.md#1710-同连接多接收模板) · [核对报文](docs/guide.zh.md#核对报文与排错) |
| 接入 CAN 适配器或西门子 PLC | [适配器驱动](docs/build.zh.md#can-适配器) · [CAN FD 位图实训](docs/tutorials/can-bit-map.zh.md#看-12-字节的-can-fd-样例) · [S7 模拟器实训](docs/tutorials/13-s7-plc.zh.md) |
| 追查公式、报警或联锁条件 | [工程数据与报警](docs/guide.zh.md#工程数据与报警) · [联动规则](docs/guide.zh.md#联动规则) |
| 部署操作站或自行构建 Studio | [安装与部署](docs/build.zh.md#导出独立应用) · [从源码构建](docs/build.zh.md#从源码构建) · [软件架构](docs/architecture.md) |

## AI 辅助搭建与开放 UIDP 格式

在「设置 → AI 助手」配置并测试 OpenAI 兼容接口或本地 Ollama 模型。回到「界面设计 → AI 助手」，选中控件，提供设备协议、一条样例报文和预期读数。核对变更差异，点「应用到工程」后运行预览验证。一次撤销即可还原本次修改。[内置助手操作步骤](docs/guide.zh.md#用-ai-助手修改工程)

`.uidp` 是可编辑的 UTF-8 JSON 文件。使用外部大模型时，可将下面的格式参考原文地址和样例报文一起提供给模型。生成后先运行 `FluentHMIRuntime project.uidp --check`，再在预览里核对解析值与下发目标。[格式说明与完整示例](docs/uidp-format.md)

```text
https://raw.githubusercontent.com/txp666/FluentHMI-Studio/main/docs/uidp-format.md
```

<a id="与-python-版相比"></a>

## 相关工具与工程兼容

Studio v0.10.5 可以读取 UIDP 1.0 至 1.4。仅使用数据点分类时，工程保存为 UIDP 1.3，可在运行器的「工程数据监视」中按分类筛选。多通道 CAN、联动规则和 Modbus 点表附件（`modbusMapFile`）使用 UIDP 1.4，双向换算（`mbScale`、`mbOffset`）、读写权限（`mbAccess`）及单寄存器 FC16（`mbWriteFunc`）也使用该版本。请用 v0.10.5 或更新版本重新导出独立应用，以便随包提供点表和支持这些绑定的运行器。[格式兼容说明](docs/release-notes/v0.10.5.md#本版更新)

| 工具 | 与 Studio 的关系 |
| --- | --- |
| FluentQtWidgets | 设计器和导出运行器使用的原生 C++/Qt 控件库。[FluentQtWidgets](https://github.com/txp666/FluentQtWidgets) |
| PyQt UI Designer | 两款设计器可交换仅使用双方共有功能的 UIDP 工程。Python 版可导出可编辑的 Python 源码或用 Nuitka 打包。使用 Studio 专有功能时，随工程交付 Studio 导出的运行器。[PyQt UI Designer](https://github.com/txp666/PyQt-UI-Designer) |
| modusignal 自定义设备 | 可在浏览器中运行受支持的工程。串口设备通过 Web Serial 接入，网络连接使用 WebSocket 端点。[modusignal 自定义设备](https://modusignal.cn/#custom) |
| FluentPLC Simulator | 提供经典 S7 服务端，用于本机 PLC 读写测试。[FluentPLC Simulator](https://github.com/txp666/FluentPLC-Simulator) |

## 开源许可

FluentHMI Studio 采用 GPL-3.0 许可。Studio 和导出运行器动态链接的 Snap7 1.4.3 采用 LGPL-3.0-or-later 许可。[Studio 许可](LICENSE) · [Snap7 许可、源码与补丁说明](third_party/SNAP7-NOTICE.md)
