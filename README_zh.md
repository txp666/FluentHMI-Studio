<p align="center">
  <img src="resources/logo.png" width="110" alt="FluentHMI Studio">
  <h1 align="center">FluentHMI Studio</h1>
  <p align="center">面向硬件工程师的原生 Qt 上位机设计器</p>
  <p align="center"><a href="README.md">English</a> · <a href="docs/guide.zh.md">使用手册</a> · <a href="https://hmi.modusignal.cn/">官网</a> · <a href="https://github.com/txp666/FluentHMI-Studio/releases">下载</a></p>
</p>

把显示控件拖到画布，绑定设备读数，再加一个按钮发送命令。Studio 支持串口、TCP、UDP、MQTT、CAN / CAN FD、Modbus 和经典 S7。可以在本机预览，再把同一套界面和通信配置导出为独立桌面应用。

## 第一次运行

[v0.10.4 更新说明](docs/release-notes/v0.10.4.md)

选择 Windows x64、macOS 通用版或 Linux x64/arm64 安装包。示例工程随包提供。[安装与平台要求](docs/build.zh.md#安装)

1. 打开 [17 数据收发与帧模板](examples/tutorials/17-数据收发与帧模板.uidp)，进入「预览运行」并点「运行预览」。先连接右侧模拟设备，再连接左侧上位机。
2. 左侧转速用 `1500`，点「发送转速」并确认。右侧「设备收到的目标」应显示 `1500 rpm`。
3. 点「回送设备反馈」并确认。左侧应显示 `1500 rpm`，曲线增加一个点。[分步使用手册](docs/guide.zh.md#第一次运行)

![第 17 课完成发送和回读，两张 TCP 卡已连接，左右读数均为 1500 rpm。](docs/images/v0.10.1/17-preview-zh.png)

## 按任务查文档

在 Studio 侧栏点「使用帮助」或按 F1，可直接查入门步骤。[帮助窗口](docs/images/v0.10.1/help-zh.png)

| 任务 | 文档 |
| --- | --- |
| 搭建第一个界面，连接设备 | [从空工程搭建](docs/guide.zh.md#从空工程搭建一条收发链路) · [选择连接](docs/guide.zh.md#配置连接与收发方向) |
| 一张卡连多台 TCP 设备或多路 CAN 通道 | [配置设备与连接管理](docs/guide.zh.md#一张-tcp-卡连接多台设备) · [CAN 多通道](docs/uidp/can.md#can-multichannel) |
| 显示读数、下拉选择发送、等待回复或按状态着色 | [绑定读数](docs/guide.zh.md#把设备读数显示出来) · [控件下发](docs/guide.zh.md#发送确认与周期任务) · [区间颜色和指示灯](docs/guide.zh.md#分页导航与控件外观) |
| 管理数据点、设置报警和联动规则，或排查读数不刷新 | [工程数据与报警](docs/guide.zh.md#工程数据与报警) · [联动规则](docs/guide.zh.md#联动规则) · [核对报文](docs/guide.zh.md#核对报文与排错) |
| 用模拟设备练习或连接实际适配器 | [全部示例](examples/tutorials/README.md) · [帧格式与 Modbus](docs/tutorials/17-frame-io.zh.md) · [S7 实训](docs/tutorials/13-s7-plc.zh.md) · [CAN 信号](docs/tutorials/can-bit-map.zh.md) · [18 多帧与 UDS](examples/tutorials/18-CAN多帧传输与UDS诊断.uidp) · [19 点动与联动规则](examples/tutorials/19-点动自锁与联动规则.uidp) · [适配器驱动](docs/build.zh.md#can-适配器) |
| 导出独立应用或升级 Studio | [安装与部署](docs/build.zh.md) · [发行说明](https://github.com/txp666/FluentHMI-Studio/releases) |
| 编辑工程 JSON 或构建 Studio | [UIDP 工程格式](docs/uidp-format.md) · [控件属性](docs/uidp-widgets.md) · [软件架构](docs/architecture.md) |

## 控件一览

基础控件、通信卡片、图表、报警和容器支持浅色及深色主题。动态工程演示泵、料仓、传送带、电池和数字时序如何随反馈变化。[控件一览工程](docs/images/widgets.uidp) · [动态控件全景](examples/industrial/动态控件全景.uidp)

<picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/widgets-zh-dark.jpg"><img src="docs/images/widgets-zh-light.jpg" alt="Fluent 输入、显示、通信、图表和报警控件一览"></picture>

![工业控件随模拟报文动态变化](docs/images/widgets-dynamic-zh.gif)

## 让 AI 辅助写工程

在「设置 → AI 助手」配置模型并测试连接。回到「界面设计」，打开助手、提供一条样例报文，核对变更后点「应用到工程」。[内置助手的操作步骤](docs/guide.zh.md#用-ai-助手修改工程)

也可以用外部助手生成工程。提供设备协议、样例报文和下面的 UIDP 格式地址。`.uidp` 是可编辑的 UTF-8 JSON 文件。

```text
https://raw.githubusercontent.com/txp666/FluentHMI-Studio/main/docs/uidp-format.md
```

先用 `FluentHMIRuntime monitor.uidp --check` 检查生成的文件，再在 Studio 预览并核对实际收发。[UIDP 工程模板](docs/uidp-format.md) · [命令行检查与导出](docs/build.zh.md#导出独立应用)

<a id="与-python-版相比"></a>

## 相关工具与工程兼容

Studio 基于 FluentQtWidgets，导出时随工程打包原生运行器。PyQt UI Designer 可导出 Python 源码或用 Nuitka 打包。两款工具可交换共同支持的工程。使用 Studio 专有功能时，请将 Studio 导出的运行器随工程一起交付。[FluentQtWidgets](https://github.com/txp666/FluentQtWidgets) · [PyQt UI Designer](https://github.com/txp666/PyQt-UI-Designer)

[modusignal 自定义设备](https://modusignal.cn/#custom) 可在浏览器运行支持的工程，串口走 Web Serial，网络连接使用 WebSocket 端点。[FluentPLC Simulator](https://github.com/txp666/FluentPLC-Simulator) 提供经典 S7 服务端，可用于本机联调。

## 许可

[GPL-3.0](LICENSE)。随包的经典 S7 库参见 [Snap7 许可说明](third_party/SNAP7-NOTICE.md)。
