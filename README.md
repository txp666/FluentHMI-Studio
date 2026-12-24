<p align="center"><img src="resources/logo.png" width="108" alt="FluentHMI Studio logo"></p>
<h1 align="center">FluentHMI Studio</h1>
<p align="center">A native C++/Qt workbench for designing HMI screens, testing device protocols, and shipping standalone desktop applications.</p>
<p align="center">
  <a href="https://github.com/txp666/FluentHMI-Studio/releases/latest"><img src="https://img.shields.io/github/v/release/txp666/FluentHMI-Studio?label=release" alt="GitHub release"></a>
  <a href="https://github.com/txp666/FluentHMI-Studio/actions/workflows/ci.yml"><img src="https://github.com/txp666/FluentHMI-Studio/actions/workflows/ci.yml/badge.svg?branch=main" alt="CI on main"></a>
  <a href="docs/build.en.md#install"><img src="https://img.shields.io/static/v1?label=platforms&amp;message=Windows%20x64%20%7C%20macOS%20universal%20%7C%20Linux%20x64%2Farm64&amp;color=496577" alt="Windows x64 | macOS universal | Linux x64/arm64"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-blue" alt="GPL-3.0 license"></a>
</p>
<p align="center">
  <a href="README_zh.md">简体中文</a> ·
  <a href="docs/guide.en.md">User guide</a> ·
  <a href="examples/tutorials/README.md">Examples &amp; Tutorials</a> ·
  <a href="docs/release-notes/v0.10.8.md#english">v0.10.8 Release notes</a> ·
  <a href="https://hmi.modusignal.cn/">Website</a> ·
  <a href="https://github.com/txp666/FluentHMI-Studio/releases">Downloads</a>
</p>
<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/designer-en-dark.jpg">
    <img src="docs/images/designer-en-light.jpg" alt="Design view of a battery and cooling test bench. The charge gauge is selected and its data binding is open in Properties.">
  </picture>
</p>

## How It Works

### Visual Canvas & Multi-Protocol Access

Place a connection card on the canvas, then bind a display to a reading and choose a command target for each control. On the bench above, CAN0 carries pack voltage, current, and state of charge. CAN1 carries cell voltages. A Modbus RTU slave supplies coolant temperatures and accepts pump commands. Each control keeps its own route. [Canvas walkthrough](docs/guide.en.md#build-a-round-trip-from-a-blank-project) · [Connections and routing](docs/guide.en.md#connections-and-routing)

### Scalable Project Data & Logic Workspace

Open **Project data** to browse points by business group or connection, search the point table, and edit the selected point. The bench computes cell voltage spread from the highest and lowest cell readings. Enter `3674` and `3633` mV in the expression trial to get `41` mV, then follow the references to the display and alarm that use the result. The workspace can open on a second screen and shares Save, Undo, and Redo with the canvas. [Project data and alarms](docs/guide.en.md#project-data-and-alarms)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/workspace-en-dark.jpg">
  <img src="docs/images/workspace-en-light.jpg" alt="Four groups and ten project points. Cell spread is selected, with two trial inputs, the 41 mV result, and its upstream and downstream references.">
</picture>

### Live Preview, Packet Diagnostics & Standalone Export

Run the project in **Preview**. Watch inlet and outlet temperatures on the same chart, check sample quality in **Project data monitor**, and inspect the running CAN heartbeat under **Periodic tasks**. To trace a missing reading, enable **Wire bytes** on a receive card and inspect the selected frame. The CAN monitor can record both raw frames and reassembled messages to CSV. [Inspect traffic](docs/guide.en.md#inspect-traffic-and-troubleshoot)

**Export app** packages the same runtime with the project, referenced assets, and appearance settings for the target platform. [Exported apps](docs/build.en.md#exported-apps)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/preview-en-dark.jpg">
  <img src="docs/images/preview-en-light.jpg" alt="Running bench with two virtual CAN channels, Modbus coolant readings, two temperature traces, pump feedback, and alarm records.">
</picture>

## Protocols and Capabilities

| Area | What you can configure | Reference |
| --- | --- | --- |
| Serial and network | Serial ports, multi-device TCP clients with IPv4 or IPv6 endpoints, TCP servers, UDP peers, and MQTT publish/subscribe topics. | [Connections](docs/guide.en.md#connections-and-routing) · [Multi-device TCP](docs/guide.en.md#connect-multiple-devices-with-one-tcp-card) |
| CAN and diagnostics | Classic CAN and CAN FD with PCAN, ZLG, or SocketCAN on supported platforms. Route up to eight channels (`CAN0`–`CAN7`) or join shared in-process Virtual CAN buses (`vcan0`–`vcan3`). Decode DBC signals, edit bit maps, inspect SAE J1939 and GB/T 27930 multi-frame traffic, and run UDS diagnostics over ISO-TP. | [Channels](docs/uidp/can.md#can-multichannel) · [Bit-map lab](docs/tutorials/can-bit-map.en.md#inspect-the-signal-layout) · [Multi-frame transport](docs/uidp/can.md#can-multiframe) |
| Modbus and Siemens PLCs | Start and stop polling selected Modbus RTU/TCP bindings and change their period from the HMI. Simulate coils and registers on a slave. Map 16-, 32-, and 64-bit values with four byte/word orders. Attach a point table (`modbusMapFile`), scale reads and writes (`mbScale`, `mbOffset`), set access (`mbAccess`), and select FC16 for a single register (`mbWriteFunc`). Read and write classic Siemens S7comm addresses. | [Modbus point tables (Chinese)](docs/uidp/modbus-map.md) · [Register lab](docs/tutorials/17-frame-io.en.md#176-mixed-modbus-registers) · [S7 connections](docs/s7.md) |
| Frames and commands | Share HEX, ASCII, and JSON frame templates between reception and transmission. Set numeric input limits and apply a value expression before encoding a HEX field. Configure momentary jog or latching controls, verify a reply against success/failure conditions, or schedule periodic sends. | [Frame templates](docs/guide.en.md#shared-frame-templates) · [Commands and reply handling](docs/guide.en.md#commands-confirmation-and-periodic-tasks) |
| Project data and logic | Three-pane workspace with a floating window for dual-screen editing. Browse groups or topology, migrate routes in batches, import DBC signals in bulk, and set alarms. Seven rule triggers cover startup, shutdown, page entry and exit, rising and falling conditions, and periodic execution. | [Workspace and batch operations](docs/guide.en.md#project-data-and-alarms) · [Rule triggers](docs/uidp/alarms.md#触发时机与执行动作) |
| Widgets and appearance | 35+ Fluent and industrial widgets, multi-page containers, shared enum labels and indicator colors, range colors for numeric readings, and light/dark themes. | [Pages and appearance](docs/guide.en.md#pages-and-widget-appearance) · [Widget reference](docs/uidp-widgets.md) |

## Quick Start

Install the Windows x64 ZIP, macOS universal app, or Linux x64/arm64 DEB. The package includes the example projects under `examples/tutorials`. Open one in Studio, then choose **Preview → Run preview**. These three labs run without hardware. [Installation and example locations](docs/build.en.md#install)

| Lab | Try it | Expected result |
| --- | --- | --- |
| [17 · TCP loopback and frame templates](examples/tutorials/17-数据收发与帧模板.uidp) | Connect the simulated device on the right, then the HMI on the left. Send `1500` with **发送转速** and return it with **回送设备反馈**. Confirm each send. | Both displays read `1500 rpm`, and the chart gains a sample. [Walkthrough](docs/tutorials/17-frame-io.en.md#17-share-one-frame-template) |
| [18 · Virtual CAN and UDS](examples/tutorials/18-CAN多帧传输与UDS诊断.uidp) | Connect Virtual CAN on the first tab and send the BMV cell-voltage message. On the diagnostic tab, connect, request the VIN, then send the simulated pending and positive replies. | Four transport packets reconstruct the cell voltages. The `0x78` reply extends the UDS wait, and the final reply supplies the VIN. |
| [19 · Jog, latch, and automation](examples/tutorials/19-点动自锁与联动规则.uidp) | Hold and release the conveyor jog button. With automatic exhaust enabled, raise the simulated temperature to 62 °C. | The motor stops on release. The temperature crossing trips the exhaust rule once. |

Validate a saved project and export it from the command line. Copy the complete export to a machine with the matching OS and architecture. [CLI and deployment](docs/build.en.md#exported-apps)

```sh
FluentHMIRuntime project.uidp --check
FluentHMIStudio --export out project.uidp
```

## Widget Gallery

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/widgets-en-dark.jpg">
  <img src="docs/images/widgets-en-light.jpg" alt="Fluent inputs, indicators, page containers, charts, connection cards, and alarms in the editable widget gallery.">
</picture>

The animated project drives pumps, tanks, a conveyor, a battery, and digital timing traces from a sample stream. Open either gallery to inspect the bindings. [English widget project](docs/images/widgets-en.uidp) · [Chinese widget project](docs/images/widgets.uidp) · [Dynamic industrial project](examples/industrial/动态控件全景.uidp)

![Industrial widgets responding to a recorded sample stream](docs/images/widgets-dynamic-en.gif)

## Learn by Task

Press **F1** or choose **Help** in Studio’s sidebar to open the bundled guide.

| Task | Guide or lab |
| --- | --- |
| Build a screen and bind the first device reading | [Blank-project walkthrough](docs/guide.en.md#build-a-round-trip-from-a-blank-project) · [Bind a reading](docs/guide.en.md#bind-a-device-reading) |
| Decode a packet or find a missing field | [Mixed receive templates](docs/tutorials/17-frame-io.en.md#1710-mixed-receive-templates) · [Inspect traffic](docs/guide.en.md#inspect-traffic-and-troubleshoot) |
| Bring up a CAN adapter or a Siemens PLC | [Adapter drivers](docs/build.en.md#can-adapters) · [CAN FD bit-map lab](docs/tutorials/can-bit-map.en.md#inspect-a-12-byte-can-fd-sample) · [S7 simulator lab](docs/tutorials/13-s7-plc.en.md) |
| Trace a formula, an alarm, or an interlock | [Project data and alarms](docs/guide.en.md#project-data-and-alarms) · [Automation rules](docs/guide.en.md#automation-rules) |
| Deploy an operator station or build Studio | [Deployment](docs/build.en.md#exported-apps) · [Build from source](docs/build.en.md#build-from-source) · [Architecture](docs/architecture.md) |

## Build a UIDP Project with AI

In **Settings → AI Assistant**, test an OpenAI-compatible endpoint or a local Ollama model. In **Design → AI Assistant**, select a widget and provide the device protocol, a sample frame, and the expected reading. Review the proposed diff, choose **Apply to project**, and test it in Preview. **Undo** reverses the applied change. [Assistant guide](docs/guide.en.md#edit-a-project-with-the-ai-assistant)

A `.uidp` project is editable UTF-8 JSON. Give an external LLM the raw format reference below together with the sample frame. Run `FluentHMIRuntime project.uidp --check` on its output, then verify the decoded value and command target in Preview. [Format and working example](docs/uidp-format.md)

```text
https://raw.githubusercontent.com/txp666/FluentHMI-Studio/main/docs/uidp-format.md
```

<a id="compared-with-the-python-version"></a>

## Related Tools and Project Compatibility

Studio v0.10.8 reads UIDP 1.0 through 1.5. Numeric input limits, HEX value expressions, Modbus polling controlled by project parameters, and the new dynamic widget protocol-mapping and multi-point properties use UIDP 1.5. Other projects keep the minimum format version their features require. Re-export standalone apps with v0.10.8 to update the bundled runtime with dynamic widget protocol mapping, bit-width-padded HEX/BIN formatting, and runtime refresh improvements. [Format compatibility and release notes](docs/release-notes/v0.10.8.md#english)

| Tool | Relationship to Studio |
| --- | --- |
| FluentQtWidgets | The native C++/Qt widget library used by the designer and exported runtime. [FluentQtWidgets](https://github.com/txp666/FluentQtWidgets) |
| PyQt UI Designer | Exchanges UIDP projects that use the features both designers support. The Python designer exports editable Python or packages it with Nuitka. For Studio-specific features, ship the runtime from Studio’s export. [PyQt UI Designer](https://github.com/txp666/PyQt-UI-Designer) |
| modusignal Custom Device | Runs supported projects in a browser using Web Serial for serial devices and WebSocket endpoints for network connections. [Custom Device](https://modusignal.cn/#custom) |
| FluentPLC Simulator | Provides a classic S7 server for local PLC read/write tests. [FluentPLC Simulator](https://github.com/txp666/FluentPLC-Simulator) |

## License

FluentHMI Studio is licensed under GPL-3.0. Studio and exported runtimes dynamically link Snap7 1.4.3 under LGPL-3.0-or-later. [Studio license](LICENSE) · [Snap7 notices, source, and patches](third_party/SNAP7-NOTICE.md)
