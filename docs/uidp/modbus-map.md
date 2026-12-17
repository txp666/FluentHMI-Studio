# Modbus 设备点表

`.mbmap.json` 用一份点表描述一个从站的地址、数据类型、单位、读写权限和工程量换算。相同设备可以同步到不同的工程连接或子通道。以下温控器用保持寄存器 10 保存温度，原始值 653 对应 25.3 °C。

```json
{
  "schema": "fluenthmi.modbus-map/v1",
  "device": {
    "name": "温控器",
    "defaultSlave": 1,
    "defaultRegOrder": "AB CD",
    "defaultPollMs": 250,
    "maxGapRegisters": 8
  },
  "points": [
    {
      "key": "temperature",
      "name": "温度设定",
      "group": "温控",
      "area": "hr",
      "address": 10,
      "dataType": "uint16",
      "access": "RW",
      "writeFunction": 16,
      "scale": 0.1,
      "offset": -40,
      "decimals": 1,
      "unit": "°C",
      "defaultValue": 25.3
    },
    {
      "key": "running",
      "name": "运行状态",
      "area": "ir",
      "address": 0,
      "bit": 3,
      "dataType": "bool",
      "access": "R",
      "enumTable": "运行状态"
    }
  ],
  "enums": {
    "运行状态": "0=停机|#808080\n1=运行|#008040"
  }
}
```

| 字段 | 含义 |
| --- | --- |
| `device` | `name`、`vendor` 为设备信息。`defaultSlave` 范围 1–247，默认 1。`defaultPollMs` 为 0 或至少 20 ms，0 跟随连接。`maxGapRegisters` 指定轮询块之间允许跨过的最大空档，范围 0–120，默认 8。 |
| `key`、`name` | 标识和名称在同一张点表内分别唯一。修改设备点名称或地址时保留原标识，可继续匹配已同步的数据点。 |
| `area`、`address`、`bit` | 区域为 `co/di/hr/ir`。JSON 地址为 0–65535 的线上地址。省略位号或设为 −1 表示整个值。保持和输入寄存器可设定位号 0–15。 |
| `dataType` | 线圈、离散输入和寄存器位取 `bool`。整寄存器支持 `uint16/int16/uint32/int32/float32/uint64/int64/float64`。同区可分别使用一个寄存器的不同位。多字寄存器占用的所有地址都参与冲突检查。 |
| `regOrder` | 留空时继承 `device.defaultRegOrder`。文件写出 `AB CD`、`CD AB`、`BA DC`、`DC BA`。读取时也接受工程中的中文寄存器序。`BE` 对应 `AB CD`，`LE` 对应 FluentHMI 的小端字序 `CD AB`。 |
| `access`、`writeFunction` | 权限取 `R`、`RW`、`W`，默认 `R`。`di` 和 `ir` 只读。`writeFunction` 默认 0，自动选择功能码。线圈用 5，保持寄存器用 6 或 16，多字数值用 16，位写用 6。 |
| `scale`、`offset` | 整寄存器的工程量为 `raw * scale + offset`，默认系数 1、偏移量 0。两项均须有限，系数可为负数，不能为 0。 |
| `group`、`unit`、`description`、`decimals` | 分类、单位、说明和显示小数位数。−1 表示自动，其他可选值为 0–6。 |
| `pollMs`、`defaultValue`、`min`、`max` | 点的采集周期为 0 时继承设备设置。后三项可省略，记录工程量的默认值和上下限。 |
| `enumTable`、`enums` | 点通过名称引用共享枚举。定义可用每行一个 `数值=文字\|#RRGGBB` 的文本，也接受以数值为键、文字及可选颜色为值的 JSON 对象。 |

## 读取 mbmap 点表

开放格式 [mbmap](https://github.com/nobrega8/mbmap-library)（版本 2，根对象含 `"mbmap": 2` 和 `registers` 数组）与 FluentHMI 点表同用 `.mbmap.json` 扩展名，二者按根键区分，导入向导和 `modbusMapFile` 都能读取。该库收录了大量真实设备的点表。

| mbmap | 点表 |
| --- | --- |
| `model`、`vendor`、`unit_id` | `device.name`、`device.vendor`、`device.defaultSlave` |
| 文件的 `byte_order`、`word_order` | `device.defaultRegOrder`：大/大为 `AB CD`，字序小为 `CD AB`，字节序小为 `BA DC`，两者皆小为 `DC BA` |
| `area`：`coil`、`discrete`、`input`、`holding` | `co`、`di`、`ir`、`hr` |
| `address`（减去 `address_base`） | 线上地址 |
| `bool` 与 `bit` | 寄存器位 |
| `scale`、`offset`、`unit`、`description`、`group`、`access` | 同名字段 |
| `write_min`、`write_max` | `min`、`max` |
| 与文件不同的 `byte_order`、`word_order` | 该点的 `regOrder` |
| `enum`（表名或内联表） | `enumTable` 与 `enums` |

`address` 和枚举表的键可写成 JSON 整数，也可写成十进制或 `0x` 十六进制字符串（SPEC §2.1）；枚举键读入后统一为十进制，两个键表示同一个值、枚举表为空或标签不是文字都算文件错误。名称首尾的空白会去掉，名称和标识重复时加上地址或序号。同一个寄存器的整字数据点和它的单个位数据点可以并存（状态字及其各位），同一位或两个整字点才算地址重叠。

没有对应关系的有效寄存器在预览中列为异常，读取附件时被略过：`string`、宽度大于 1 位的位字段、缩放系数寄存器 `scale_factor`、单个寄存器的字节交换、标签含有 `|` 或换行的枚举表。这类寄存器不影响附件的关联；导入向导在其余寄存器都能读取时仍会把该文件关联到连接卡。

真正的格式错误不会被略过：寄存器不是对象、名称为空、区域或类型未知、地址不是整数或超出范围、`address_base` 不是 0 或 1、`byte_order`、`word_order`、`access` 取值无效、`scale` 为 0 或不是有限数、`write_min` 大于 `write_max`、输入寄存器和离散输入的 `access` 不是 `R`、枚举表缺失或无效、字段的 JSON 类型不对。读取附件时整个文件失败并指出出错的寄存器，预览中则逐行列为异常。只读取版本 2。

## 连接卡附件

串口、TCP、UDP 和 MQTT 卡片的 `properties.modbusMapFile` 指向标准点表，相对路径以工程目录为基准。多目标 TCP 客户端可在 `tcpTargets[].modbusMapFile` 指定各设备的文件，留空继承卡片设置。导入向导会预览所选端点的附件，另存标准点表或导入所选 JSON 点时会关联该文件。导出应用将附件复制到 `assets/`。

在控件的“接收与绑定”中选择 Modbus 来源后，可按点名、标识或地址搜索“点表信号”。选点写入实际绑定字段及 `mbMapKey`。主站合并同一区域的读取时，按 `device.maxGapRegisters` 限制未请求的地址个数，0 表示只合并连续或重叠的读取。线圈与离散输入按位地址计数。

从站卡片的“按点表初始化从站”设置站号、四区起始地址和数量，并将工程量默认值换算为启动寄存器字。每区最多 10000 个地址，同一寄存器内的多个位默认值合并为一个字。寄存器表在点的起始地址显示点名、工程量及单位，多字点的任一寄存器改变都会刷新显示。

## 从寄存器表导入

核心接口 `ModbusTable::parse` 接收 CSV 或剪贴板 TSV 的字节，自动识别 UTF-8、UTF-8 BOM 和 GBK。逗号、分号和制表符均可作为分隔符。双引号内可以包含换行或分隔符，连续两个双引号表示文字中的一个双引号。`XlsxReader` 按工作簿顺序列出工作表，`ModbusTable::load` 可按从 0 开始的序号导入其中一张。公式单元格读取工作簿保存的计算结果。

前 10 个非空行内，首个含至少两个已知列名的行用作表头。名称和地址为必需列。若只有英文 `Offset` 可作地址列，则按地址读取。若已有 `Address` 或 `Reg` 列，`Offset` 表示工程量偏移。无表头或自定义表头可通过 `ModbusTableOptions.columns` 和 `firstDataRow` 指定从 0 开始的列号与数据起始行。

| 输入地址 | Auto 模式预览 |
| --- | --- |
| `40001`、`400101` | HR 0、HR 100 |
| `30002`、`00005`、`10003` | IR 1、CO 4、DI 2 |
| `465536` | HR 65535 |
| `0x0064`、`0064H`、`HR100` | HR 100 |
| `4x0100` | HR 99（4x 表区内的第 100 个寄存器） |
| `40011.2`、`HR10.2`、`10:2`、`10.bit2` | HR 10.2 |

选用 `ZeroBased` 或 `OneBased` 可将十进制地址统一按从 0 或从 1 开始的偏移读取。`Modicon` 用地址首位选择表区，其余数字从 1 开始。倍率列为除数时选 `Divide`，导入后将倒数保存到 `scale`。`Enum` 列支持 `0=停机; 1=运行` 或 `0:OFF, 1:ON`。标准 CSV 带 UTF-8 BOM，使用十六进制线上地址，首条记录附带设备默认值和共享枚举，可再次导入。

## 与工程同步

`planModbusPointSync` 预览指定连接及子通道内的新增、更新和未变化项。`applyModbusPointSync` 按当前工程重新比对后一次应用，依次匹配 `binding.mbMapKey`、工程点名称和区域/地址/位号。更新沿用已有的工程点名称，控件、报警表达式和联动规则继续引用该名称。新点若与其他连接或参数重名，会追加数字后缀。表中缺少的旧点继续保留。

`extractModbusMapFromProject` 从所选路由提取设备点、有效寄存器序、采集周期和实际引用的工程枚举。设备厂商及建议合并间隔属于源点表元数据。提取的路由含多个从站地址时会报告错误。

同步产生的绑定使用 UIDP 1.4。整寄存器先换算工程量，再运行绑定的 `expression`。按钮、输入框和联动规则通过 `mbWritePoint` 写入时，按 `(工程量 - mbOffset) / mbScale` 还原原始值。整数按最接近的整数取整，恰好半个单位时向远离 0 的方向取整，结果越界时返回错误。示例中写入 25.3 °C 后，从站的 HR 10 保存 653，FC16 的寄存器数量为 1。
