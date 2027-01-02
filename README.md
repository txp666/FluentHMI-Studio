<p align="center"><img src="resources/logo.png" width="108" alt="FluentHMI Studio logo"></p>
<h1 align="center">FluentHMI Studio</h1>
<p align="center">A native C++/Qt workbench for visual HMI commissioning, 4D vision &amp; SQLite fault forensics, automated step testing, L1/L2 plugin extensibility, and sealed standalone desktop delivery.</p>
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
  <a href="docs/release-notes/v1.0.0.md#english">v1.0.0 Release notes</a> ·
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

| Pillar | What FluentHMI Studio v1.0.0 Delivers |
| --- | --- |
| **Native Multi-Protocol &amp; Sidecar Plugins** | Zero-dependency built-in **Serial**, multi-endpoint **TCP/UDP**, **MQTT**, **Modbus RTU/TCP** (master/slave + `.mbmap.json`), **CAN / CAN FD** (PCAN, ZLG, SocketCAN, Virtual CAN, DBC, J1939, GB/T 27930, ISO-TP/UDS), **Siemens S7comm**, native **OPC UA** (`open62541` + `Mbed TLS`, `Basic256Sha256` PKI, online browser), **Mitsubishi MC (3E Binary TCP)**, zero-VISA **SCPI** (IEEE 488.2 binary blocks), **Beckhoff ADS**, plus **L2 `.fhmiplugin` Sidecar Protocol Plugins** (NDJSON-RPC 2.0, including EtherCAT CoE SDO/IO &amp; custom chambers). |
| **Project Data, Test Sequencer, Recipes &amp; Simulator** | Dual-screen 3-pane **Project Data** workspace, derived expressions, debounced/hysteresis alarms, 7-trigger automation rules + native **`Timer`** (`timerExpired` + `sendCommand`), visual **Test Sequencer** (barcode `SN`, safe cleanup, offline HTML/CSV/JSON QA reports), **Parameter Recipe Manager** (diff, fail-stop, readback verify), and a **Built-in Point Simulator** with default hardware write isolation. |
| **4D Vision Forensics, SQLite History &amp; Dual-Y / X-Y Charts** | **`VisionView`** industrial camera/image streams with ROI overlays &amp; OK/NG badges, **4D Fault Recorder** (`0.0s` synchronized replay of waveforms, packets/CAN frames, alarms/operations, and vision keyframes), single-file **SQLite WAL** + auto-rotating CSV **Data Recorder**, **Dual-Y &amp; X-Y trajectory envelope** `RealtimeChart`, and **Comm Diagnostics** (per-block/node RTT &amp; UI jitter). |
| **120 Built-in Widgets, Template Gallery &amp; `.uidpk` Sealed Delivery** | **120 built-in widgets** (42 Fluent/layout/chart/vision/timer/comm controls + 78 self-documenting industrial &amp; electronics widgets) + **L1 `.fhmipack` SVG Widget Packs**, built-in **Industry Template Gallery** (6 turnkey benches), **Kiosk / 3-tier RBAC** + Ed25519 signed `audit.sqlite` ledger, and **Monocypher `.uidpk` signed &amp; encrypted read-only delivery** with `expectedPublicKey` pinning. |

## Engineering Workflow

### 1. Visual Canvas, Industry Templates &amp; Multi-Protocol Access

Start from a blank canvas or open Studio’s built-in **Industry Template Gallery** (`Ctrl+Shift+N`) with six ready-to-run benches (EV BMS 72h burn-in, e-drive/servo PID commissioning, PLC + vision + barcode EOL, ATE servo EOL, smart multi-protocol lab, and AOI forensics). Place connection cards on the canvas, bind displays to readings, or bulk-import points from **OPC UA online address-space browsing**, **CAN DBC files**, or **Modbus `.mbmap.json` point tables**—and extend hardware coverage anytime with **L1 `.fhmipack` SVG Widget Packs** and **L2 `.fhmiplugin` Sidecar Protocol Plugins**. [Canvas walkthrough](docs/guide.en.md#build-a-round-trip-from-a-blank-project) · [Connections and routing](docs/guide.en.md#connections-and-routing) · [Protocols &amp; plugins](docs/uidp/protocols-and-plugins.md)

### 2. Scalable Project Data, Alarms, Test Sequencer &amp; Recipes

Open **Project data** to browse points by business group or communication topology, search 2,000+ point tables without stalling the UI, test derived expressions inline (`3674 - 3633 = 41 mV`), trace upstream/downstream references, configure debounced alarms with recovery hysteresis, author automated **Test Sequences** with barcode `SN` checks and offline HTML/CSV/JSON reports, and manage multi-parameter device **Recipes**. The workspace detaches onto a second monitor and shares Save, Undo, and Redo with the canvas. [Project data and alarms](docs/guide.en.md#project-data-and-alarms) · [Test Sequencer &amp; ADS](docs/uidp/test-sequencer-and-ads.md)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/workspace-en-dark.jpg">
  <img src="docs/images/workspace-en-light.jpg" alt="Four groups and ten project points. Cell spread is selected, with two trial inputs, the 41 mV result, and its upstream and downstream references.">
</picture>

### 3. Live Commissioning, 4D Fault Forensics &amp; `.uidpk` Sealed Delivery

Run in **Preview** against live hardware or with the **Built-in Point Simulator** (hardware writes isolated by default). Plot **Dual-Y** and **X-Y envelope** trends on sample, relative, or wall-clock axes, inspect RTT and UI jitter in **Comm Diagnostics**, stream continuous sessions to **SQLite WAL + rotating CSV**, and arm the **4D Fault Recorder** to lock pre- and post-fault waveforms, raw packets/CAN frames, alarms, operations, and `VisionView` keyframes around any anomaly.

When ready for production, **Seal &amp; Export Application** packages `FluentHMIRuntime`, assets, SQLite history, protocol stacks, sidecar plugins, Kiosk/RBAC policies, and an Ed25519/XChaCha20-Poly1305 **`.uidpk` sealed read-only runtime package** with `deployment.json` **`expectedPublicKey` pinning** (zero plaintext `.uidp` shipped) and macOS inner-to-outer code-signing hardening. [Inspect traffic](docs/guide.en.md#inspect-traffic-and-troubleshoot) · [Sealed `.uidpk` delivery](docs/uidp/sealed-delivery.md) · [Exported apps](docs/build.en.md#exported-apps)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/preview-en-dark.jpg">
  <img src="docs/images/preview-en-light.jpg" alt="Running bench with two virtual CAN channels, Modbus coolant readings, two temperature traces, pump feedback, and alarm records.">
</picture>

<details>
<summary>Explore v1.0.0 flagship panels (Sealed .uidpk Delivery, Industry Templates, Test Sequencer, 4D Vision Forensics, Plugins &amp; OPC UA)</summary>

![Seal &amp; Export Application dialog and .uidpk cryptographic delivery workflow](docs/images/v0.19.0/sealed-export-and-uidpk.png)

![Built-in Industry Template Gallery with six turnkey industrial benches](docs/images/v0.19.0/industry-template-gallery.png)

![EV BMS / Programmable PSU 72h Burn-In Bench runtime](docs/images/v0.19.0/bms-ate-aging-bench.png)

![E-Drive Servo Commissioning Bench and PLC + Machine Vision EOL Station](docs/images/v0.19.0/servo-and-vision-eol-templates.png)

![Visual Test Sequencer execution and offline QA report](docs/images/v0.18.0/test-sequencer-execution.png)

![Native Timer widget and inline expiration callback configuration](docs/images/v0.18.0/timer-widget-showcase.png)

![4D Fault Recorder synchronized playback correlating waveforms, packets, alarms, and VisionView keyframes](docs/images/v0.16.0/fault-playback-4d-vision.png)

![Dual-Y multi-unit trends and X-Y parametric trajectory envelope checking](docs/images/v0.15.0/multi-axis-and-xy-charts.png)

![OPC UA Online Address-Space Browser and one-click batch point importer](docs/images/v0.14.0/opcua-node-browser.png)

</details>

## Protocols and Capabilities

| Area | What you can configure | Reference |
| --- | --- | --- |
| **Serial, TCP/UDP &amp; MQTT** | Serial ports, multi-device TCP clients with IPv4/IPv6 endpoints, TCP servers, UDP peers, and MQTT publish/subscribe topics. | [Connections](docs/guide.en.md#connections-and-routing) · [Multi-device TCP](docs/guide.en.md#connect-multiple-devices-with-one-tcp-card) |
| **CAN / CAN FD &amp; Diagnostics** | Classic CAN and CAN FD with PCAN, ZLG, or SocketCAN on supported platforms. Route up to eight channels (`CAN0`–`CAN7`) or join shared in-process Virtual CAN buses (`vcan0`–`vcan3`). Decode DBC signals, edit bit maps, inspect SAE J1939 and GB/T 27930 multi-frame traffic, and run UDS diagnostics over ISO-TP. | [Channels](docs/uidp/can.md#can-multichannel) · [Bit-map lab](docs/tutorials/can-bit-map.en.md#inspect-the-signal-layout) · [Multi-frame transport](docs/uidp/can.md#can-multiframe) |
| **Modbus, S7, OPC UA, MC 3E, SCPI &amp; Beckhoff ADS** | **Modbus RTU/TCP** (`.mbmap.json`, 16/32/64-bit, local slave, FC16), **Siemens S7comm** (block-coalesced reads), native **OPC UA** (`open62541` + `Mbed TLS`, `Basic256Sha256` PKI, online browser &amp; Subscriptions), **Mitsubishi MELSEC MC (3E Binary TCP)**, zero-VISA **SCPI** (IEEE 488.2 `#1..#9` binary blocks), and zero-driver **Beckhoff TwinCAT ADS Pure TCP**. | [Modbus maps](docs/uidp/modbus-map.md) · [S7 guide](docs/s7.md) · [MC / SCPI / Plugins](docs/uidp/protocols-and-plugins.md) · [ADS &amp; Sequencer](docs/uidp/test-sequencer-and-ads.md) |
| **L1 `.fhmipack` &amp; L2 `.fhmiplugin` Extensions** | **L1 `.fhmipack`**: declarative SVG dynamic widget packs. **L2 `.fhmiplugin`**: out-of-process `NDJSON-RPC 2.0` protocol plugins (`ProviderHost` supervision, circuit-breaker, bundled standalone export; includes `demo.thermo_chamber` and `demo.ethercat.slave` CoE SDO/IO). | [Vision &amp; Widget Packs](docs/uidp/vision-and-packs.md) · [Sidecar Plugins](docs/uidp/protocols-and-plugins.md) |
| **Project Data, Alarms, Test Sequencer &amp; Timer** | Dual-screen 3-pane workspace, bulk import (DBC / OPC UA / Modbus), debounced alarms with hysteresis, 7-trigger automation rules + native **`Timer`** (`timerExpired` + `sendCommand`), and visual **Test Sequencer** (`writePoint`, `checkRange`, `checkText`, `waitCondition`, `delay`, `captureVision`, barcode `SN`, offline HTML/CSV/JSON reports). | [Project data](docs/guide.en.md#project-data-and-alarms) · [Alarms](docs/uidp/alarms.md#报警防抖与回差) · [Test Sequencer](docs/uidp/test-sequencer-and-ads.md) |
| **4D Vision Fault Forensics, SQLite History &amp; Recipes** | **`VisionView`** (MJPEG / HTTP snapshot / folder watch / plugin frames, ROI &amp; OK/NG), **4D Fault Recorder** (waveforms + packets/CAN + alarms/ops + vision keyframes), **SQLite WAL** + rotating CSV **Data Recorder**, **Parameter Recipe Manager**, **Comm Diagnostics**, and **Built-in Point Simulator** with write isolation. | [Vision &amp; 4D forensics](docs/uidp/vision-and-packs.md) · [v1.0.0 Release notes](docs/release-notes/v1.0.0.md#english) |
| **120 Widgets, Charts, Kiosk RBAC &amp; `.uidpk` Delivery** | **120 built-in widgets** (42 Fluent/layout/chart/vision/timer/comm + 78 industrial &amp; electronics widgets), Dual-Y &amp; `X-Y` envelope `RealtimeChart`, searchable/sortable `DataTable`, **Kiosk / 3-tier RBAC** + Ed25519 signed `audit.sqlite` ledger, and **Monocypher `.uidpk` sealed delivery** with `expectedPublicKey` pinning. | [Widget reference](docs/uidp-widgets.md) · [Runtime Policy &amp; Audit](docs/uidp/runtime-policy.md) · [Sealed `.uidpk`](docs/uidp/sealed-delivery.md) |

## Quick Start

Install the Windows x64 ZIP, macOS universal app, or Linux x64/arm64 DEB. The package includes **45+ ready-to-run projects** under `examples/` and `examples/tutorials/` plus Studio’s built-in **Industry Template Gallery** (`Ctrl+Shift+N`)—all driven by Engineering Data Points so you can test them immediately with bundled loopbacks or the **Built-in Point Simulator** without external hardware. [Installation and example locations](docs/build.en.md#install)

| Benchmark / Lab | Try it | Expected result |
| --- | --- | --- |
| [EV BMS / PSU 72h Burn-In Bench](examples/bms-ate-aging-bench.uidp) | Open from **Industry Templates** (`Ctrl+Shift+N`), start Preview with the built-in Point Simulator, run the 72h aging `Timer` and precheck `TestSequencer`. | 16S cell matrix, Dual-Y pack trends, 72h repeating countdown callback, and automated precheck report work out of the box. |
| [E-Drive Servo Commissioning Bench](examples/servo-drive-commissioning-bench.uidp) | Open from **Industry Templates**, connect Mitsubishi MC 3E / EtherCAT CoE reference plugin (or Simulator), and inspect the X-Y envelope &amp; 4D Fault Recorder. | Live torque/speed gauges, X-Y trajectory envelope pass/fail status, dwell timer, and fault capture operate seamlessly. |
| [PLC + Machine Vision EOL Station](examples/plc-vision-eol-station.uidp) | Open from **Industry Templates**, scan or enter a barcode `SN`, and run the EOL inspection sequence with `VisionView`. | Sequence verifies clamp, pressure, leak rate, AOI visual verdict (`Vision_Verdict == 1`), and insulation, then exports an offline QA report. |
| [17 · TCP loopback &amp; frame templates](examples/tutorials/17-数据收发与帧模板.uidp) | Connect the simulated device on the right, then the HMI on the left. Send `1500` with **发送转速** and return it with **回送设备反馈**. | Both displays read `1500 rpm`, and the chart gains a sample. [Walkthrough](docs/tutorials/17-frame-io.en.md#17-share-one-frame-template) |
| [18 · Virtual CAN &amp; UDS](examples/tutorials/18-CAN多帧传输与UDS诊断.uidp) | Connect Virtual CAN on the first tab and send the BMV cell-voltage message; on the diagnostic tab, request the VIN and simulate `0x78` pending + positive replies. | Four packets reconstruct cell voltages; `0x78` extends the UDS wait and the final reply supplies the VIN. |

Validate a project or sealed `.uidpk` package and export a standalone desktop app from the command line. Copy the exported folder to any machine matching the OS and architecture. [CLI and deployment](docs/build.en.md#exported-apps)

```sh
FluentHMIRuntime project.uidp --check
FluentHMIRuntime station.uidpk --check-runtime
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
| Bring up CAN / CAN FD, S7, OPC UA, MC 3E, SCPI, or Beckhoff ADS | [CAN adapters](docs/build.en.md#can-adapters) · [S7 lab](docs/tutorials/13-s7-plc.en.md) · [OPC UA demo](examples/opcua-demo.uidp) · [MC / SCPI / Plugins](docs/uidp/protocols-and-plugins.md) |
| Configure 4D vision forensics, Test Sequencer, or SVG/Sidecar plugins | [Vision &amp; Widget Packs](docs/uidp/vision-and-packs.md) · [Test Sequencer &amp; ADS](docs/uidp/test-sequencer-and-ads.md) · [Protocols &amp; Plugins](docs/uidp/protocols-and-plugins.md) |
| Lock down Kiosk/RBAC, signed audit, or export sealed `.uidpk` apps | [Runtime Policy &amp; Audit](docs/uidp/runtime-policy.md) · [Sealed `.uidpk` Delivery](docs/uidp/sealed-delivery.md) · [Deployment](docs/build.en.md#exported-apps) |
| Build Studio from source or inspect architecture | [Build from source](docs/build.en.md#build-from-source) · [Architecture](docs/architecture.md) |

## Build a UIDP Project with AI

In **Settings → AI Assistant**, test an OpenAI-compatible endpoint or a local Ollama model. In **Design → AI Assistant**, select a widget and provide the device protocol, a sample frame, and the expected reading. Review the proposed diff, choose **Apply to project**, and test it in Preview. **Undo** reverses the applied change. [Assistant guide](docs/guide.en.md#edit-a-project-with-the-ai-assistant)

A `.uidp` project is editable UTF-8 JSON. Give an external LLM the raw format reference below together with a sample frame. Run `FluentHMIRuntime project.uidp --check` on its output, then verify the decoded value and command target in Preview. [Format and working example](docs/uidp-format.md)

```text
https://raw.githubusercontent.com/txp666/FluentHMI-Studio/main/docs/uidp-format.md
```

<a id="compared-with-the-python-version"></a>

## Related Tools and Project Compatibility

Studio **v1.0.0** maintains full **UIDP 1.0 through 1.6** compatibility—existing projects keep the minimum format version their features require. Re-export standalone apps with v1.0.0 to bundle the updated `FluentHMIRuntime` with Monocypher `.uidpk` sealed delivery &amp; `expectedPublicKey` pinning, Kiosk/RBAC &amp; Ed25519 signed audit, `TestSequencer` &amp; native `Timer`, `VisionView` 4D fault forensics, Dual-Y / X-Y charts, Mitsubishi MC 3E, SCPI, Beckhoff ADS, native OPC UA, and L1/L2 plugin support. [Full v1.0.0 LTS release notes (consolidating v0.15–v0.19)](docs/release-notes/v1.0.0.md#english)

| Tool | Relationship to Studio |
| --- | --- |
| FluentQtWidgets | The native C++/Qt 6 widget library (`v0.3.3`) used by the designer and exported runtime. [FluentQtWidgets](https://github.com/txp666/FluentQtWidgets) |
| PyQt UI Designer | Exchanges UIDP projects that use the features both designers support. The Python designer exports editable Python or packages it with Nuitka. For Studio-specific features, ship the runtime from Studio’s export. [PyQt UI Designer](https://github.com/txp666/PyQt-UI-Designer) |
| modusignal Custom Device | Runs supported projects in a browser using Web Serial for serial devices and WebSocket endpoints for network connections. [Custom Device](https://modusignal.cn/#custom) |
| FluentPLC Simulator | Provides a classic S7 server for local PLC read/write tests. [FluentPLC Simulator](https://github.com/txp666/FluentPLC-Simulator) |
| [ReMynd](https://remyndai.com) | 为你的 Mac 和 AI Agent 打造的本地照相记忆桌面应用。 |

## License

FluentHMI Studio is licensed under **GPL-3.0**. Studio and exported runtimes bundle third-party industrial protocol and cryptographic libraries from unmodified upstream sources:

- **FluentHMI Studio**: GPL-3.0 — [LICENSE](LICENSE)
- **Snap7 1.4.3** (dynamically linked): LGPL-3.0-or-later — [Snap7 notices, source, and patches](third_party/SNAP7-NOTICE.md)
- **open62541 v1.4.9** (statically linked): MPL-2.0 — [open62541 notices, source, and build-time patch](third_party/OPEN62541-NOTICE.md)
- **Mbed TLS 3.6.5 LTS** (statically linked): Apache-2.0 — [Mbed TLS notices and source](third_party/MBEDTLS-NOTICE.md)
- **Monocypher 4.0.2** (statically linked): CC0-1.0 OR BSD-2-Clause — [Monocypher license](third_party/monocypher/LICENCE.md)
