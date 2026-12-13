# StepLens-1205-107：#342/#343 留下的那根支撑贴合诊断

状态：**未验证**；非上机；非已校准；非产品验收。本单**未实施修复**。

## 目的

106（`e20f552`）去掉近底短柱后，#342/#343 仍失败，迹中为「网格驱动贴合失败」、`support-count=1`。
本单仅在独立诊断分支加临时 stderr，打印留下的未抑制支撑顶面到补偿实体表面的采样距离。

## 对象与约束

- 基线：`e20f552110af2163768f7d17ef7a249b661e1b22`；诊断头：`cb77c0e45b9dbf87b47645011f7dbfaa9bfef23a`（draft PR 59）
- 测例 `#342` / `#343`；夹具仍为 `twoPadOverhangLocalMm(6.0, 4.0)`
- 不改 PR 57；不削弱断言；不改产品判定；CI 失败后不自动追加修复

## 距离定义

与 `SupportCheck` 网格驱动贴合闸相同：支撑顶面四角 + 中心共 5 点，经 `BRepExtrema_DistShapeShape(顶点, 补偿实体)`。

## windows-build 实测（run 49080947477，头 cb77c0e）

关键字：`STEPLENS-1205-107-DIAG`。`#342` 与 `#343` 数字一致。

| 字段 | 值 |
|---|---|
| 补偿实体 | `world.min.z=0.29759304`，`world.max.z=9.80324808` |
| `support-count` / `activeUnsuppressed` | `1` / `1` |
| 留下的支撑 | `id=sup-1`，`world.min.z=0`，`world.max.z=5.10125362` |
| dist0..4 | `0.720469946`，`1.03956311`，`1.0395545`，`0.720467154`，`0.880010975` |
| `maxDist` | `1.03956311` |
| `exceedsBand`（相对 `kAttachmentBandMm=0.5`） | `1`（超过） |
| `runMainPathOk` | `0`；`meshDriven=1`；`meshFailed=0` |
| 校核 | `status=6`（FootprintFailed）；消息「网格驱动贴合失败」 |

## 对三个问题的回答（仅据本头数字）

1. **留下的那根顶面在哪**：`world.max.z=5.10125362`（`sup-1`）。
2. **是否超过 0.5 mm**：是；`maxDist=1.03956311`，`exceedsBand=1`。
3. **是否为 8781c33e 上原先顶面约 5.10 的那根（`sup-2`，`world.max.z=5.10125362`）**：是；本头 `world.max.z` 同为 `5.10125362`。106 去掉近底短柱后，该根现编号为 `sup-1`（仅一根未抑制支撑）。

## 测例结果（本头 windows-build）

| 测例 | 结果 |
|---|---|
| #180 `LoadPipeline.OpenWhileReleaseInProgress` | Passed |
| #310 `SlmGateSecondPass.ProgrammaticAdjustThenExportAfterInterference` | Passed |
| #327 `SlmOpenedShapeSliceMainDataFlow.StepBoxYawZeroSlicesCompensationSolidNotOpenedPart` | Passed |
| #342 | Failed（贴合失败） |
| #343 | Failed（贴合失败） |

## 约束回顾

- 不实施修复；不放宽 SupportCheck；不补规则棱柱；不改 #180
- 保持 draft；不合并
