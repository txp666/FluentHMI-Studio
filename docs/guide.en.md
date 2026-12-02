# FluentHMI Studio user guide

[简体中文](guide.zh.md) · [Install Studio](build.en.md#install) · [Example projects](../examples/tutorials/README.md)

[First run](#first-run) · [Multiple TCP devices](#connect-multiple-devices-with-one-tcp-card) · [Bind a reading](#bind-a-device-reading) · [Send](#commands-confirmation-and-periodic-tasks) · [Troubleshoot](#inspect-traffic-and-troubleshoot) · [Export](#save-export-and-upgrade)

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

Bindings, chart transforms, calculated points, and alarms accept conditional expressions. For example, `100 / value if value != 0 else 0` returns zero for a zero reading. The equivalent function form is `ifelse(value != 0, 100 / value, 0)`. Conditional expressions, the two press-triggered modes, and the latching button styles use UIDP 1.4.

1. Under **Project data → Alarms**, add a row and click **Build threshold condition**. Choose `OutletTemp`, greater than, and `30`, then enter an alarm name and message.
2. Place an alarm list on the canvas. In Preview, raise the reading to `31` to trigger the alarm, acknowledge it, then lower it to `25` to record recovery. With the tenths-of-a-degree conversion above, send raw values `310` and `250`.
3. Open **History**, filter by severity, event, or time, and export either the filtered results or the full history. [Two-device alarm exercise](../examples/tutorials/14-工程数据与报警.uidp) · [v0.8 illustrated walkthrough](tutorials/v0.8-guide.en.md#project-data-and-alarms)

## Automation rules

Open **Project data → Automation rules → Add rule**. To start a fan when a temperature reaches 55, choose **Condition becomes true** and use **Build from threshold…** to select the temperature point and threshold. Add a **Write device data point** action, choose the fan coil and enter `1`. Add a **Condition recovers** rule with the same condition and a value of `0` to stop the fan. A sustained high reading sends one command. A gap in readings preserves the last known state.

For a heartbeat, create a numeric project parameter named `hb` with an initial value of 0. Add a **Periodic** rule, choose **Set project parameter**, select `hb` and enter `(T["hb"] + 1) % 100`. Choose **All pages** to run throughout the session, or select a tab page to pause the timer whenever that page or an ancestor page is inactive. Rules can also run at project startup, on page entry or exit, and at shutdown. Actions run in table order. **Trigger button command** sends the selected button’s press command once, including from a background tab. [Automation rules dialog](images/v0.10.3/automation-rules-en.png) · [Lesson 19 preview](images/v0.10.3/19-preview-en.png) · [Lesson 19 example](../examples/tutorials/19-点动自锁与联动规则.uidp) · [Rule reference in Chinese](uidp/alarms.md#联动规则)

## Pages and widget appearance

- **Pages.** Add a page container, then add, rename, or reorder its pages in Properties. **Page being edited** chooses the page shown in Design. **Runtime start page** chooses the first page in Preview and in the exported application. [Page example](../examples/tutorials/15-分页与控件风格.uidp)
- **State text and lamps.** Select **Multi-state** on an LED indicator. Use **Edit enum…** to give each device code a label, color, and lamp effect. Use **Save as project enum** to share the mapping with other indicators, numeric status badges, and combo boxes. [Enum editor](images/v0.10.1/enum-editor-en.png) · [Input and state example](../examples/tutorials/16-输入与状态筛选.uidp) · [Enum reference in Chinese](uidp/alarms.md#枚举显示)
- **Change color at a threshold.** Set **Range colors** on a numeric display, gauge, or progress bar. Each lower bound applies to the converted reading, including the boundary itself. The cooling station uses green for the first row with a blank lower bound, yellow from `8`, and red from `10`. Try `7.99 °C`, `8 °C`, and `10 °C` to see each color. [Cooling station example](../examples/industrial/冷却站温控联调.uidp)
- **Digital timing.** Choose per-channel binding on the timing chart, then select a CAN signal or project data point for each channel. Import a recording to inspect its waveforms and use **Resume live** to return to the running signals. [Dynamic widget gallery](../examples/industrial/动态控件全景.uidp) · [Timing chart reference in Chinese](uidp/electronics.md#共享位定义与复合反馈)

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
| A continuous CAN log is needed | Turn on automatic saving in the CAN monitor and choose a folder. The rows-per-file setting splits the CSV files. Table export uses the filtered rows still retained on screen. [CAN recording reference in Chinese](uidp/can.md#多通道与自动保存) |

## Save, export, and upgrade

Save the `.uidp` in **Design** and verify the readings and commands in Preview. Click **Export app** and choose a folder. Move the complete export to a computer with a compatible platform and architecture. Windows uses the whole folder, macOS uses the app bundle, and Linux uses `start.sh` in the extracted archive. The package includes the runtime, project, images, and DBCs. [Install and export](build.en.md#exported-apps)

Studio reads UIDP 1.0 through 1.4 and chooses the format according to the features used. Multi-target TCP, multi-channel CAN cards, CAN multi-frame protocols and `canPrefix` bindings, 64-bit Modbus types and byte-swapped register orders, shared enums, range colors, and commands that wait for a device reply require a runtime with the corresponding 1.4 support. Re-export after updating Studio to include the new runtime in the deployed app. [Project format and migration in Chinese](uidp-format.md#从旧版升级)
