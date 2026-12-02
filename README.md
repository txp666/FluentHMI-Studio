<p align="center">
  <img src="resources/logo.png" width="110" alt="FluentHMI Studio">
  <h1 align="center">FluentHMI Studio</h1>
  <p align="center">A native Qt visual HMI designer for hardware engineers</p>
  <p align="center"><a href="README_zh.md">简体中文</a> · <a href="docs/guide.en.md">User guide</a> · <a href="https://hmi.modusignal.cn/">Website</a> · <a href="https://github.com/txp666/FluentHMI-Studio/releases">Downloads</a></p>
</p>

Drag a display onto the canvas, bind it to a device reading, and add a button to send a command. Studio supports serial, TCP, UDP, MQTT, CAN / CAN FD, Modbus, and classic S7. Run the project in Preview, then export a standalone desktop app with the same controls and connections.

## Get started

[v0.10.4 release notes](docs/release-notes/v0.10.4.md#english)

Install Studio for Windows x64, macOS universal, or Linux x64/arm64. The package includes the examples. [Installation](docs/build.en.md#install)

1. Open [Lesson 17](examples/tutorials/17-数据收发与帧模板.uidp). Choose **Preview → Run preview**, then connect the simulated device on the right and the HMI on the left.
2. Use the speed input on the left and click **发送转速** (Send speed). Confirm. The simulated device should read `1500 rpm`.
3. Click **回送设备反馈** (Return device feedback) and confirm. The HMI should show `1500 rpm` and plot it. These two button labels are part of the Chinese example project. [Step-by-step guide](docs/guide.en.md#first-run)

![Lesson 17 after sending a target speed and reading it back. Both TCP cards are connected and both displays read 1500 rpm.](docs/images/v0.10.1/17-preview-en.png)

## Learn and configure

Open **Help** in Studio's sidebar or press **F1**. [Help window](docs/images/v0.10.1/help-en.png)

| I want to | Start here |
| --- | --- |
| Design my first screen and connect a device | [Start a blank project](docs/guide.en.md#build-a-round-trip-from-a-blank-project) · [Choose a connection](docs/guide.en.md#connections-and-routing) |
| Connect several TCP devices or multiple CAN channels | [Set up a multi-device TCP card](docs/guide.en.md#connect-multiple-devices-with-one-tcp-card) · [Multi-channel CAN](docs/uidp/can.md#can-multichannel) |
| Display a reading, wait for a reply, or share state codes | [Bind a reading](docs/guide.en.md#bind-a-device-reading) · [Send from controls](docs/guide.en.md#commands-confirmation-and-periodic-tasks) · [Colors and indicators](docs/guide.en.md#pages-and-widget-appearance) |
| Organize data points, set alarms, automate rules, or find a missing reading | [Project data and alarms](docs/guide.en.md#project-data-and-alarms) · [Automation rules](docs/guide.en.md#automation-rules) · [Inspect traffic](docs/guide.en.md#inspect-traffic-and-troubleshoot) |
| Practice on a simulator or use a real adapter | [All examples](examples/tutorials/README.md) · [Frames and Modbus labs](docs/tutorials/17-frame-io.en.md) · [S7 tutorial](docs/tutorials/13-s7-plc.en.md) · [CAN signals](docs/tutorials/can-bit-map.en.md) · [Lesson 18 multi-frame & UDS](examples/tutorials/18-CAN多帧传输与UDS诊断.uidp) · [Lesson 19 jog & rules](examples/tutorials/19-点动自锁与联动规则.uidp) · [Adapter drivers](docs/build.en.md#can-adapters) |
| Export for another computer or update Studio | [Deployment guide](docs/build.en.md) · [Release notes](https://github.com/txp666/FluentHMI-Studio/releases) |
| Edit the project JSON or build Studio | [UIDP format](docs/uidp-format.md) · [Widget properties](docs/uidp-widgets.md) · [Architecture](docs/architecture.md) |

## Widget gallery

Inputs, readouts, charting, communication cards, and page containers support light and dark themes. The gallery illustrates their shared style, and the dynamic project shows pump, tank, conveyor, battery, and timing feedback. [Widget gallery project](docs/images/widgets-en.uidp) · [Dynamic widget project](examples/industrial/动态控件全景.uidp)

<picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/widgets-en-dark.jpg"><img src="docs/images/widgets-en-light.jpg" alt="Gallery of Fluent input, feedback, chart, alarm, and connection widgets"></picture>

![Industrial widgets moving in response to a recorded sample stream](docs/images/widgets-dynamic-en.gif)

## Build a UIDP project with an assistant

In **Settings → AI Assistant**, select and test your model. Then open the assistant in **Design**, give it a sample device message, review its proposed changes, and click **Apply to project**. [Built-in assistant guide](docs/guide.en.md#edit-a-project-with-the-ai-assistant)

For an external assistant, provide the device protocol, a sample message, and the UIDP reference. A `.uidp` is an editable UTF-8 JSON file.

```text
https://raw.githubusercontent.com/txp666/FluentHMI-Studio/main/docs/uidp-format.md
```

Check a generated file with `FluentHMIRuntime monitor.uidp --check`, then open it in Studio and verify the route and expected traffic before exporting. [UIDP template](docs/uidp-format.md) · [Using the runtime from the command line](docs/build.en.md#exported-apps)

<a id="compared-with-the-python-version"></a>

## Related tools and project compatibility

FluentHMI Studio uses FluentQtWidgets and exports a native runtime. PyQt UI Designer exports editable Python source or builds with Nuitka. Projects using features common to both tools can be exchanged. For Studio-specific features, distribute the app with the runtime produced by Studio's export. [FluentQtWidgets](https://github.com/txp666/FluentQtWidgets) · [PyQt UI Designer](https://github.com/txp666/PyQt-UI-Designer)

[modusignal's Custom Device](https://modusignal.cn/#custom) runs supported projects in a browser. It uses Web Serial for serial devices and WebSocket endpoints for network connections. [FluentPLC Simulator](https://github.com/txp666/FluentPLC-Simulator) provides a separate classic S7 server for local testing.

## License

[GPL-3.0](LICENSE). See [Snap7 notices](third_party/SNAP7-NOTICE.md) for the bundled S7 library.
