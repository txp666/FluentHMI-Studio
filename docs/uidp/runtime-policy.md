# UIDP 1.6：交付策略、权限审计与多轴曲线

[使用手册](../guide.zh.md) · [UIDP 工程格式](../uidp-format.md) · [取值与曲线](data.md)

## 能力声明（`requiredFeatures`）

工程使用 UIDP 1.6 新增能力时，Studio 自动保存为 `"version": "1.6"` 并写入顶层 `requiredFeatures` 字符串数组；加载器按能力名校验兼容性，未知能力会拒绝打开：

| 能力标识 | 触发条件 |
| --- | --- |
| `runtime.accessControl.v1` | `runtimePolicy.accessControl.enabled` 为 `true`，或 `runtimePolicy.kiosk` 启用了 `fullscreen` / `requirePinToExit` / `lockExternalProjectArg`，或 `runtimePolicy.deployment` 启用了 `autoStartDataRecorder` / `autoArmFaultRecorder`，或任一控件设置了非空 `requiredRole` |
| `chart.multiAxis.v1` | `RealtimeChart` 的 `yAxisLayout` 为 `"左右双轴"` / `"独立分栏"`，或有效曲线范围内（`0`..`curveCount-1`）任一曲线 `_curve_N_yAxis` 为 `"右轴"` |
| `chart.xyPlot.v1` | `RealtimeChart` 的 `plotMode` 为 `"X-Y 轨迹"` |

## 运行时交付与权限策略（`runtimePolicy`）

顶层可选对象 `runtimePolicy` 在 Studio「项目 → 交付与权限策略」中配置，包含三组子项（全为默认值时保存时自动省略）：

```json
{
  "version": "1.6",
  "requiredFeatures": ["runtime.accessControl.v1"],
  "runtimePolicy": {
    "accessControl": {
      "enabled": true,
      "defaultRole": "observer",
      "autoLockMinutes": 5,
      "lockConnectionConfig": true,
      "rolePins": {
        "engineer": {"algorithm": "pbkdf2-sha256", "salt": "<hex>", "hash": "<hex>", "iterations": 100000}
      }
    },
    "kiosk": {
      "fullscreen": false,
      "requirePinToExit": false,
      "lockExternalProjectArg": false,
      "singleInstance": true
    },
    "deployment": {
      "deploymentId": "line-a-station-01",
      "persistLocalEndpoints": true,
      "autoStartDataRecorder": false,
      "autoArmFaultRecorder": false
    }
  }
}
```

- **`accessControl`**：`enabled` 启用角色控制；`defaultRole` 仅允许 `observer` 或 `operator`（默认 `operator`）；`autoLockMinutes` 为无操作自动回退分钟数（`0`–`480`，`0` 表示不自动锁定）；`lockConnectionConfig` 限制非工程师修改连接卡片参数；`rolePins` 仅保存标准 RFC 2898 PBKDF2-HMAC-SHA256（`"algorithm": "pbkdf2-sha256"`、`"salt"`、`"hash"`、`"iterations"` 范围 `10000`–`1000000`，默认 `100000`）加盐摘要，禁止任何明文 PIN/密码/密钥字段。
- **控件权限 `requiredRole`**：支持命令下发或参数写入的控件（含 `PushButton`、`LineEdit`、`ComboBox`、`ToggleSwitch`、`Slider`、`SpinBox`、`DataSendCard`）可设置 `requiredRole`（留空 / `operator` / `engineer` / `admin`）。权限校验与下发结果记入本机审计日志；联动规则（`AutomationEngine`）在后台自动执行，不受前台锁屏阻断并标记来源为 `Automation`。
- **`kiosk`**：控制独立运行器的全屏启动（`fullscreen`）、退出需工程师 PIN（`requirePinToExit`，开启时要求同时启用 `accessControl.enabled` 且配置至少一个 `engineer` 或 `admin` PIN）、忽略命令行外部 `.uidp` 参数（`lockExternalProjectArg`）以及单实例保护（`singleInstance`）。
- **`deployment`**：导出独立应用时随包生成 `deployment.json`（及可选 `defaults/recipes.json` 等种子文件）；`deploymentId` 作为本机数据与覆盖配置隔离标识；`persistLocalEndpoints` 允许现场持久化连接参数覆盖（自动剥离密码字段）；`autoStartDataRecorder` 与 `autoArmFaultRecorder` 控制运行器启动后自动开始记录或布防故障录波。导出运行器支持 `--check-runtime` 执行无头完整运行时装配自检。

## `RealtimeChart` 多轴、分栏与 X-Y 轨迹

- **`plotMode`**：`"时序曲线"`（默认）或 `"X-Y 轨迹"`。
- **`yAxisLayout`**（时序曲线模式）：`"单轴"`（默认）、`"左右双轴"` 或 `"独立分栏"`。在 `"左右双轴"` 模式下，各曲线通过 `_curve_N_yAxis`（设计器属性 `curveYAxis`）指定 `"左轴"`（默认）或 `"右轴"`。历史回看与故障录波波形也支持在运行时切换单轴 / 独立分栏。
- **X-Y 轨迹与合格包络**：`plotMode` 为 `"X-Y 轨迹"` 时，以曲线 0 作为 X 轴、其余曲线作为 Y 轴按样本对绘制轨迹；启用 `xyEnvelopeEnabled` 后，按 `xyEnvelopeXMin`、`xyEnvelopeXMax`、`xyEnvelopeYMin`、`xyEnvelopeYMax` 绘制合格包络框并实时判定合格 / 越界。
