# Conversion expressions

Use a transform to scale a device reading, extract a status bit, or evaluate a condition. Save a shared reading as a project data point so displays, charts, and alarms can use it.

[Enter and test a transform](#enter-and-test-a-transform) · [Common expressions](#common-expressions) · [Set decimal places](#set-decimal-places) · [Calculate across points](#calculate-across-points) · [Convert before sending HEX](#convert-before-sending-hex) · [Website guide](https://hmi.modusignal.cn/tutorials/conversion-expressions/?lang=en)

## Enter and test a transform

1. For an incoming record of `temp10=253`, select a numeric display and open **Receiving and binding**. Choose the source, set the parser to **Key-value matching**, and enter the key `temp10`.
2. Enter `value / 10` in **Transform expression**. `value` holds the extracted reading. Any scale and offset from the Modbus point table apply first.
3. Click **Open visual editor** and paste a sample record on the **Read value** tab. Check that `temp10=253` gives `25.3` and `temp10=-45` gives `-4.5`. Use the same method for device points and charts.

[Bind a device reading](../guide.en.md#bind-a-device-reading)

## Common expressions

| Use | Expression | Input → result |
| --- | --- | --- |
| Convert 12-bit ADC counts to volts | `round(value * 3.3 / 4095, 2)` | 2048 → 1.65 |
| Limit a percentage | `clamp(value, 0, 100)` | 120 → 100 |
| Extract bit 1 of an integer status word | `(value >> 1) & 1` | 6 → 1 |
| Test whether a value is in range | `0 < value < 40` | 25 → True |
| Convert a sample period in ms to Hz | `1000 / value if value > 0 else 0` | 20 → 50, 0 → 0 |

Bitwise operators take integers, with bit numbering starting at 0. Expressions support parentheses, comparisons, `and`, `or`, `not`, and the built-in functions `abs`, `min`, `max`, `round`, `clamp`, and `ifelse`.

## Set decimal places

- **Format the reading.** Select a numeric point under **Project data → Data points** and set **Decimal places** to `2`. Project Data Monitor shows `12.30`. A numeric display inherits the setting when both **Display format** and **Decimal places** are **Auto**. You can also set a display’s precision individually. Formulas, alarms, and logs use the full value.
- **Round the value used in calculations.** Enter `round(value, 2)` in the transform to round `12.3456` to `12.35`. Wrap an existing transform in `round`, for example `round(value / 1000, 2)`.

## Calculate across points

Create `inlet_temp` and `outlet_temp` with their respective sources and conversions. Add `delta` as a point with **Computed expression** as its value source.

```text
T["inlet_temp"] - T["outlet_temp"]
```

Enter `25.5` and `20.25` in the expression tester and check for `5.25`. Bind the chart and numeric display to `delta`, and use `T["delta"] > 5` in an alarm condition. If a source value is invalid, inspect its quality and source in Project Data Monitor.

[Project data and alarms](../guide.en.md#project-data-and-alarms)

## Convert before sending HEX

Enter `round(value * 10)` in **Send value conversion** for the HEX numeric field. Here `value` is the input for that field. Select big-endian `uint16` and enter `12.3`. The send preview should show the converted value `123` and field bytes `00 7B`.

Select `uint8` and enter `26` to see the preview report that the converted value `260` is out of range.

[HEX send exercise](../guide.en.md#hex-send-conversions)
