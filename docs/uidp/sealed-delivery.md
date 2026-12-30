# `.uidpk` 加密签封只读运行包与部署公钥钉扎

[使用手册](../guide.zh.md) · [UIDP 工程格式](../uidp-format.md) · [交付与权限策略](runtime-policy.md)

## 概述

`.uidpk`（格式标识 `fhmi.uidpk.v1`）是面向产线与客户现场交付的**自包含、只读、防篡改运行包格式**，底层基于轻量级零外部依赖的 **Monocypher** 密码学原语（Ed25519 + Argon2id + XChaCha20-Poly1305 + BLAKE2b-256）：

- **Studio 禁止编辑与反编译**：`Project::loadForEditing()` 遇到 `.uidpk` 立即拒绝打开，确保现场人员无法反向修改工程或绕过 `runtimePolicy`；
- **内置相对路径资源与外部扩展依赖边界**：导出独立 `.uidpk` 时自动将工程引用的相对路径图片、DBC、Modbus 点表等资源以安全相对路径内嵌进密文载荷，运行时解包至受控临时目录，严格阻断路径穿越（`..`、绝对路径、符号链接、Windows 保留设备名 `CON`/`NUL`/`COM1` 等）。若工程依赖外部 SVG 控件扩展包（`.fhmipack`）或协议插件（`.fhmiplugin`），单文件 `.uidpk` 不会内嵌可执行插件目录，需选择「导出独立应用程序（含 `.uidpk` 加密签封）」将扩展包与插件目录随应用完整打包交付；
- **防篡改与防 DoS**：加载器遵循**先校验头部与体积上限 → 校验部署钉扎公钥 → Ed25519 验签 → Argon2id / XChaCha20-Poly1305 解密 → 精确核对 `"encoding": "raw"` 载荷长度与 32 MiB 上限 → 校验头部与正文 `runtimePolicy` 一致**的严格顺序，任意字段单比特篡改即 Fail-Closed 拒绝。

---

## 三种保护模式（`protection`）

| 模式 ID | 适用场景 | 加密 / 签名机制 | 启动交互 |
| --- | --- | --- | --- |
| `signed` | 内部产线防误改、需完整可审计 | 原生 JSON 载荷（`"encoding": "raw"`）+ **Ed25519** 全信封签名 | 免密启动 |
| `sealed-aead` | 独立应用交付、防逆向与反编译（默认推荐） | **XChaCha20-Poly1305** 认证加密（密钥由 `sealSeed`、公钥与 `headerAad` 经 BLAKE2b-keyed 派生）+ **Ed25519** 签名 | 免密启动 |
| `passphrase-aead` | 高保密交付、需持口令解锁运行 | **Argon2id** 口令派生 + **XChaCha20-Poly1305** 认证加密 + **Ed25519** 签名 | 弹窗或 CLI/环境变量提供口令 |

---

## 信封结构（`fhmi.uidpk.v1`）与安全上限

```json
{
  "format": "fhmi.uidpk.v1",
  "protection": "passphrase-aead",
  "publisher": "ACME Automation",
  "sealedAtUtc": "2026-12-30T08:00:00Z",
  "appName": "BMS 72h Burn-In Bench",
  "runtimePolicy": { "...": "..." },
  "publicKey": "<32-byte Base64>",
  "keyFingerprint": "<16 lowercase hex chars of BLAKE2b-256(publicKey)>",
  "encoding": "raw",
  "uncompressedBytes": 48120,
  "kdf": { "alg": "argon2id", "nbBlocks": 16384, "nbIterations": 3, "salt": "<16-byte Base64>" },
  "aead": { "alg": "xchacha20-poly1305", "nonce": "<24-byte Base64>", "mac": "<16-byte Base64>" },
  "payload": "<Base64 ciphertext or compressed bundle>",
  "signature": "<64-byte Ed25519 signature Base64>"
}
```

- **关联数据（`headerAad`）、载荷编码与签名覆盖范围**：`protection`、`publisher`、`sealedAtUtc`、`appName`、规范化 `runtimePolicy`、`publicKey`、KDF 参数、AEAD 参数、载荷编码（固定 `"encoding": "raw"`，从根源消除解压炸弹与压缩侧信道风险）及 `uncompressedBytes` 全部纳入 `headerAad`（AEAD 关联数据），随后 Ed25519 对 `headerAad || aeadMac || payload` 整体签名。修改 `runtimePolicy`（例如试图关闭 `lockExternalProjectArg`）或任何头部字段均会导致验签失败；且解包后再次比对头部与正文 `runtimePolicy`，彻底杜绝 Split-Brain 策略降级。
- **DoS 与内存安全上限**：
  - 信封总文件大小上限：`48 MiB`（`MaxEnvelopeFileBytes`）；
  - 载荷与内嵌资源总上限：`32 MiB`（`MaxUncompressedPayloadBytes`），固定采用 `"encoding": "raw"` 并在解密前严格校验密文/明文字节长度与 `uncompressedBytes` 完全相等，彻底消除 Zip-Bomb 内存耗尽与压缩侧信道（CRIME）；
  - 单内嵌资源上限：`8 MiB`（`MaxEmbeddedFileBytes`）；
  - Argon2id 参数硬性区间：`nbBlocks ∈ [64, 262144]`（默认 `16384`，即 16 MiB），`nbIterations ∈ [1, 10]`（默认 `3`），阻断恶意 KDF 参数 CPU/内存耗尽攻击；
  - 私钥与派生对称密钥在作用域退出时统一经 `crypto_wipe` 清零。

---

## 发布者签名密钥（`.fhmikey`）与部署公钥钉扎

- **密钥文件（`fhmi.ed25519-key.v1`）**：在 Studio「签封与导出应用」对话框中可生成或加载 `.fhmikey` Ed25519 发布者密钥对；支持使用口令经 Argon2id + XChaCha20-Poly1305 加密保护私钥，在类 Unix 平台上自动收紧文件权限为 `0600`。若未指定固定密钥，每次导出会自动生成一次性临时 Ed25519 密钥。
- **独立应用导出与 `expectedPublicKey` 钉扎**：
  - 选择签封模式导出独立应用时，`ExportService` 仅写入 `project.uidpk`（**绝不写入明文 `project.uidp`**），并自动把本次签封使用的 32 字节 Ed25519 公钥写入同目录 `deployment.json` 的 `"expectedPublicKey"` 字段；
  - `FluentHMIRuntime` 加载内置 `project.uidpk` 前强制核验 `header.publicKey == deployment.json.expectedPublicKey`（常时间 `crypto_verify32`）。即使用户自行签发另一份合法 `.uidpk` 替换 `project.uidpk`，也会被公钥钉扎直接拒绝；
  - 在 macOS 平台上，导出器在重新签名 `.app` 包前按**由内向外（最深路径优先、动态库先于可执行文件）**顺序对内嵌协议插件的 Mach-O 二进制执行 ad-hoc 签名，并保留第三方厂商已签名的 `PCBUSB` 驱动原签名。

---

## 无头校验与 CI 自动化选项

`FluentHMIRuntime` 支持通过命令行参数或环境变量为口令加密运行包提供解锁口令，便于产线无人值守启动及 CI 离线验收：

```bash
# 命令行传入口令执行工程静态自检（--check）或完整运行时装配自检（--check-runtime）
QT_QPA_PLATFORM=offscreen FluentHMIRuntime ./station.uidpk --check --seal-passphrase "YourPassphrase"

# 推荐在 CI/产线脚本中通过环境变量传递，避免口令出现在进程命令行列表中
QT_QPA_PLATFORM=offscreen FHMI_SEAL_PASSPHRASE="YourPassphrase" FluentHMIRuntime ./station.uidpk --check-runtime
```

在无头平台（`--check`、`--check-runtime`、`QT_QPA_PLATFORM=offscreen`/`minimal`）下打开 `passphrase-aead` 运行包但未提供口令、口令错误、签封损坏或公钥钉扎不匹配时，运行器直接向 `stderr` 输出诊断信息并以非零状态码退出。
