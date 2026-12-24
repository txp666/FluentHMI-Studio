# 工业设备与仪表

[使用手册](../guide.zh.md#分页导航与控件外观) · [UIDP 工程格式](../uidp-format.md)

把实际设备或仪表拖到画布，填写标题、单位和量程。接着在「接收与绑定」选设备读数，用预览检查动画、显示值和颜色。可先打开[动态控件全景](../../examples/industrial/动态控件全景.uidp)对照已配置的示例。

每个工业控件使用下表中的 `type`。常规卡片默认 160×140，三位四通换向阀默认 245×155，最小尺寸均为 80×72。三端的软件自带矢量图和活动部件，工程保存数据绑定、位置和配置。

汽车电子、电子 DIY 和嵌入式控件的单位和量程也按下表填写。接收数组、对象和共享位定义的控件有专门的字段。[电子控件类型表](electronics.md) · [共享位定义与复合反馈](electronics.md#共享位定义与复合反馈)

## 读值属性

| 属性 | 含义 |
| --- | --- |
| `title` | 图上方的标题，默认为表中的中文名称。 |
| `unit` | 工程单位。原始数据需换算时，在 `binding.expression` 里换算后设置单位。 |
| `value` | 属性面板中的「设计示意值」。运行时等待第一条设备反馈，实际读数不写回工程。 |
| `minimum`、`maximum` | 图形刻度、填充或动画速率使用的量程端点。只有使用量程的控件和反馈模式显示这些属性。 |
| `decimals` | 数值读数的小数位，0–6。 |

### 标题、读值和悬浮提示

FluentHMI Studio 的工业设备、工业仪表、汽车电子、电子 DIY 和嵌入式图形控件共用以下显示设置。默认标题和读值紧邻图形，拉高控件后保持为一个整体。[数字时序图](electronics.md#共享位定义与复合反馈)采用图表布局，标题和读值分别位于工具栏和时间轴旁。

| 属性 | 含义 |
| --- | --- |
| `showTitle`、`showValue` | 显示标题、显示读值，默认都开启；关闭只隐藏文字，不改变数据绑定、图形内的刻度或示数。 |
| `textLayout` | `"图形周围"`：标题在图形上方、读值在下方；`"中心偏移"`：文字相对于控件中心定位。 |
| `titleOffsetX`、`titleOffsetY` | 中心偏移模式下标题的水平、垂直偏移，默认 `0`、`-50`。 |
| `valueOffsetX`、`valueOffsetY` | 中心偏移模式下读值的水平、垂直偏移，默认 `0`、`0`。正数向右或向下，单位是画布像素；拉伸控件时偏移不变。 |
| `showToolTip` | 悬浮读值，默认关闭，避免重复的原始数值提示遮挡控件。开启后悬停可查看完整读值。 |

例如将动力电池的读值放在电池中央：关闭「显示标题」，「文字定位」选「中心偏移」，读值水平、垂直偏移都填 `0`。对应属性为 `{"showTitle":false,"textLayout":"中心偏移","valueOffsetX":0,"valueOffsetY":0}`。若只需要电池图形，再关闭「显示读值」。

下面的数字压力表读取从站 1 的保持寄存器 100–101，按大端字序解析 `float32`，以两位小数显示压力（MPa）。在属性面板「数据绑定」的最后一行可以填写转换表达式。状态量也能复用表达式，例如 `(value >> 2) & 1` 提取运行位。[解析和转换表达式](data.md)

```json
{
  "type": "PressureGauge", "id": "outlet_pressure",
  "geometry": {"x": 20, "y": 120, "w": 215, "h": 185},
  "properties": {"title": "出水压力", "unit": "MPa", "decimals": 2},
  "binding": {"parseMode": "Modbus", "mbArea": "保持寄存器", "mbSlaveFilter": 1,
              "mbRegIndex": 100, "mbDataType": "float32", "mbRegOrder": "大端(AB CD)"}
}
```

## 状态和专有选项

- 运行时，第一条匹配数据到达前显示「待数据」。非有限数或未定义的状态码显示「数据异常」。Studio 在最近读数的来源断开时标记旧值并停止动效，下一条有效反馈到达后恢复。开关命令和实际设备反馈各用自己的控件。
- `PressureGauge`、`Tank`、`Voltmeter` 和 `Ammeter` 开启「显示限值」（`showLimits`）后可填写 `lowLimit`、`highLimit`。上下限采用显示单位，下限小于上限时生效。达到边界也会显示限值提示。水箱默认启用 20% 和 80%，电压表默认启用 340 V 和 420 V。压力表预置 0.2 和 1.2 MPa，电流表预置 0 和 80 A，均可手动开启。
- `FlowPipe` 的 `pipeShape` 选 `"弯管"` 或 `"直管"`，`pipeDirection` 选 `"正向布局"` 或 `"镜像布局"`，`pipeWidth` 为 8–26，默认 16。流量过零时箭头换向，零流量时停下。
- 电机和气缸还有 `feedbackMode` 属性。电机默认 `"转速"`，有符号 rpm 指示方向。选 `"运行位"` 时反馈 0 为停止、1 为运行。气缸默认 `"行程"`，选 `"端位状态"` 时 0 表示两端均未确认，1 表示缩回，2 表示伸出。收到端位冲突值 3 时显示数据异常，两端均未确认时隐藏活塞位置。
- `FlowTotalizer` 直接显示仪表累计读数，复位后跟随设备回到零。`PowerMeter` 默认正值为输入，负值为输出，现场约定相反时可用 `-value`。`StackLight` 以位 0、1、2 表示绿、黄、红，反馈 5 同时点亮绿灯和红灯。
- `DirectionalValve` 显示三位四通换向阀的实际位置。反馈 0 点亮封闭的中位，1 点亮 P→A、B→T，2 点亮 P→B、A→T。P 和 T 是供给和回流口，A 和 B 是工作口。
- 离散状态类控件（含电机的 `运行位` 与气缸的 `端位状态` 模式）支持 `stateMap`（状态码映射规则数组，每项包含 `match`、`state` 与可选的 `label`、`color`，支持十进制、`0x` 十六进制、`0b` 二进制、`a..b` 区间、`>=`/`<=`/`>`/`<` 比较、`&mask` 位掩码、文本与 `*` 通配符）和 `valueFormat`（`"仅状态名"` 或 `"编码与状态"`）。
- `FlowPipe`、`OnOffValve`、`ControlValve`、`Pump`、`Motor`、`Fan`、`Cylinder`、`Gripper`、`LinearAxis`、`BeltConveyor`、`ScrewConveyor` 和 `IrBeam` 支持 `graphicRotation`（`"0°"`、`"90°"`、`"180°"`、`"270°"`）与 `graphicMirror`（布尔值，水平镜像），仅旋转或镜像图形本身，保持标题与读值水平显示。
- `CircuitBreaker`、`Contactor`、`RelayModule`、`OnOffValve` 和 `Pump` 支持 `colorConvention`（`"通用工业(绿合/红分)"` 或 `"电力继保(红合/绿分)"`）。
- `FlowPipe`、`Tank`、`Silo` 和 `CoolantTemperature` 支持 `mediumColor`（自定义介质/流体/物料颜色 `#RRGGBB`）。
- 带运行动效的设备控件支持 `animate`（布尔值，默认 `true`，关闭可停止旋转/输送动画）；`TurnIndicators`、`ChargeState`、`StackLight` 和 `Buzzer` 支持 `blinkActive`（布尔值，激活状态闪烁提示）。

### 文字锁定与电池颜色

[控件风格和动力电池的配置入口](../guide.zh.md#分页导航与控件外观)

`textPositionLocked` 默认 `false`，开启后锁定属性面板中的文字定位与四个偏移值；数值与位置继续保存，解锁后可再次编辑。中心偏移始终相对于控件中心，改变外框大小不会放大偏移。

`TractionBattery` 的 `chargeColors` 默认 `false`，保留 0.8 之前版本的绿色填充。开启后 `chargeLow`（默认 20）与 `chargeWarning`（默认 40）划分百分比区间：读值 ≤ 低电量上限使用 `chargeLowColor`，低电量上限 < 读值 ≤ 预警上限使用 `chargeWarningColor`，更高使用 `chargeNormalColor`。默认依次为红 `#e55252`、黄 `#e8b643`、绿 `#3dbd84`；要求 0 ≤ 低电量 ≤ 预警 ≤ 100。没有有效数据时保持未知显示。

## 可直接运行的示例

全景工程按用途展示工业仪表、工业设备、汽车电子、电子 DIY 和嵌入式控件，并在「反馈模式」「协议适配与外观」「多点直连」页演示电机运行位、气缸端位、`stateMap` 协议映射、位偏移/低电平、数码管十六进制译码、P&ID 90° 旋转配色以及工程数据点多点直驱。用 HMI 或 Python 打开工程，在示例目录运行 `python3 replay.py --port 8766 --frames 动态反馈.jsonl`，再点「动态回放」的连接。顶部显示当前阶段，每两秒切换，依次覆盖正反转、量程两端、状态组合、无效输入与恢复。[动态控件全景](../../examples/industrial/动态控件全景.uidp) · [反馈数据](../../examples/industrial/动态反馈.jsonl)

网页独立演示可直接选择同一组反馈帧。在网页「自定义设备」编辑器里打开工程时，用装有 PyQt5 的 Python 运行 `python replay.py --web --port 8767 --frames 动态反馈.jsonl`，在通信卡片中连接 `ws://127.0.0.1:8767`。这两个端口可同时使用。

打开[恒压供水泵站](../../examples/industrial/恒压供水泵站.uidp)，TCP 卡片沿用供水教程的默认地址。压力和流量分别读保持寄存器 100、102（各占两个寄存器）。104 用 `value * 0.1` 换算 Hz，105 是液位。线圈 0 和 1 分别是两台泵的运行反馈，线圈 2 对应整站故障灯（已启用激活闪烁）。

没有 PLC 时可打开[工业控件回放](../../examples/industrial/工业控件回放.uidp)（含「管路与继保」页签，演示 PLC 状态映射、90° 竖向管阀与电力继保红合/绿分配色）。在工程所在目录运行 `python3 replay.py`，在 HMI 或 Python 预览里点「本机回放」的连接。用本地网页时，在装有 PyQt5 的 Python 环境运行 `python replay.py --web`，用相同的工程连接 `ws://127.0.0.1:8765`。每个连接从第一帧开始，每两秒切换一次，依次展示正向、停止、反向、超限、故障、无效输入与恢复。按 Ctrl+C 结束。[回放程序](../../examples/industrial/replay.py) · [模拟反馈帧](../../examples/industrial/反馈回放.jsonl)

<!-- 以下类型表由 tools/industrial_catalog.py 生成 -->

## 工业仪表

| 类型 | 默认标题 | 单位 | 量程 | 示意值 | 小数位 | 状态码 |
| --- | --- | --- | --- | --- | --- | --- |
| `PressureGauge` | 压力表 | MPa | 0…1.6 | 0.64 | 2 | — |
| `FlowMeter` | 瞬时流量计 | m³/h | -80…80 | 32.5 | 1 | — |
| `Thermometer` | 温度计 | °C | -20…150 | 46 | 0 | — |
| `MagneticLevelGauge` | 磁翻板液位计 | mm | 0…1500 | 820 | 0 | — |
| `DifferentialPressureGauge` | 差压表 | kPa | -20…20 | 3.2 | 1 | — |
| `VacuumGauge` | 真空表 | kPa | -100…0 | -62 | 0 | — |
| `Rotameter` | 转子流量计 | L/min | 0…25 | 12 | 1 | — |
| `FlowTotalizer` | 累积流量计 | m³ | 0…9999.9 | 1536.7 | 1 | — |
| `Tachometer` | 转速表 | rpm | -3000…3000 | 1500 | 0 | — |
| `Ammeter` | 电流表 | A | 0…100 | 42 | 0 | — |
| `Voltmeter` | 电压表 | V | 0…500 | 380 | 0 | — |
| `PowerMeter` | 功率表 | kW | -50…50 | 18.5 | 1 | — |

## 工业设备

| 类型 | 默认标题 | 单位 | 量程 | 示意值 | 小数位 | 状态码 |
| --- | --- | --- | --- | --- | --- | --- |
| `Pump` | 离心水泵 | — | 0…2 | 1 | 0 | 0 停止，1 运行，2 故障 |
| `OnOffValve` | 开关阀 | — | 0…2 | 1 | 0 | 0 关闭，1 全开，2 动作中 |
| `ControlValve` | 调节阀 | % | 0…100 | 65 | 0 | — |
| `FlowPipe` | 流向管道 | m³/h | -100…100 | 45 | 0 | — |
| `Tank` | 液位水箱 | % | 0…100 | 56 | 0 | — |
| `Silo` | 粉料仓 | % | 0…100 | 68 | 0 | — |
| `WeighHopper` | 称重料斗 | kg | 0…500 | 175 | 0 | — |
| `Mixer` | 搅拌罐 | rpm | -120…120 | 60 | 0 | — |
| `Motor` | 电机 | rpm | -1800…1800 | 1450 | 0 | — |
| `Fan` | 轴流风机 | rpm | 0…1800 | 900 | 0 | — |
| `BeltConveyor` | 带式输送机 | m/s | -2…2 | 1.2 | 1 | — |
| `ScrewConveyor` | 螺旋输送机 | rpm | -120…120 | 65 | 0 | — |
| `AirCompressor` | 空压机 | — | 0…3 | 1 | 0 | 0 停机，1 加载，2 故障，3 卸载 |
| `Cylinder` | 气缸 | % | 0…100 | 65 | 0 | — |
| `Gripper` | 气动夹爪 | mm | 0…80 | 40 | 0 | — |
| `LinearAxis` | 直线滑台 | mm | 0…500 | 220 | 0 | — |
| `Heater` | 电加热器 | % | 0…100 | 65 | 0 | — |
| `HeatExchanger` | 换热器 | °C | 0…120 | 52 | 0 | — |
| `CoolingTower` | 冷却塔 | rpm | 0…900 | 450 | 0 | — |
| `Boiler` | 蒸汽锅炉 | MPa | 0…1.6 | 0.85 | 2 | — |
| `CircuitBreaker` | 断路器 | — | 0…2 | 1 | 0 | 0 分闸，1 合闸，2 跳闸 |
| `Contactor` | 接触器 | — | 0…1 | 1 | 0 | 0 释放，1 吸合 |
| `VFD` | 变频器 | Hz | 0…50 | 37.5 | 1 | — |
| `StackLight` | 三色灯塔 | — | 0…7 | 1 | 0 | 0 全灭，1 绿，2 黄，3 绿＋黄，4 红，5 绿＋红，6 黄＋红，7 红＋黄＋绿 |
| `DirectionalValve` | 三位四通换向阀 | — | 0…2 | 1 | 0 | 0 中位封闭，1 P→A，B→T，2 P→B，A→T |
