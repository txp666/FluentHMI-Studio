# UIDP 1.6：视觉画面、4D 故障视觉取证与 SVG 扩展控件包

[使用手册](../guide.zh.md) · [UIDP 工程格式](../uidp-format.md) · [交付与权限策略](runtime-policy.md) · [示例工程](../../examples/vision-forensics-demo.uidp)

## 能力声明（`requiredFeatures`）

工程使用视觉控件或声明式 SVG 扩展控件包时，Studio 自动保存为 `"version": "1.6"` 并写入对应的 `requiredFeatures` 标识：

| 能力标识 | 触发条件 |
| --- | --- |
| `widget.visionView.v1` | 画布（含容器子控件）包含任意 `VisionView` 控件 |
| `widget.svgPack.v1` | 画布（含容器子控件）包含任意 `<packId>.<WidgetType>` 形式的扩展控件包控件 |

不含上述控件且未使用其他 1.6 特性的工程继续沿用 1.0–1.5 版本，保持向下兼容。

## `VisionView` 视觉画面控件

`VisionView` 用于在工业 HMI 中直接接入 AOI 视觉检测相机、边缘推理节点或本地测试源，并将实时画面与工程数据点（判定结果、条码/SN、置信度、动态 ROI 坐标）叠合显示。

### 支持的视频与图像源（`sourceMode`）

| `sourceMode` 值 | 说明 | `sourceUrl` 示例 |
| --- | --- | --- |
| `本地图像/测试源` | 加载本地静态图或内置工业 AOI 程序化测试帧（640×400），用于离线联调、设计预览与无相机演示 | `sim://inspection`（或相对/绝对图像路径） |
| `HTTP MJPEG` | 连续解析 `multipart/x-mixed-replace` MJPEG 帧流，带指数退避自动重连 | `http://192.168.1.50:8080/stream.mjpg` |
| `HTTP 快照轮询` | 按 `pollIntervalMs`（`100`–`10000` ms，默认 `250` ms）定时拉取 HTTP/HTTPS 单帧图像，单次请求超时 `3000 ms` | `http://192.168.1.50/snapshot.jpg` |
| `WebSocket 帧流` | 内置轻量 RFC 6455 客户端（`ws://`），支持二进制图像帧（JPEG/PNG 等）与文本 JSON Base64 帧（`{"image":"..."}` / `{"frame":"..."}` / `{"data":"..."}` 或 `data:image/...;base64,...`） | `ws://192.168.1.50:9001/frames` |

- **内存与带宽保护**：HTTP MJPEG、HTTP 快照和 WebSocket 帧流（含分片重组与 Base64 解码）均强制施加 `8 MiB` 单帧 / 缓冲上限，超限自动丢弃并断开重连，防止异常源导致 OOM。
- **自检模式安全隔离（`RuntimeMode::SelfCheck`）**：在 `--check`、`--check-runtime`、`--screenshot` 或设计器画布中，`VisionView` 严格禁止发起任何网络套接字/HTTP 连接，仅渲染静态测试预览帧。

### 核心属性与数据点驱动叠加层

| 属性名 | 类型 / 默认值 | 说明 |
| --- | --- | --- |
| `title` | 文本（`"视觉画面"`） | 画面标题，同时作为故障录波视觉关键帧的相机名称 |
| `sourceMode` | 枚举（`"本地图像/测试源"`） | 视频源模式 |
| `sourceUrl` | 文本（`""`） | 流地址、本地图像路径或 `sim://inspection` |
| `pollIntervalMs` | 整数 `100`–`10000`（`250`） | 仅在 `HTTP 快照轮询` 模式下生效 |
| `aspectMode` | `保持比例` / `铺满裁剪` | 图像缩放方式 |
| `verdict` | 文本（可绑定） | 静态或直接绑定的判定结果（`OK` / `PASS` / `1` / `true` = 合格，`NG` / `FAIL` / `2` / `false` = 不合格，`0` / `WAIT` = 待检） |
| `resultPoint` | 工程数据点名 | 实时驱动 OK / NG / 待检徽标及 ROI 边框颜色（优先级高于静态 `verdict`；对 `sim://inspection` 同时同步模拟缺陷视觉表现） |
| `snPoint` | 工程数据点名 | 实时叠加工件条码 / 序列号（SN）胶囊 |
| `scorePoint` | 工程数据点名 | 实时叠加检测置信度数值 |
| `showHud` | 布尔（`true`） | 显示顶部/底部状态与帧率 HUD |
| `showCrosshair` | 布尔（`true`） | 显示 ROI 中心校准十字准星 |
| `roiEnabled` | 布尔（`true`） | 显示感兴趣区域（ROI）检测框 |
| `roiLabel` | 文本（`"ROI-1"`） | ROI 边框角标名称 |
| `roiX` / `roiY` / `roiW` / `roiH` | 浮点 `0.0`–`1.0` | 归一化 ROI 矩形（默认 `0.22 / 0.22 / 0.56 / 0.56`） |
| `roiXPoint` / `roiYPoint` / `roiWPoint` / `roiHPoint` | 工程数据点名 | 运行时动态覆盖归一化 ROI 坐标与宽高 |
| `recordToFault` | 布尔（`true`） | 允许将压缩后的视觉帧与叠加层 JSON 推送到故障录波环形缓冲 |

## 4D 故障视觉取证（`FaultRecorder` + `HistoryStore`）

在原有「波形 + 报警 + 报文 + 操作」三维故障黑匣子基础上，v0.16.0 引入第四维 **视觉关键帧取证**，完整复现故障发生前后的现场画面。

### 环形缓冲与 `-1.0s / 0.0s / +1.0s` 关键帧捕获

- 故障录波配置项 `captureVision`（默认 `true`，可在故障录波界面勾选「同步捕获视觉画面关键帧 (-1s / 0s / +1s)」）开启后，已启用 `recordToFault` 的 `VisionView` 控件会以限频 JPEG + 叠加层元数据（ROI、判定、SN、置信度）写入 `FaultRecorder` 内存环形缓冲。
- 当报警、自定义表达式或手动触发发生（`t = 0.0s`）时，`FaultRecorder` 自动按每个相机选取三组语义关键帧：
  - **`-1.0s`（触发前）**：触发前约 1 秒最近帧，用于确认故障前工位状态；
  - **`0.0s`（触发瞬间）**：触发时刻最近帧，定格 NG / 异常瞬间；
  - **`+1.0s`（触发后）**：触发后约 1 秒帧（若采集提前结束则回退到最后可用帧），用于确认剔除或停机动作结果。

### SQLite `fault_keyframes` 存储与同步回放

关键帧随故障记录原子写入同一 SQLite 数据库的 `fault_keyframes` 表（索引 `idx_fault_keyframes_fault(fault_id, timestamp_ms)`），并在删除故障记录（`HistoryStore::deleteFaultRecord`）时级联清理：

```sql
CREATE TABLE IF NOT EXISTS fault_keyframes (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  fault_id INTEGER NOT NULL,
  camera_id TEXT NOT NULL,
  camera_title TEXT NOT NULL,
  timestamp_ms INTEGER NOT NULL,
  role_tag TEXT NOT NULL,
  width INTEGER NOT NULL,
  height INTEGER NOT NULL,
  jpeg_blob BLOB NOT NULL,
  overlay_json TEXT NOT NULL
);
```

在故障录波回放界面（`FaultRecorderView`）中，包含视觉关键帧的记录会自动展示「现场视觉取证」卡片：拖动波形时间游标时预览图自动高亮并切换到最接近当前游标时刻的标注画面；点击 `-1.0s` / `0.0s` / `+1.0s` 缩略图可直接把波形与事件游标跳转至对应帧时间戳。

### 离线取证包导出（`HistoryStore::exportFaultEvidenceBundle`）

点击回放工具栏「导出取证包...」即可生成自包含、零外部 CDN 依赖的离线审计目录，适合质量追溯、售后排障与合规存档：

```text
<output-dir>/
├── manifest.json                 # version: 1、故障元数据及所有导出文件的字节数与 SHA-256 校验和
├── waveforms.csv                 # 全量工程数据点录波波形 CSV
├── events.csv                    # 报警、收发报文、操作与触发多源事件时间线 CSV
├── report.html                   # 零外部 CDN 的单文件自包含离线 HTML 取证报告（内联 CSS，可直接浏览器打开）
└── keyframes/
    ├── <cameraId>_<roleTag>_<index>.jpg            # 原始未修改 JPEG 证据帧（index 为 0 起算序号）
    ├── <cameraId>_<roleTag>_<index>_annotated.png  # 渲染 ROI/判定/SN/置信度叠加层后的标注图
    └── ...                                         # 按触发前 / 触发瞬间 / 触发后关键帧依次命名
```

`manifest.json` 的 `files` 数组记录了除自身外每一个导出文件（`waveforms.csv`、`events.csv`、`keyframes/*`、`report.html`）的相对路径 `path`、字节数 `bytes` 和小写十六进制 `sha256`，接收方可离线校验文件完整性。

## L1 声明式 SVG 扩展控件包（`.fhmipack`）

FluentHMI Studio 支持零编译、跨平台共享的 **L1 声明式 SVG 控件包**（UTF-8 JSON，扩展名 `.fhmipack`，当前格式版本 `formatVersion: 1`），适合行业客户或团队快速沉淀自有工位设备图元（如环形光源、阻挡器、剔除推杆、定制阀岛等）。

### Manifest Schema（`formatVersion: 1`）

完整示例见 [`examples/widget-packs/smart-vision-station.fhmipack`](../../examples/widget-packs/smart-vision-station.fhmipack)：

```json
{
  "formatVersion": 1,
  "packId": "acme.vision",
  "name": "示例视觉扩展包",
  "nameEn": "Example Vision Pack",
  "version": "1.0.0",
  "author": "Acme Automation",
  "description": "Declarative SVG widget pack",
  "widgets": [
    {
      "type": "RingLight",
      "name": "环形视觉光源",
      "en": "Ring light",
      "group": "equipment",
      "mode": "number",
      "unit": "%",
      "minimum": 0,
      "maximum": 100,
      "value": 82,
      "decimals": 0,
      "size": [150, 140],
      "slots": {
        "glowOpacity": ["level", 0.08, 1.0]
      },
      "svg": "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 150 120\">...</svg>"
    }
  ]
}
```

- **命名规则**：
  - `packId` 必须为至少两段小写标识（正则 `^[a-z][a-z0-9_-]*(\.[a-z][a-z0-9_-]*)+$`，如 `fhmi.vision`、`acme.line1`）。
  - 控件本地名 `type` 为大驼峰（`^[A-Z][A-Za-z0-9]*$`），注册后的全局控件类型为 `<packId>.<Type>`（如 `fhmi.vision.RingLight`）。
- **分组与模式**：
  - `group`：`equipment`、`instrument`、`automotive`、`diy`、`embedded`。
  - `mode`：`number`、`state`（需非空 `states`）、`bits`（需非空 `states`）、`flags`（需非空 `flags`）、`byte`、`word`。
  - `size`：可选 `[width, height]`，两项均不小于 `40`。
  - `slots`：将运行时状态映射到 SVG 模板占位符（如 `{{glowOpacity}}`、`{{reading}}`、`{{accent}}`、`{{body}}`、`{{edge}}`、`{{surface}}`、`{{green}}`、`{{warm}}`、`{{danger}}`）。

### 三层自动发现与优先级

运行器与 Studio 按以下顺序扫描 `widget-packs/*.fhmipack`（后加载的高优先级覆盖同 `packId`）：

1. **用户库（`user`）**：`<AppLocalDataLocation>/widget-packs/`（通过 Studio「控件包管理」导入）。
2. **随包内置（`bundled`）**：运行器同目录 `widget-packs/`（macOS 为 `Contents/Resources/widget-packs/`）。
3. **工程目录（`project`）**：`<工程目录>/widget-packs/`（最高优先级，便于随 Git 仓库团队共享与版本锁定）。

在无头自检模式（`FluentHMIRuntime --check` / `--check-runtime`）下，用户库会被自动隔离，确保仅验证工程目录或导出应用包内自带的扩展包，避免“本机装了包、交付现场缺包”的隐患。

### 严格 SVG 安全校验规则

每个 `.fhmipack` 加载前都会经过 `validatePackSvg` 与结构校验，以下内容一律拒绝加载：

- 单个 `.fhmipack` 文件超过 `4 MiB`，或单个 `svg` / `itemSvg` 超过 `256 KiB` 或超过 `2000` 个 XML 元素；
- 包含 `<!DOCTYPE`、`<!ENTITY`、DTD 声明或自定义实体引用（防御 XXE / Billion Laughs）；
- 根节点不是 `<svg>`，或 XML 语法不合法；
- 包含危险元素：`<script>`、`<foreignObject>`、`<iframe>`、`<object>`、`<embed>`、`<audio>`、`<video>`；
- 包含任意 `on*` 事件属性（如 `onload`、`onclick`、`onerror`）；
- `href`、`xlink:href`、`src`、`style` 中出现 `http:`、`https:`、`javascript:`、`data:`、`file:`、`//`，或 `url(...)` 引用非文档内 `#id` 的外部资源。

### Studio 控件包管理与独立应用自动打包

- **控件包管理**：在 Studio 左侧导航栏点击「控件包管理」，或在左侧控件库（`WidgetPalette`）底部点击「控件包管理...」，即可查看当前全部三层已加载控件包及控件清单，支持**导入 `.fhmipack` 到用户库**、**一键嵌入当前工程 `<工程目录>/widget-packs/`**（推荐团队 Git 协作使用）、**导出官方示例模板**以及**移除用户库包**。
- **缺包无损编辑与严格运行保护**：当工程引用了未安装的 `<packId>.<Type>` 时，Studio 设计器以无损模式打开工程（完整保留原属性与数据绑定），并在「待处理异常」中报告 `widget.missingPack` 诊断；直接运行或导出则会明确提示缺少的 `packId` 并阻止残缺交付。
- **自动随包导出**：执行「导出应用」时，`ExportService` 自动收集工程引用的全部 `packId`，将其 `.fhmipack` 复制到导出产物的 `widget-packs/<packId>.fhmipack`（macOS 为 `Contents/Resources/widget-packs/<packId>.fhmipack`），保证导出的独立应用开箱即用。
