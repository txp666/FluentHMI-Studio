# FluentHMI Studio user guide

[简体中文](guide.zh.md) · [Install Studio](build.en.md#install) · [Example projects](../examples/tutorials/README.md)

[First run](#first-run) · [Multiple TCP devices](#connect-multiple-devices-with-one-tcp-card) · [Bind a reading](#bind-a-device-reading) · [Send](#commands-confirmation-and-periodic-tasks) · [Troubleshoot](#inspect-traffic-and-troubleshoot) · [Export](#save-export-and-upgrade)

[Control Modbus polling](#control-modbus-polling-with-parameters) · [Numeric input and limits](#numeric-input-and-limits) · [HEX send conversions](#hex-send-conversions) · [CAN monitor and auto-scroll](#can-monitor-and-auto-scroll)

Press F1 in Studio to open Help and browse the topics in the navigation tree. [Conversion expressions](help/conversion-expressions.en.md)

## First run

Send a target speed to a simulated device and read its reply. Both ends run on your computer. Use [Lesson 17](../examples/tutorials/17-数据收发与帧模板.uidp) from the installation's `examples/tutorials` folder. The project supplies its own Chinese canvas labels, including the two buttons named below.

1. In **Design**, click **Open** and select the project. Choose **Preview** in the sidebar, then click **Run preview**. Click **Connect** on the simulated device on the right, then on the HMI on the left. Both cards use `127.0.0.1:39172`.
2. Enter `1500` in the speed input on the left. Click **发送转速** (Send speed), then **Send command** in the confirmation dialog. The device readout on the right should show `1500 rpm`.
3. Click **回送设备反馈** (Return device feedback) on the right and confirm. The HMI on the left should show `1500 rpm`, and the chart gains a point. Enter `2300`, press Enter, confirm, then return feedback again to see the chart change.

If the server reports that the port is in use, choose the same free port on both cards before connecting. To check the bytes and the record table, follow the [Lesson 17 walkthrough](tutorials/17-frame-io.en.md#17-share-one-frame-template).

## Build a round trip from a blank project

Click **New** in **Design**. Drag the following widgets from the palette, then select each one to edit its properties. Keep the project's default text parser.

| Canvas item | Settings |
| --- | --- |
| TCP config card for the HMI | Set **Widget ID** to `hmi`. Select **Client** and set the address to `127.0.0.1`, port `39190` |
| TCP config card for the simulated device | Set its ID to `device`. Select **Server** and use the same address and port |
| Line edit | Under **Actions and sending**, turn off **Input only**. Choose **Text**, destination connection `hmi`, command template `rpm={value}`, and line ending `\n` |
| Receive card | Select `device` as the source connection |
| Numeric display | Under **Receiving and binding**, choose source `device` and **Key-value matching**, then enter `rpm` as the **Binding key**. Set the display unit to `rpm` |

Run Preview, connect `device`, then connect `hmi`. Type `1500` in the line edit and press Enter. The receive card should log `rpm=1500` and the numeric display should read `1500 rpm`.

## Connections and routing

**Source connection** selects the card that supplies a reading. **Destination connection** selects the card that sends a command. A control can read from one card and send on another. If a card handles several devices or topics, choose the **Source endpoint** or **Destination endpoint** as well. Automatic matching works when there is one compatible target.

| Device | What to set first | Try it |
| --- | --- | --- |
| Serial | Port, baud rate, data bits, parity, and stop bits. For a local exercise, use virtual ports A and B in the same project | [17.11 Virtual serial](tutorials/17-frame-io.en.md#1711-virtual-serial) |
| TCP | A client needs the device address and port. A server needs a local listening address and port. Select a peer when a server has several clients | [17.1 Text I/O](tutorials/17-frame-io.en.md#171-text-and-csv) |
| UDP | Match each local port to the other end's destination port. Identify incoming data by the sender's address and port | [17.2 Nested JSON](tutorials/17-frame-io.en.md#172-udp-and-nested-json) |
| MQTT | Connect both ends to the same broker. Use a subscription topic to receive and a publish topic to send | [17.12 MQTT topics](tutorials/17-frame-io.en.md#1712-mqtt-topics) |
| Modbus | Choose `modbus` for serial RTU or `modbus_tcp` for Modbus TCP. On the master, set the default slave address and poll interval. In the readout, select the register area and zero-based address | [17.6 Read and write registers](tutorials/17-frame-io.en.md#176-mixed-modbus-registers) |
| CAN / CAN FD | Set the adapter, channel (or up to eight `CAN0`–`CAN7` sub-channels on one card), and nominal bit rate. Check the data bit rate for FD, or enable J1939, GB/T 27930, or ISO-TP multi-frame transport | [CAN signal bit map](tutorials/can-bit-map.en.md) · [Lesson 18 multi-frame & UDS](../examples/tutorials/18-CAN多帧传输与UDS诊断.uidp) · [Multi-channel CAN (Chinese)](uidp/can.md#can-multichannel) |
| Classic S7 PLC | Set the PLC address, port, rack, and slot. For a reading, select its absolute address and data type | [13 S7 simulator](tutorials/13-s7-plc.en.md) |
| Native OPC UA | Use `OpcUaConfigCard` with `None` or `Basic256Sha256` PKI certificate trust, then browse the server address space in **Project data** to bulk-import points | [OPC UA motor station demo](../examples/opcua-demo.uidp) |
| Beckhoff ADS | Use `AdsConfigCard` for pure-TCP TwinCAT PLC access with symbolic addressing, `0xF080` batch reads, and scaling | [Beckhoff ADS & Test Sequencer reference in Chinese](uidp/test-sequencer-and-ads.md) · [ATE EOL workstation demo](../examples/ate-eol-workstation-demo.uidp) |
| Mitsubishi MC 3E / SCPI / Protocol Plugins | Use `McConfigCard` (3E Binary/ASCII), `ScpiConfigCard` (Zero-VISA TCP Raw/Serial + IEEE 488.2 binary blocks), or `PluginConfigCard` (`.fhmiplugin` out-of-process sidecars) for PLCs, bench instruments, and custom protocols | [MC 3E, SCPI & plugins reference in Chinese](uidp/protocols-and-plugins.md) · [Smart lab station demo](../examples/smart-lab-station-demo.uidp) |

On the serial card, choose a preset under **Default baud rate** or enter a positive integer such as `250000` (bps). The rate is saved with the project. In Preview and exported apps, you can change it for the current run before connecting. The serial adapter and its driver determine which rates work.

## Connect multiple devices with one TCP card

1. **Save the project defaults.** Select the TCP config card in Design. Set **Default mode** to **Client**, then open **Target devices**. Add an address and port for each device, with an optional name. For devices sharing a port, choose **Set addresses** and paste one address per line. Save the project.
2. **Route each reading and command.** On a display, select the card under **Source connection** and the device address and port under **Source endpoint**. On a button, use **Destination connection** and **Destination endpoint**. All devices on the card use its parser and Modbus settings.
3. **Check each connection.** In Preview or an exported app, click **Manage connections…** on the card. Connect all devices, or connect or disconnect the selected rows. The card shows how many devices are connected. A failed row shows the reason.
4. **Use a different address on site.** Disconnect the device, select its row, click **Edit address…**, change its address or port, and reconnect. When editing several rows, paste one address per line in table order. Each row keeps its port. Existing bindings follow the row. Starting a new run restores the project defaults.

[Set addresses](images/v0.10.1/tcp-targets-en.png) · [Connection manager](images/v0.10.1/tcp-connections-en.png) · [Edit a device address](images/v0.10.1/tcp-edit-en.png)

## Bind a device reading

Suppose the device sends `temp=253` for 25.3 °C. Select a numeric display and open **Receiving and binding**. Choose the device's source connection, **Key-value matching**, and binding key `temp`. Set the expression to `value * 0.1` and the display unit to `°C`. On the next message you should see `25.3 °C`.

For nested JSON, enter a path such as `data.sensors.0.temp`. If the device uses a frame template, choose **Read a template field**. For Modbus, select the area and enter the offset within it. If the device manual calls the first holding register 40001, choose **Holding register** and enter `0`. For a 32-bit or 64-bit reading, also check the data type and register order.

To reuse the reading, select **Save as project data point** and name it, for example `OutletTemp`. A display and a chart can both use **Project data point** and this name. On a chart with several series, select **Curve being edited** first. In Preview, open **Project data monitor** to check the last valid value, quality, source, and sample time. [Binding and chart reference in Chinese](uidp/data.md)

### Control Modbus polling with parameters

In the installation’s `examples/tutorials` directory, run `python3 20-card-reader-loopback.py --show-reads`. Open Lesson 20, run Preview, and connect both TCP cards, **读卡设备 · Modbus TCP** (Card reader) and **数值下发 · TCP** (HEX sender). The input limits and HEX exercises below use the same connections. [Open the Lesson 20 project](../examples/tutorials/20-读卡与数值下发.uidp) · [Simulator and port settings](../examples/tutorials/README.md#card-reader-loopback)

1. **启用采集** (Enable polling) starts off. Click **读一次** (Read once) to see card number `305419896` (`0x12345678`) and one FC03 read in the terminal.
2. Turn on **启用采集** to start polling. Change **周期（ms）** (Period) from `100` to `500`. Press Enter or leave the field to commit the interval, then check the timing of the reads in the terminal. Enter `0` to return to the example’s configured `100 ms`.
3. Turn the switch off and let any in-flight request finish. Click **读一次** for another manual read. The write buttons are available while polling is paused.

In your own project, add a Boolean project parameter initialized to `false` and a numeric project parameter under **Project data → Data points**. Select the Boolean parameter on a switch under **Boolean project parameter**. Select the numeric parameter on a line edit under **Project parameter** and set **Input type** to **Integer**. Then set **Automatic read switch parameter** and **Polling interval parameter** on the relevant Modbus binding, device data point, or chart curve. The interval accepts integers from `0` to `60000` ms. `0` uses the binding’s **Poll period (ms)**, which uses the connection default if it is also `0`. An invalid parameter pauses the associated automatic reads until corrected. [Modbus polling reference in Chinese](uidp/connections.md#由操作员启停自动读取)

## Commands, confirmation, and periodic tasks

| Task | Settings |
| --- | --- |
| Send a typed value on Enter | Turn off **Input only** on the line edit and set the mode, destination, and template. Use **Send preview** to inspect a sample |
| Send immediately from a combo box | Edit **Options and send values**, for example Manual sends `10` and Auto sends `42`. Enable **Send on select**, choose Text, and enter `mode={value}` as the template. Selecting Auto now sends `mode=42` |
| Send several inputs together | On a button, open **Edit send configuration**. Create or select line edits and combo boxes, then use their listed variables to build the command. For controls that only supply the button, enable **Input only** on line edits and turn off **Send on select** on combo boxes |
| Check a write before sending | Enable **Confirm before sending** and **Show details in confirmation**. Check the destination, values, and command in the runtime dialog, then click **Send command** |
| Show the command result from a device reply | Enable **Wait for device reply** for a single Text, JSON, HEX, or CAN send. CAN replies match a HEX payload prefix using the reply ID or ISO-TP channel pair. UDS `0x78` extends the wait to at least five seconds. [Reply settings in Chinese](uidp/commands.md#等待设备回复) |
| Repeat a send | Set a button or send card's **Interval** in milliseconds. Click once to start and again to stop. **Periodic tasks** shows running tasks across pages and why a cycle was skipped |

With local options, incoming values select a combo-box item by its zero-based position. If the device reports codes such as `10` and `42`, choose a **Project enum table** to send and match those codes on readback. A button using the combo box as an input reads the selected send value. [Dropdown input example](images/v0.10.1/send-dropdown-en.png) · [Command reference in Chinese](uidp/commands.md#一个按钮合并多个输入)

Under **Trigger mode**, **Send on click** keeps the usual click behavior. **Send on press** sends once as soon as the button goes down. **Hold to jog** adds a release command. For example, set a Modbus FC05 button to write `1` on press and `0` on release. Hiding or disabling a held button, or stopping the preview, also triggers the release write. **Send preview** shows both commands.

For a maintained on/off state, search the palette for **latch** and drag in a switch. Choose **Latching button** or **Latching pill button**. Set the label and optional **On-state text**. Device feedback updates the state and caption. Leaving the on-state text blank uses the same label in both states.

### Numeric input and limits

For a line edit that accepts values from 1 to 255, set **Input type** to **Integer**, **Input minimum** to `1`, and **Input maximum** to `255`. Under **Out-of-range behavior**, choose **Reject input** or **Clamp to bounds**. Set **Input hint** to show the range or the unit when you hover over the input in Preview. Use **Decimal** to accept fractional values. Leave either bound blank for an open-ended range.

In Lesson 20, enter `300` in **越界拒绝** (Reject out-of-range input) and click **写入（拒绝）** (Write with rejection). The field prompts you to correct the value. Enter `300` in **边界修正** (Clamp to bounds) and click **写入（修正）** (Write with clamping). The value adjusts to `255`, and the terminal shows `FC16 write 255`. Click **读一次** (Read once) to verify the value. The rule applies to a direct send, a button that reads the field, and a project parameter commit. [Input limits reference in Chinese](uidp/commands.md#限制输入框的数值范围)

### HEX send conversions

1. For a line edit that sends on Enter, turn off **Input only**, choose **HEX** as the **Send mode**, set **Command template** to `{value}`, and select `uint16` as the **Data type**. Set **Send value conversion** to `round(value * 10)`.
2. In **Send preview**, enter `12.3` as the **Sample value**. The expression returns `123`. The two payload bytes are `00 7B` in big-endian order and `7B 00` in little-endian order. Change **Byte order** to compare the previews.

In Lesson 20, leave **工程量** (Engineering value) at `12.3`. Click **大端 UINT16** (Big-endian UINT16) and **小端 UINT16** (Little-endian UINT16) and check `RX 00 7B` and `RX 7B 00` in **设备回送** (Device echo). Enter `26` and click **UINT8** to see the error for a converted value of `260`, above the field’s range.

A button’s **Edit send configuration** supports an expression per numeric input row. When the button uses a HEX template, use **Fill fields** to set a numeric field’s expression. Each field uses its configured data type and byte order. [HEX conversion reference in Chinese](uidp/commands.md#hex-发送前的数值换算)

## Shared frame templates

1. In **Project data → Frame templates**, create a template and paste a complete example message from the device. Verify a known reading, such as a speed of `1500`, in the field preview.
2. Select it as the connection card's **Receive frame template**. On a display or chart, choose that connection and the template field to read.
3. To send the same format, choose the template in a button's **Edit send configuration**. Assign an input or fixed value to each field you want to send. Check the completed frame in **Send preview**.

For several HEX layouts on one connection, select multiple receive templates with distinguishable headers or command bytes. If several templates define `value`, select a qualified field such as `speed.value` or `temperature.value`. The worked example shows how to check field offsets, the bytes counted by the length field, and the checksum. [17.10 Mixed receive templates](tutorials/17-frame-io.en.md#1710-mixed-receive-templates)

## Project data and alarms

Open **Project data** between **Design** and **Preview** in the sidebar, or use **Data and alarms** on the design toolbar. Choose **Open in separate window** to move the workspace to another screen while the main window returns to the canvas. Closing the separate window or choosing **Dock in main window** preserves your tab, filters, and selection. Both windows share Save, Undo, and Redo. [Project data workspace](images/v0.10.4/project-data-workspace-en.png)

- Browse by group or connection in the left pane. Drag selected rows onto a group to assign them. Empty groups persist when you save. Search the point table by address, connection, formula, or unit. Select multiple rows to change their group, unit, or device-data expiry in one step.
- Edit the selected point’s source, initial value, or formula in the right pane. Enter sample values to evaluate a formula. Follow an upstream or downstream reference to its widget, point, alarm, or rule. Renaming a point updates its references. Before deleting referenced points, review the affected objects and choose a replacement or keep the references for repair.
- Open **Issues** to review project diagnostics. Select a missing canvas binding to reveal its widget inside nested design tabs or create the missing point by name. The issue count updates as you repair the project.
- Filter alarms by severity, acknowledgment, or issue status and test their conditions in place. Edit shared frame templates with field migration, or search, enable, disable, and reorder automation rules. Each operation uses the design history.

Select device points and choose **Migrate channels…** in the toolbar or **Change source connection / channel…** in the batch panel. When matching by source, **Unspecified channel** matches an empty endpoint and **All channels** selects the entire card. Include canvas routes to move direct bindings, active curves, observers and direct send commands. You can also right-click a topology card or channel, or drop point rows or a channel onto a destination node. Review the old and new routes, then change the target or deselect incompatible entries. Calculations, widgets bound by point name and commands that inherit a point’s write address follow the point automatically.

Changing a CAN preset, editing CAN channels or changing TCP client targets opens this preview when existing routes are affected. It suggests the first available endpoint and formats IPv6 peers as `[address]:port`. **Migrate and apply** records the configuration and selected routes as one undo step. **Apply card only** leaves unresolved routes in **Issues** for later assignment. Cancel restores the previous configuration. A monitor observing the whole card continues listening across its channels.

Choose **Import from DBC…**, select a CAN card and channel, and use its effective DBC or browse for a file. Search or filter by message, then use **Clear selection** and **Select visible** to choose a subset. Review the signal key, unit, bit position, point name and group. Group by message or enter one shared group. Existing signals on the same card and channel are skipped. The same signal on another channel can be imported independently. The workspace selects the new points after import. One Undo restores the points and any DBC association made during the import.

Use **Project data → Data points** for device readings, operator parameters, and calculated points. A line edit bound to a parameter commits on Enter or when focus leaves the field. A calculation can refer to an existing point as `T["OutletTemp"]`.

Set **Decimal places** to `2` in the point inspector to show `25.3` as `25.30` in Project Data Monitor. Numeric displays inherit the setting when both **Display format** and **Decimal places** are **Auto**. Use `round(value, 2)` in a transform when the rounded number should feed later calculations.

Bindings, chart transforms, calculated points, and alarms accept conditional expressions. For example, `100 / value if value != 0 else 0` returns zero for a zero reading. The equivalent function form is `ifelse(value != 0, 100 / value, 0)`. Conditional expressions, the two press-triggered modes, and the latching button styles use UIDP 1.4.

1. Under **Project data → Alarms**, add a row and click **Build threshold condition**. Choose `OutletTemp`, greater than, and `30`, then enter an alarm name and message.
2. Place an alarm list on the canvas. In Preview, raise the reading to `31` to trigger the alarm, acknowledge it, then lower it to `25` to record recovery. With the tenths-of-a-degree conversion above, send raw values `310` and `250`.
3. Open **History**, filter by severity, event, or time, and export either the filtered results or the full history. [Two-device alarm exercise](../examples/tutorials/14-工程数据与报警.uidp) · [v0.8 illustrated walkthrough](tutorials/v0.8-guide.en.md#project-data-and-alarms)

## Automation rules

Open **Project data → Automation rules → Add rule**. To start a fan when a temperature reaches 55, choose **Condition becomes true** and use **Build from threshold…** to select the temperature point and threshold. Add a **Write device data point** action, choose the fan coil and enter `1`. Add a **Condition recovers** rule with the same condition and a value of `0` to stop the fan. A sustained high reading sends one command. A gap in readings preserves the last known state.

For a heartbeat, create a numeric project parameter named `hb` with an initial value of 0. Add a **Periodic** rule, choose **Set project parameter**, select `hb` and enter `(T["hb"] + 1) % 100`. Choose **All pages** to run throughout the session, or select a tab page to pause the timer whenever that page or an ancestor page is inactive. Rules can also run at project startup, on page entry or exit, and at shutdown. Actions run in table order. **Trigger button command** sends the selected button’s press command once, including from a background tab. [Automation rules dialog](images/v0.10.3/automation-rules-en.png) · [Lesson 19 preview](images/v0.10.3/19-preview-en.png) · [Lesson 19 example](../examples/tutorials/19-点动自锁与联动规则.uidp) · [Rule reference in Chinese](uidp/alarms.md#联动规则)

### Data recording, 4D fault playback, recipes, and comm diagnostics

- **Universal Data Recorder & SQLite history playback.** Click **Data recorder** in Preview or an exported app to log project points from any protocol into the built-in single-file SQLite WAL database and auto-rotating CSV files using Periodic, On Change, or Condition triggers (recording continues even while UI charts are paused), then review multi-curve history on a wall-clock timeline.
- **4D Fault Recorder & synchronized playback.** Arm **Fault recorder** to keep a bounded 1–600 s pre-trigger ring buffer in memory. When an alarm, condition, or manual trigger fires, it captures the post-trigger window and atomically persists data-point waveforms, raw RX/TX & CAN frames, alarms/operations, and `VisionView` keyframes synchronized around the `0.0s` fault anchor.
- **Parameter Recipes, Comm Diagnostics & Built-in Simulator.** Use **Recipes** for live-vs-target diffing, fail-stop ordered writes, and automatic readback verification; open **Comm diagnostics** to inspect per-block/per-node RTT, timeout rates, and UI main-thread jitter; in Preview, open **Data simulator** to inject waveforms and faults without hardware (hardware writes are isolated by default).

### Automated test sequencer and native Timer

- **Test Sequencer.** Under **Project data → Test sequences**, compose `writePoint` (with readback tolerance), `checkRange`, `checkText`, `waitCondition`, `delay`, and `captureVision` steps with barcode `SN` validation, automatic 4D fault capture on failure, guaranteed `cleanupSteps`, and offline HTML / CSV / JSON report export. [Test Sequencer reference in Chinese](uidp/test-sequencer-and-ads.md)
- **Native Timer.** Drop a `Timer` widget for `Countdown` or `Stopwatch` timing (`HH:mm:ss` / `mm:ss.d`, including 72h+ repeating burn-in cycles) and configure point-table-free `timerExpired` + `sendCommand` expiration actions inline in the right-hand Properties panel.

## Pages and widget appearance

- **Pages.** Add a page container, then add, rename, or reorder its pages in Properties. **Page being edited** chooses the page shown in Design. **Runtime start page** chooses the first page in Preview and in the exported application. [Page example](../examples/tutorials/15-分页与控件风格.uidp)
- **State text and lamps.** Select **Multi-state** on an LED indicator. Use **Edit enum…** to give each device code a label, color, and lamp effect. Use **Save as project enum** to share the mapping with other indicators, numeric status badges, and combo boxes. [Enum editor](images/v0.10.1/enum-editor-en.png) · [Input and state example](../examples/tutorials/16-输入与状态筛选.uidp) · [Enum reference in Chinese](uidp/alarms.md#枚举显示)
- **Change color at a threshold.** Set **Range colors** on a numeric display, gauge, or progress bar. Each lower bound applies to the converted reading, including the boundary itself. The cooling station uses green for the first row with a blank lower bound, yellow from `8`, and red from `10`. Try `7.99 °C`, `8 °C`, and `10 °C` to see each color. [Cooling station example](../examples/industrial/冷却站温控联调.uidp)
- **Digital timing.** Choose per-channel binding on the timing chart, then select a CAN signal or project data point for each channel. Import a recording to inspect its waveforms and use **Resume live** to return to the running signals. [Dynamic widget gallery](../examples/industrial/动态控件全景.uidp) · [Timing chart reference in Chinese](uidp/electronics.md#共享位定义与复合反馈)
- **Vision feed & SVG widget packs.** Use `VisionView` with local/synthetic sources, HTTP MJPEG, HTTP snapshot polling, or WebSocket frame streams, synchronized with 4D fault-recorder keyframes and offline SHA-256 forensic evidence bundles. Open **Widget Pack Manager…** in the palette to import or project-embed `.fhmipack` declarative SVG widgets. [Vision & widget packs reference in Chinese](uidp/vision-and-packs.md) · [Vision forensics example](../examples/vision-forensics-demo.uidp)
- **Beckhoff ADS/AMS & Automated Test Sequencer.** Use `AdsConfigCard` for pure-TCP Beckhoff TwinCAT PLC connectivity (symbolic addressing, `0xF080` SumUp batch reads, and bidirectional scaling), and author visual ATE/EOL QC test sequences with guaranteed safety cleanup steps, fault-recorder triggering, and offline HTML/JSON/CSV reports under **Project data → Test sequences**. [Beckhoff ADS & Test Sequencer reference in Chinese](uidp/test-sequencer-and-ads.md) · [ATE EOL workstation demo](../examples/ate-eol-workstation-demo.uidp)
- **Dual-Y and X-Y trajectory envelope charts.** `RealtimeChart` supports sample-index, relative-time, and wall-clock X axes, independent left/right Y axes for heterogeneous units, and `X-Y` parametric trajectory plotting with upper/lower envelope pass/fail checking.
- **Industry Template Gallery.** Click **Templates** on the designer toolbar or sidebar (`Ctrl+Shift+N` / `⇧⌘N`) to open six built-in benchmark workstations as unsaved copies (preserving asset and plugin anchors), including the [EV BMS 72h Burn-In Bench](../examples/bms-ate-aging-bench.uidp), [E-Drive & Servo PID Commissioning Bench](../examples/servo-drive-commissioning-bench.uidp), and [PLC + Machine Vision + Barcode EOL Station](../examples/plc-vision-eol-station.uidp).

## Edit a project with the AI assistant

1. Open **Settings → AI Assistant** and choose the provider, API address, and model. Enter the API key for a cloud service. Local Ollama can use an empty key. Click **Test connection** to check for a model reply.
2. In **Design**, select the widget to change and describe the desired result in the **AI Assistant** tab. For example, ask it to read `temp` and display raw value `253` as `25.3 °C`. You can attach a sample message or protocol document.
3. Review the proposed changes, click **Apply to project**, then check the result in Preview. **Undo** reverses the edit. [Proposal preview](images/v0.10.1/ai-assistant-en.png)

## Inspect traffic and troubleshoot

| Symptom | First check |
| --- | --- |
| TCP cannot connect | Start the server first and check the client address and port. For multiple devices, open **Manage connections…** and read the reason in the affected row |
| Connected but a readout is blank | Look for a message from the device on its receive card. Check the display's source, endpoint, and field. For a project point, check quality and last sample in **Project data monitor** |
| Bytes arrive but the reading stays still | Enable **Wire bytes** on the receive card. Select a row and click **Inspect selected**. Check the line ending for text, or the frame length and checksum for HEX |
| Values from two devices mix | Select a source connection and device endpoint for each point. Use qualified fields when one connection has multiple frame templates |
| A control sends the wrong value or nothing | Check the destination, inputs, and encoding in **Send preview**. Look for **Input only**, **Send on select**, a required value, or a confirmation waiting for input |
| A periodic send uses an old value or skips | Commit an edited project parameter with Enter. Check the cycle's value and skip reason in **Periodic tasks**. Restart the task after disconnecting and reconnecting |
| A continuous CAN log is needed | Turn on automatic saving in the CAN monitor and choose a folder. The rows-per-file setting splits the CSV files. [CAN recording reference in Chinese](uidp/can.md#多通道与自动保存) |

### CAN monitor and auto-scroll

1. Run Lesson 17.7, connect **Virtual CAN**, and click **周期 0x321 · 500 ms** (500 ms periodic send). In the CAN monitor, choose **Scrolling log**, set **Display rows** to `20`, and turn on **Auto-scroll**. Wait for the log to fill. [Open the Lesson 17.7 project](../examples/tutorials/17.7-CAN经典帧与FD信号.uidp)
2. Turn off **Auto-scroll**, scroll up, and note the sequence number at the top. Keep the periodic sender running. The monitor continues to collect frames and holds the reading position as older records reach the retention limit. With **Auto-save** enabled, capture continues to write to CSV.
3. Turn **Auto-scroll** back on to jump to the latest frame and compare the sequence numbers. With it enabled, scrolling up also pauses following. Scroll to the bottom to resume. Click **Stop sending** on the same button to end the periodic send.

While you read older rows, **Export messages** uses the latest retained records that match the current filter. Preview and exported apps remember the display mode, row limit, and auto-scroll setting separately. [CAN monitoring reference in Chinese](uidp/can.md#发送与监视)

## Save, export, and upgrade

Save the `.uidp` in **Design** and verify the readings and commands in Preview. Click **Export app** and choose a folder. Move the complete export to a computer with a compatible platform and architecture. Windows uses the whole folder, macOS uses the app bundle, and Linux uses `start.sh` in the extracted archive. The package includes the runtime, project, images, and DBCs. [Install and export](build.en.md#exported-apps)

For unattended production lines and compliance traceability, configure full-screen Kiosk lockdown, `Operator / Engineer / Admin` 3-tier role-based access control, high-risk write gating, and a Monocypher Ed25519 hash-chained `audit.sqlite` operation ledger under **Project data → Runtime policy**. [Runtime policy & audit reference in Chinese](uidp/runtime-policy.md)

For tamper-evident production or customer delivery, choose a sealed `.uidpk` mode (App-bound encrypted seal, Passphrase-encrypted seal, or Ed25519 signed) in the export dialog to bundle a read-only Monocypher-protected `project.uidpk` (no plaintext `.uidp`) with `expectedPublicKey` pinned in `deployment.json`. [Sealed delivery reference in Chinese](uidp/sealed-delivery.md)

Studio reads UIDP 1.0 through 1.6 and saves both new and older projects in the lowest format that supports their features. Multi-target TCP, multi-channel CAN cards, CAN multi-frame protocols and `canPrefix` bindings, 64-bit Modbus types, shared enums, range colors, and reply waits use UIDP 1.4. Numeric input rules or hints, parameter-controlled Modbus polling, HEX send conversions, dynamic widget protocol mapping, alarm debounce/hysteresis, wall-clock charts, and native OPC UA use UIDP 1.5. Kiosk/RBAC & signed audit (`runtimePolicy`), Dual-Y / X-Y envelope charts, `VisionView` streams, `.fhmipack` widget packs, Mitsubishi MC 3E / SCPI / Beckhoff ADS / `.fhmiplugin` sidecars, `TestSequencer`, and native `Timer` expiration callbacks use UIDP 1.6. Re-export standalone apps with v1.0.0 to ship the updated runtime with all protocols, 4D forensics, and `.uidpk` verification. [Project format and migration in Chinese](uidp-format.md#从旧版升级)
