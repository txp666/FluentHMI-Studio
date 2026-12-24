"""Build the cross-platform gallery and its repeatable feedback sequence."""

import json
import re


GROUP_NAMES = {
    "instrument": "工业仪表",
    "equipment": "工业设备",
    "automotive": "汽车电子",
    "diy": "电子 DIY",
    "embedded": "嵌入式",
}

SIGNAL_PAGE = (
    ("StatusWordPanel", "machine_status", (12, 42, 307, 190)),
    ("DigitalTimingChart", "machine_status", (329, 42, 357, 190)),
    ("BmsCellMatrix", "cell_voltages", (696, 42, 310, 190)),
    ("RotaryEncoder", "encoder_count", (12, 247, 307, 190)),
    ("DcPowerSupply", "bench_supply", (329, 247, 357, 190)),
    ("DirectionalValve", "directional_valve", (696, 247, 310, 190)),
)

# Visible stage, fraction of the numeric scale, byte supplied to digital displays.
STEPS = (
    ("停机与清零", 0, 0x00),
    ("正向运行 · 水泵启动、空压机加载", .65, 0x01),
    ("反向运行 · 水泵与空压机故障", .35, 0x02),
    ("可逆设备停转 · 空压机卸载", 0, 0x04),
    ("量程下限", 0, 0x08),
    ("量程上限", 1, 0x10),
    ("四分之一量程", .25, 0x20),
    ("四分之三量程", .75, 0x40),
    ("量程中点 · 数码管小数点", .5, 0x80),
    ("低量程 · 数码管显示 0", .1, 0x3F),
    ("高量程 · 数码管显示 1", .9, 0x06),
    ("中量程 · 数码管显示 5", .5, 0x6D),
    ("数码管显示 0 并点亮小数点", .3, 0xBF),
    ("交替位 0x55", .7, 0x55),
    ("交替位 0xAA", .2, 0xAA),
    ("全部标志置位", .8, 0xFF),
)


def data_key(kind):
    return re.sub(r"([a-z0-9])([A-Z])", r"\1_\2", kind).lower()


def geometry(x, y, w, h):
    return dict(x=x, y=y, w=w, h=h)


def bound_widget(kind, widget_id, point_name, page, position, properties=None):
    widget = dict(type=kind, id=widget_id, tabIndex=page, geometry=position,
                  binding={"parseMode": "工程数据点", "key": point_name})
    if properties:
        widget["properties"] = properties
    return widget


def gallery_project(rows):
    names, children = [], []
    points = []
    point_groups = []
    key_to_point = {}
    used_names = set()

    def register_point(name, key, group, unit=""):
        if key in key_to_point:
            return key_to_point[key]
        unique = name
        suffix = 2
        while unique in used_names:
            unique = f"{name}{suffix}"
            suffix += 1
        used_names.add(unique)
        key_to_point[key] = unique
        if group and group not in point_groups:
            point_groups.append(group)
        pt = {
            "name": unique,
            "group": group,
            "binding": {"parseMode": "键值匹配", "key": key, "sourceCardId": "replay_link"},
        }
        if unit:
            pt["unit"] = unit
        points.append(pt)
        return unique

    stage_point = register_point("演示阶段", "demo_step", "回放控制")

    signal_types = {kind for kind, _, _ in SIGNAL_PAGE}
    for group, name in GROUP_NAMES.items():
        members = [row for row in rows if row["group"] == group and row["type"] not in signal_types]
        for start in range(0, len(members), 12):
            page = start // 12
            if group == "equipment" and page < 2:
                title = ("泵阀与输送", "执行与配电")[page]
            else:
                title = f"{name} {page + 1}" if len(members) > 12 else name
            names.append(title)
            for index, row in enumerate(members[start:start + 12]):
                key = data_key(row["type"])
                pt_name = register_point(row["name"], key, name, row.get("unit", ""))
                position = geometry(12 + index % 4 * 250, 42 + index // 4 * 143, 242, 135)
                children.append(bound_widget(row["type"], key, pt_name, len(names) - 1, position,
                                             {"showLimits": True} if "limits" in row else None))
    names.append("反馈模式")
    variants = [
        ("Motor", "motor_run_bit", "motor_run_bit", "电机运行位", dict(title="电机 · 运行位", feedbackMode="运行位")),
        ("Cylinder", "cylinder_ends", "cylinder_ends", "气缸端位", dict(title="气缸 · 端位反馈", feedbackMode="端位状态")),
        ("Tank", "tank_without_limits", "tank", "液位水箱", dict(title="水箱 · 仅液位", showLimits=False)),
        ("FlowPipe", "pipe_straight", "flow_pipe", "流向管道", dict(title="直管 · 细", pipeShape="直管", pipeWidth=8)),
        ("FlowPipe", "pipe_straight_mirrored", "flow_pipe", "流向管道",
         dict(title="镜像直管 · 粗", pipeShape="直管", pipeDirection="镜像布局", pipeWidth=26)),
        ("FlowPipe", "pipe_elbow_mirrored", "flow_pipe", "流向管道",
         dict(title="镜像弯管", pipeShape="弯管", pipeDirection="镜像布局", pipeWidth=16)),
    ]
    for index, (kind, widget_id, key, label_name, properties) in enumerate(variants):
        pt_name = register_point(label_name, key, "反馈模式")
        position = geometry(12 + index % 3 * 333, 42 + index // 3 * 202, 321, 188)
        children.append(bound_widget(kind, widget_id, pt_name, len(names) - 1, position, properties))

    names.append("协议适配与外观")
    adapted = [
        ("ChargeState", "bms_charge_mapped", "bms_raw_state", "BMS原始充电码",
         dict(title="充电状态 · 协议映射(0x10)",
              stateMap=[
                  {"match": "0", "state": 0},
                  {"match": "1", "state": 1},
                  {"match": "0x10", "state": 2},
                  {"match": "0x20", "state": 3},
                  {"match": "&0x80", "state": 4, "label": "BMS急停", "color": "#ff3355"},
              ],
              valueFormat="编码与状态", blinkActive=True)),
        ("DoorStatus", "bcm_doors_adapted", "bcm_door_word", "BCM车门状态字",
         dict(title="四门状态 · 位偏移4+低电平", bitOffset=4, maskHighBits=True, activeLevel="低电平有效")),
        ("SevenSegmentDisplay", "hex_counter_seg", "hex_digit", "十六进制计数值",
         dict(title="数码管 · 0-F十六进制译码", segmentMode="十六进制数字(0-F)")),
        ("FlowPipe", "vertical_coolant_pipe", "flow_pipe", "流向管道",
         dict(title="竖向管道 · 90°+青绿介质", pipeShape="直管", graphicRotation="90°", mediumColor="#14b8a6")),
        ("OnOffValve", "vertical_relay_valve", "on_off_valve", "开关阀",
         dict(title="竖向阀门 · 90°+继保配色", graphicRotation="90°",
              colorConvention="电力继保(红合/绿分)", valueFormat="编码与状态")),
        ("CircuitBreaker", "relay_breaker", "circuit_breaker", "断路器",
         dict(title="断路器 · 电力继保(红合/绿分)",
              colorConvention="电力继保(红合/绿分)", valueFormat="编码与状态")),
    ]
    for index, (kind, widget_id, key, label_name, properties) in enumerate(adapted):
        pt_name = register_point(label_name, key, "协议适配")
        position = geometry(12 + index % 3 * 333, 42 + index // 3 * 202, 321, 188)
        children.append(bound_widget(kind, widget_id, pt_name, len(names) - 1, position, properties))

    # Register multi-point tab device points
    for idx in range(1, 5):
        register_point(f"单体C{idx}", f"cell_mv_{idx}", "BMS单体", "mV")
    register_point("电源电压", "psu_v", "直流电源", "V")
    register_point("电源电流", "psu_i", "直流电源", "A")
    register_point("恒流标志", "psu_cc", "直流电源")
    status_point = register_point("设备状态字", "machine_status", "信号与诊断")

    names.append("多点直连")
    multi_page = len(names) - 1
    children.append(dict(
        type="BmsCellMatrix", id="bms_point_cells", tabIndex=multi_page,
        geometry=geometry(12, 42, 321, 390),
        properties=dict(
            title="电芯矩阵 · 工程数据点(mV+限值)",
            inputSource="工程数据点",
            cellPoints=["单体C1", "单体C2", "单体C3", "单体C4"],
            cellUnit="mV",
            showLimits=True,
            lowLimit=3.65,
            highLimit=4.20,
        ),
    ))
    children.append(dict(
        type="DcPowerSupply", id="psu_point_panel", tabIndex=multi_page,
        geometry=geometry(345, 42, 321, 390),
        properties=dict(
            title="直流电源 · 工程数据点直驱",
            inputSource="工程数据点",
            voltagePoint="电源电压",
            currentPoint="电源电流",
            modePoint="恒流标志",
            ccModeRule="非零为CC(恒流)",
        ),
    ))
    children.append(dict(
        type="DigitalTimingChart", id="point_timing", tabIndex=multi_page,
        geometry=geometry(678, 42, 330, 390),
        properties=dict(
            title="时序图 · 位掩码逐路绑定",
            timingSource="逐路绑定",
            curveCount=3,
            _curve_0_name="就绪(B0)",
            _curve_0_parseMode="工程数据点",
            _curve_0_key=status_point,
            _curve_0_expression="value & 1",
            _curve_1_name="运行(B1)",
            _curve_1_parseMode="工程数据点",
            _curve_1_key=status_point,
            _curve_1_expression="value & 2",
            _curve_2_name="恒流(CC)",
            _curve_2_parseMode="工程数据点",
            _curve_2_key="恒流标志",
        ),
    ))

    signal_point_meta = {
        "machine_status": ("设备状态字", ""),
        "cell_voltages": ("电芯电压列表", "V"),
        "encoder_count": ("编码器计数", ""),
        "bench_supply": ("台式电源综合", ""),
        "directional_valve": ("换向阀位置", ""),
    }
    names.append("信号与诊断")
    for kind, key, position in SIGNAL_PAGE:
        props = {"bitProfile": "machine"} if kind in ("StatusWordPanel", "DigitalTimingChart") else None
        widget_id = data_key(kind)
        pt_label, pt_unit = signal_point_meta[key]
        pt_name = register_point(pt_label, key, "信号与诊断", pt_unit)
        children.append(bound_widget(kind, widget_id, pt_name, len(names) - 1, geometry(*position), props))
    widgets = [
        dict(type="Label", id="heading", geometry=geometry(20, 9, 285, 30),
             properties={"text": "动态控件全景", "fontSize": 20, "bold": True}),
        dict(type="Label", id="stage", geometry=geometry(315, 10, 725, 29),
             properties={"text": "等待回放", "fontSize": 15}, binding={"parseMode": "工程数据点", "key": stage_point}),
        dict(type="TcpConfigCard", id="replay_link", geometry=geometry(20, 48, 1020, 174),
             properties={"title": "动态回放", "defaultHost": "127.0.0.1", "defaultPort": 8766,
                         "defaultParser": "line", "displayMode": "简洁"}),
        dict(type="TabWidget", id="gallery", geometry=geometry(20, 236, 1020, 500),
             properties={"tabNames": "\n".join(names), "currentTab": 0, "tabLayout": "自由"}, children=children),
    ]
    bits = [{"name": name, "color": color} for name, color in (
        ("就绪", "#24895F"), ("运行", "#007CB0"), ("过温", "#CD641E"), ("停机", "#BF3850"),
        ("缺料", "#B68A13"), ("过流", "#AB406A"), ("联锁", "#72539A"), ("维护", "#49718E"))]

    logic = {
        "dataPointGroups": point_groups,
        "points": points,
    }
    return {"version": "1.5", "appName": "动态控件全景", "canvas": {"width": 1060, "height": 756, "gridSize": 10},
            "bitProfiles": {"machine": {"width": 8, "bits": bits}},
            "logic": logic,
            "serial": {"parser": "line", "parserConfig": {}}, "widgets": widgets}


def sample_value(row, step, fraction, byte):
    mode, low, high = row["mode"], row["minimum"], row["maximum"]
    if mode == "byte":
        return byte & high
    if mode in ("state", "bits", "flags"):
        return step % (high + 1)
    if step in (0, 3):
        value = 0 if low <= 0 <= high else low
    elif step in (1, 2) and low < 0 < high:
        value = .65 * (high if step == 1 else low)
    else:
        value = low + (high - low) * fraction
    return round(value, row["decimals"]) if row["decimals"] else round(value)


def gallery_frames(rows):
    signals = {kind for kind, _, _ in SIGNAL_PAGE}
    singles = [row for row in rows if row["type"] not in signals]
    words = (1, 3, 7, 13, 9, 1, 3, 19, 35, 43, 65, 129, 193, 85, 170, 255)
    counts = (0, 256, 512, 512, 256, -128, -512, 0, 1024, 1536, 1792, 2048, 1920, 1984, 2048, 2304)
    cell_mv = (0, 12, -5, 7, -2, 4, 10, 3)
    supplies = ((12, .15, "CV"), (12, .48, "CV"), (11.7, 1.0, "CC"), (10.8, 1.0, "CC"),
                (9.5, 1.0, "CC"), (12, .62, "CV"), (12, .25, "CV"), (12, .09, "CV"))
    bms_codes = (0, 1, 0x10, 0x10, 0x20, 0x84, 0x10, 0x10, 0x20, 0, 1, 0x10, 0x20, 0x10, 0x84, 0x20)
    door_words = (0xFF0, 0xF60, 0xFA0, 0xF50, 0xF00, 0xFE0, 0xFD0, 0xFB0)
    sequence = []
    for i, (name, fraction, byte) in enumerate(STEPS):
        values = {data_key(row["type"]): sample_value(row, i, fraction, byte) for row in singles}
        volts = [round((3680 + 2 * i + cell_mv[(n + i) % len(cell_mv)]) / 1000, 3) for n in range(len(cell_mv))]
        v, a, mode = supplies[i % len(supplies)]
        c1, c2, c3, c4 = [int(round(x * 1000)) for x in volts[:4]]
        if i == 5:
            c3 = 4230  # Over-voltage demo step (> 4.20 V red outline)
        values.update(machine_status=words[i], encoder_count=counts[i], cell_voltages=volts,
                      bench_supply={"voltage": v, "current": a, "mode": mode}, directional_valve=i % 3)
        values.update(motor_run_bit=i % 2, cylinder_ends=i % 3,
                      bms_raw_state=bms_codes[i], bcm_door_word=door_words[i % len(door_words)],
                      hex_digit=i % 16, cell_mv_1=c1, cell_mv_2=c2, cell_mv_3=c3, cell_mv_4=c4,
                      psu_v=v, psu_i=a, psu_cc=1 if mode == "CC" else 0)
        sequence.append((name, values))
    invalid = {data_key(row["type"]): "invalid" if row["mode"] == "number" else row["maximum"] + 1 for row in singles}
    invalid.update(motor_run_bit=2, cylinder_ends=3, machine_status=65536, encoder_count=1.5,
                   cell_voltages=[], bench_supply={"voltage": 12, "mode": "CV"}, directional_valve=3,
                   bms_raw_state=99, bcm_door_word=-1, hex_digit=99,
                   cell_mv_1="bad", cell_mv_2=3700, cell_mv_3=3700, cell_mv_4=3700,
                   psu_v="bad", psu_i=0.5, psu_cc=0)
    sequence.append(("无效反馈 · 检查异常提示与停转", invalid))
    restored = {data_key(row["type"]): row["value"] for row in singles}
    restored.update(motor_run_bit=1, cylinder_ends=2, machine_status=3, encoder_count=256,
                    cell_voltages=[3.70] * 8, bench_supply={"voltage": 12, "current": .425, "mode": "CV"},
                    directional_valve=1, bms_raw_state=0x10, bcm_door_word=0xF60, hex_digit=10,
                    cell_mv_1=3695, cell_mv_2=3702, cell_mv_3=3698, cell_mv_4=3700,
                    psu_v=12.0, psu_i=0.425, psu_cc=0)
    sequence.append(("恢复有效反馈", restored))
    return "".join(json.dumps({"demo_step": f"{i:02}/{len(sequence)} · {name}", **values},
                              ensure_ascii=False, separators=(",", ":")) + "\n"
                   for i, (name, values) in enumerate(sequence, 1))
