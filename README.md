<p align="center"><img src="resources/logo.png" width="108" alt="FluentHMI Studio logo"></p>
<h1 align="center">FluentHMI Studio</h1>
<p align="center">A native C++/Qt workbench for visual HMI design, multi-protocol industrial commissioning, SQLite data &amp; fault recording, and standalone desktop app delivery.</p>
<p align="center">
  <a href="https://github.com/txp666/FluentHMI-Studio/releases/latest"><img src="https://img.shields.io/github/v/release/txp666/FluentHMI-Studio?label=release" alt="GitHub release"></a>
  <a href="https://github.com/txp666/FluentHMI-Studio/actions/workflows/ci.yml"><img src="https://img.shields.io/github/actions/workflow/status/txp666/FluentHMI-Studio/ci.yml?branch=main&amp;label=CI" alt="CI on main"></a>
  <a href="docs/build.en.md#install"><img src="https://img.shields.io/static/v1?label=platforms&amp;message=Windows%20x64%20%7C%20macOS%20universal%20%7C%20Linux%20x64%2Farm64&amp;color=496577" alt="Windows x64 | macOS universal | Linux x64/arm64"></a>
  <img src="https://img.shields.io/static/v1?label=Qt&amp;message=6.12.1&amp;color=41cd52" alt="Qt 6.12.1">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-blue" alt="GPL-3.0 license"></a>
</p>
<p align="center">
  <a href="README_zh.md">简体中文</a> ·
  <a href="docs/guide.en.md">User guide</a> ·
  <a href="examples/tutorials/README.md">Examples &amp; Tutorials</a> ·
  <a href="docs/release-notes/v0.14.0.md#english">v0.14.0 Release notes</a> ·
  <a href="https://hmi.modusignal.cn/">Website</a> ·
  <a href="https://github.com/txp666/FluentHMI-Studio/releases">Downloads</a>
</p>
<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/designer-en-dark.jpg">
    <img src="docs/images/designer-en-light.jpg" alt="Design view of a battery and cooling test bench. The charge gauge is selected and its data binding is open in Properties.">
  </picture>
</p>

## Key Highlights

| Pillar | What FluentHMI Studio v0.14.0 Delivers |
| --- | --- |
| **Native Multi-Protocol Engine** | Built-in **Serial**, multi-endpoint **TCP/UDP**, **MQTT**, **Modbus RTU/TCP** (master/slave + `.mbmap.json`), **CAN / CAN FD** (PCAN, ZLG, SocketCAN, Virtual CAN, DBC, J1939, GB/T 27930, ISO-TP/UDS), **Siemens S7comm**, and native **OPC UA** (`open62541` + `Mbed TLS`, `Basic256Sha256` PKI, online address-space browser). |
| **Engineering Data, Recipes & Simulation** | Dual-screen 3-pane **Project Data** workspace, derived expressions, debounced/hysteresis alarms, 7-trigger automation rules, **Parameter Recipe Manager** (Live vs. Target diff, fail-stop protection, automatic readback verification), and a **Built-in Point Simulator** with default hardware write isolation. |
| **SQLite Recording, Fault Capture & Diagnostics** | Built-in single-file **SQLite WAL** history engine + auto-rotating **CSV** Data Recorder (keeps recording even while charts/tables are paused), pre/post-trigger **Fault Recorder** (`0.0s` synchronized replay of waveforms, packets/CAN frames, alarms, and operations), and **Communication Diagnostics** (per-block/node RTT & UI main-thread jitter). |
| **110+ Widgets & Standalone Delivery** | **114 built-in widgets** (36 Fluent/layout/chart/comm controls + 78 self-documenting industrial & electronics widgets with visual `stateMap` protocol mapping, wall-clock `RealtimeChart`, searchable/sortable `DataTable`), one-click native **Export App** (`FluentHMIRuntime`, zero Python or external DB runtime), and AI-friendly UTF-8 JSON `.uidp` files. |

## Engineering Workflow

### 1. Visual Canvas & Multi-Protocol Access

Place connection cards on the canvas, bind displays to readings, and assign command targets for each control—or import points in bulk directly from **OPC UA online address-space browsing**, **CAN DBC files**, or **Modbus `.mbmap.json` point tables**. On the test bench above, `CAN0` carries pack voltage, current, and state of charge, `CAN1` carries cell voltages, and a Modbus RTU slave handles coolant loops while every control keeps its own route. [Canvas walkthrough](docs/guide.en.md#build-a-round-trip-from-a-blank-project) · [Connections and routing](docs/guide.en.md#connections-and-routing)

### 2. Scalable Project Data, Alarms & Recipes

Open **Project data** to browse points by business group or communication topology, search large point tables, and edit properties without stalling the UI. Define derived expressions with live trial inputs (such as computing `41` mV cell spread from `3674` and `3633` mV), trace upstream and downstream references, configure debounced alarms with recovery hysteresis, and manage multi-parameter device recipes. The workspace detaches onto a second monitor and shares Save, Undo, and Redo with the canvas. [Project data and alarms](docs/guide.en.md#project-data-and-alarms)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/workspace-en-dark.jpg">
  <img src="docs/images/workspace-en-light.jpg" alt="Four groups and ten project points. Cell spread is selected, with two trial inputs, the 41 mV result, and its upstream and downstream references.">
</picture>

### 3. Live Commissioning, Recording, Diagnostics & Standalone Export

Run the project in **Preview**—either against live devices or hardware-free with the **Built-in Point Simulator** (hardware writes isolated by default). Plot trends on sample, relative, or wall-clock time axes, inspect sample quality and wire bytes, diagnose polling RTT and UI jitter in **Comm Diagnostics**, capture continuous sessions to **SQLite + rotating CSV**, and arm the **Fault Recorder** to preserve pre- and post-fault waveforms, packets, alarms, and operations around any anomaly.

When commissioning is complete, **Export app** packages the native `FluentHMIRuntime` together with the project, assets, SQLite history engine, native OPC UA stack, and theme preferences into a self-contained folder for the target OS. [Inspect traffic](docs/guide.en.md#inspect-traffic-and-troubleshoot) · [Exported apps](docs/build.en.md#exported-apps)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/preview-en-dark.jpg">
  <img src="docs/images/preview-en-light.jpg" alt="Running bench with two virtual CAN channels, Modbus coolant readings, two temperature traces, pump feedback, and alarm records.">
</picture>

<details>
<summary>Explore v0.11–v0.14 commissioning &amp; OPC UA panels (OPC UA Browser, Fault Playback, Recipes, SQLite History, Comm Diagnostics)</summary>

![OPC UA Runtime Overview: OpcUaConfigCard, live engineering points, and wall-clock trend](docs/images/v0.14.0/opcua-runtime-overview.png)

![OPC UA Online Address-Space Browser and one-click batch point importer](docs/images/v0.14.0/opcua-node-browser.png)

![Fault Recorder synchronized playback around the 0.0s fault anchor with multi-source event timeline](docs/images/v0.13.0/fault-synchronized-playback.png)

![Parameter Recipe Manager with Live vs. Target diff, fail-stop protection, and readback verification](docs/images/v0.13.0/parameter-recipe-manager.png)

![SQLite WAL Historical Query and Multi-Curve Trend Playback](docs/images/v0.12.0/history-trend-playback.png)

![Communication Diagnostics panel: connection RTT, polling block breakdown, and UI thread jitter](docs/images/v0.11.0/comm-diagnostics.png)

</details>

## Protocols and Capabilities

| Area | What you can configure | Reference |
| --- | --- | --- |
| **Serial, TCP/UDP & MQTT** | Serial ports, multi-device TCP clients with IPv4/IPv6 endpoints, TCP servers, UDP peers, and MQTT publish/subscribe topics. | [Connections](docs/guide.en.md#connections-and-routing) · [Multi-device TCP](docs/guide.en.md#connect-multiple-devices-with-one-tcp-card) |
| **CAN / CAN FD & Diagnostics** | Classic CAN and CAN FD with PCAN, ZLG, or SocketCAN on supported platforms. Route up to eight channels (`CAN0`–`CAN7`) or join shared in-process Virtual CAN buses (`vcan0`–`vcan3`). Decode DBC signals, edit bit maps, inspect SAE J1939 and GB/T 27930 multi-frame traffic, and run UDS diagnostics over ISO-TP. | [Channels](docs/uidp/can.md#can-multichannel) · [Bit-map lab](docs/tutorials/can-bit-map.en.md#inspect-the-signal-layout) · [Multi-frame transport](docs/uidp/can.md#can-multiframe) |
| **Modbus, Siemens S7 & Native OPC UA** | **Modbus RTU/TCP**: parameter-gated polling & dynamic periods, local slave simulation, 16/32/64-bit byte/word orders, `.mbmap.json` point tables, bidirectional scaling, access control, and FC16 single-register writes. **Siemens S7**: classic S7comm absolute address read/write. **Native OPC UA**: statically built-in `open62541` + `Mbed TLS`, `None` & `Basic256Sha256` (`Sign`/`SignAndEncrypt`) PKI certificate trust, `Anonymous`/`Username` auth, online address-space browser & batch import, per-session Subscriptions + `Auto` write discovery. | [Modbus point tables (ZH)](docs/uidp/modbus-map.md) · [S7 guide](docs/s7.md) · [S7 demo](examples/s7-demo.uidp) · [OPC UA demo](examples/opcua-demo.uidp) |
| **Frames, Commands & Replies** | Share HEX, ASCII, and JSON frame templates across receive and send paths. Set numeric input limits and apply value expressions before HEX encoding. Configure momentary jog or latching controls, verify replies against success/failure criteria, or schedule periodic sends. | [Frame templates](docs/guide.en.md#shared-frame-templates) · [Commands and reply handling](docs/guide.en.md#commands-confirmation-and-periodic-tasks) |
| **Project Data, Alarms & Automation** | Three-pane dual-screen workspace, business groups and communication topology, batch route migration, DBC/OPC UA/Modbus bulk import, debounced alarms with recovery hysteresis (`raiseDelayMs`, `clearDelayMs`, `clearCondition`), and 7 rule triggers covering startup, shutdown, page transitions, rising/falling conditions, and timers. | [Project data and alarms](docs/guide.en.md#project-data-and-alarms) · [Alarm debounce & hysteresis](docs/uidp/alarms.md#报警防抖与回差) · [Rule triggers](docs/uidp/alarms.md#触发时机与执行动作) |
| **Recording, Fault Playback, Recipes & Diagnostics** | Built-in **SQLite WAL** + auto-rotating CSV **Data Recorder** (Periodic / On Change / Condition triggers; runs even when UI is paused) with historical trend playback; pre/post-trigger **Fault Recorder** synchronizing waveforms, packets/CAN frames, alarms, and operations; **Parameter Recipe Manager** (diff, fail-stop, readback verify); **Comm Diagnostics** (per-block/node RTT & UI jitter); **Built-in Point Simulator** with write isolation. | [v0.14.0 Release notes](docs/release-notes/v0.14.0.md#english) |
| **110+ Widgets, Charts & Appearance** | **114 built-in widgets** (36 Fluent/layout/chart/comm controls + 78 industrial & electronics widgets with visual `stateMap` protocol mapping and multi-point `DcPowerSupply` / `BmsCellMatrix`), `RealtimeChart` sample/relative/wall-clock X-axis, `DataTable` search/numeric sort/frozen first column/TSV copy, bit-width-padded HEX/BIN formatting, shared enums, range colors, and light/dark themes. | [Pages and appearance](docs/guide.en.md#pages-and-widget-appearance) · [Widget reference](docs/uidp-widgets.md) |

## Quick Start

Install the Windows x64 ZIP, macOS universal app, or Linux x64/arm64 DEB. The package includes **40+ ready-to-run projects** under `examples/` and `examples/tutorials/`—all driven by Engineering Data Points so you can test them immediately with either the bundled loopbacks or the **Built-in Point Simulator** without external hardware. [Installation and example locations](docs/build.en.md#install)

| Lab | Try it | Expected result |
| --- | --- | --- |
| [17 · TCP loopback and frame templates](examples/tutorials/17-数据收发与帧模板.uidp) | Connect the simulated device on the right, then the HMI on the left. Send `1500` with **发送转速** and return it with **回送设备反馈**. Confirm each send. | Both displays read `1500 rpm`, and the chart gains a sample. [Walkthrough](docs/tutorials/17-frame-io.en.md#17-share-one-frame-template) |
| [18 · Virtual CAN and UDS](examples/tutorials/18-CAN多帧传输与UDS诊断.uidp) | Connect Virtual CAN on the first tab and send the BMV cell-voltage message. On the diagnostic tab, connect, request the VIN, then send the simulated pending and positive replies. | Four transport packets reconstruct the cell voltages. The `0x78` reply extends the UDS wait, and the final reply supplies the VIN. |
| [19 · Jog, latch, and automation](examples/tutorials/19-点动自锁与联动规则.uidp) | Hold and release the conveyor jog button. With automatic exhaust enabled, raise the simulated temperature to 62 °C. | The motor stops on release. The temperature crossing trips the exhaust rule once. |
| [OPC UA Motor Station Demo](examples/opcua-demo.uidp) | Open the demo in Studio, connect `OpcUaConfigCard` to any local OPC UA server (or use the built-in Point Simulator in Preview), and try **Browse OPC UA Nodes** in Data Points. | Live subscribed values drive the gauges, wall-clock trend, and controls; writable nodes support recipes and button writes. |

Validate a saved project and export a standalone desktop app from the command line. Copy the exported folder to any machine matching the OS and architecture. [CLI and deployment](docs/build.en.md#exported-apps)

```sh
FluentHMIRuntime project.uidp --check
FluentHMIStudio --export out project.uidp
```

## Widget Gallery

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/widgets-en-dark.jpg">
  <img src="docs/images/widgets-en-light.jpg" alt="Fluent inputs, indicators, page containers, charts, connection cards, and alarms in the editable widget gallery.">
</picture>

The animated project drives pumps, tanks, a conveyor, a battery, and digital timing traces from a sample stream. Open either gallery to inspect the bindings and `stateMap` protocol mappings. [English widget project](docs/images/widgets-en.uidp) · [Chinese widget project](docs/images/widgets.uidp) · [Dynamic industrial project](examples/industrial/动态控件全景.uidp)

![Industrial widgets responding to a recorded sample stream](docs/images/widgets-dynamic-en.gif)

## Learn by Task

Press **F1** or choose **Help** in Studio’s sidebar to open the bundled offline guide.

| Task | Guide or lab |
| --- | --- |
| Build a screen and bind the first device reading | [Blank-project walkthrough](docs/guide.en.md#build-a-round-trip-from-a-blank-project) · [Bind a reading](docs/guide.en.md#bind-a-device-reading) |
| Decode a packet or trace a missing field | [Mixed receive templates](docs/tutorials/17-frame-io.en.md#1710-mixed-receive-templates) · [Inspect traffic](docs/guide.en.md#inspect-traffic-and-troubleshoot) |
| Bring up CAN / CAN FD, Siemens S7, or OPC UA | [CAN adapters](docs/build.en.md#can-adapters) · [CAN FD bit-map lab](docs/tutorials/can-bit-map.en.md#inspect-a-12-byte-can-fd-sample) · [S7 simulator lab](docs/tutorials/13-s7-plc.en.md) · [OPC UA demo](examples/opcua-demo.uidp) |
| Configure expressions, debounced alarms, or interlocks | [Project data and alarms](docs/guide.en.md#project-data-and-alarms) · [Alarm debounce & hysteresis](docs/uidp/alarms.md#报警防抖与回差) · [Automation rules](docs/guide.en.md#automation-rules) |
| Deploy an operator station or build Studio from source | [Deployment](docs/build.en.md#exported-apps) · [Build from source](docs/build.en.md#build-from-source) · [Architecture](docs/architecture.md) |

## Build a UIDP Project with AI

In **Settings → AI Assistant**, test an OpenAI-compatible endpoint or a local Ollama model. In **Design → AI Assistant**, select a widget and provide the device protocol, a sample frame, and the expected reading. Review the proposed diff, choose **Apply to project**, and test it in Preview. **Undo** reverses the applied change. [Assistant guide](docs/guide.en.md#edit-a-project-with-the-ai-assistant)

A `.uidp` project is editable UTF-8 JSON. Give an external LLM the raw format reference below together with a sample frame. Run `FluentHMIRuntime project.uidp --check` on its output, then verify the decoded value and command target in Preview. [Format and working example](docs/uidp-format.md)

```text
https://raw.githubusercontent.com/txp666/FluentHMI-Studio/main/docs/uidp-format.md
```

<a id="compared-with-the-python-version"></a>

## Related Tools and Project Compatibility

Studio **v0.14.0** maintains full **UIDP 1.0 through 1.5** compatibility with no schema bump—existing projects keep the minimum format version their features require. Re-export standalone apps with v0.14.0 to bundle the updated `FluentHMIRuntime` with native OPC UA (`open62541` + `Mbed TLS`), Fault Recorder & synchronized playback, Parameter Recipe Manager, built-in SQLite WAL Data Recorder & history playback, `RealtimeChart` wall-clock time axis, Comm Diagnostics, alarm debounce/hysteresis, and upgraded `DataTable` operations. [Full v0.14.0 cumulative release notes (v0.11–v0.14)](docs/release-notes/v0.14.0.md#english)

| Tool | Relationship to Studio |
| --- | --- |
| FluentQtWidgets | The native C++/Qt 6 widget library (`v0.3.3`) used by the designer and exported runtime. [FluentQtWidgets](https://github.com/txp666/FluentQtWidgets) |
| PyQt UI Designer | Exchanges UIDP projects that use the features both designers support. The Python designer exports editable Python or packages it with Nuitka. For Studio-specific features, ship the runtime from Studio’s export. [PyQt UI Designer](https://github.com/txp666/PyQt-UI-Designer) |
| modusignal Custom Device | Runs supported projects in a browser using Web Serial for serial devices and WebSocket endpoints for network connections. [Custom Device](https://modusignal.cn/#custom) |
| FluentPLC Simulator | Provides a classic S7 server for local PLC read/write tests. [FluentPLC Simulator](https://github.com/txp666/FluentPLC-Simulator) |

## License

FluentHMI Studio is licensed under **GPL-3.0**. Studio and exported runtimes bundle third-party industrial protocol libraries from unmodified upstream Git submodules:

- **FluentHMI Studio**: GPL-3.0 — [LICENSE](LICENSE)
- **Snap7 1.4.3** (dynamically linked): LGPL-3.0-or-later — [Snap7 notices, source, and patches](third_party/SNAP7-NOTICE.md)
- **open62541 v1.4.9** (statically linked): MPL-2.0 — [open62541 notices, source, and build-time patch](third_party/OPEN62541-NOTICE.md)
- **Mbed TLS 3.6.5 LTS** (statically linked): Apache-2.0 — [Mbed TLS notices and source](third_party/MBEDTLS-NOTICE.md)
