# StepLens-1205-108：留下支撑到补偿实体最近点诊断

状态：**未验证**；非上机；非已校准；非产品验收。本单**未实施修复**。

## 目的

107 已确认留下 `sup-1` 顶面 `world.max.z=5.10125362`，五采样距离均 >0.5 mm。
本单只加临时 stderr，打印采样点世界坐标、同一次 `BRepExtrema_DistShapeShape` 的最近点与距离、`dz` 与水平距离，以及 `generateFromCompensationMesh` 朝下簇（含 106 近底跳过标记）。

## 约束

- 起点：`e20f552110af2163768f7d17ef7a249b661e1b22`；诊断头：`ed0754df1ab5ff09c96e2d622bcc60ef6987862c`（draft PR 60）
- 独立诊断分支，不从 `cb77c0e` / `79dd46d` 接着改；不碰 PR 57
- `#342`/`#343` 仍 `twoPadOverhangLocalMm(6.0, 4.0)`；不改 `#180`
- 关键字：`STEPLENS-1205-108-DIAG`
- 保持 draft；不合并；不实施修复

## windows-build 实测（run 49087530091，job 150996380134，头 ed0754d）

CTest：99% tests passed, 2 tests failed out of 345（通过 336？日志写 2 failed；跳过另计）。失败只有 `#342`、`#343`。`clang-format` success。

`#342` 与 `#343` 数字一致。

### 朝下簇（`generateFromCompensationMesh`）

| 簇 | minZ | areaWeightedCz | maxZ | area | triCount | skipNearBottom106 | equalsKnownLeftTop |
|---|---|---|---|---|---|---|---|
| cluster0 | 0.29759304 | 0.548275132 | 0.898053958 | 411.08423 | 1258 | 1（丢掉） | 0 |
| cluster1 | 5.10125362 | 5.97764654 | 6.30011949 | 632.896261 | 61 | 0 | 1（对上） |

`cluster-minZ-vs-knownLeftTopZ=对上`。cluster1 `hasHigherDownTris=1`。

### 留下的支撑 `sup-1`

- `world.min=(26.0556256,16.2572419,0)`，`world.max=(42.0876507,24.2759106,5.10125362)`
- 补偿实体 `world.min.z=0.29759304`，`world.max.z=9.80324808`

| sample | sample xyz | nearest xyz | dist | dz | horiz |
|---|---|---|---|---|---|
| 0 | (26.0556256,16.2572419,5.10125362) | (26.0412858,16.2572463,5.82158085) | 0.720469946 | 0.720327225 | 0.0143398629 |
| 1 | (42.0876507,16.2572419,5.10125362) | (42.0669598,16.2572649,6.1406108) | 1.03956311 | 1.03935718 | 0.0206909415 |
| 2 | (42.0876507,24.2759106,5.10125362) | (42.0669604,24.2759106,6.1406022) | 1.0395545 | 1.03934858 | 0.02069038 |
| 3 | (26.0556256,24.2759106,5.10125362) | (26.0412861,24.2759106,5.82157806) | 0.720467154 | 0.720324439 | 0.0143395456 |
| 4 | (34.0716382,20.2665762,5.10125362) | (34.0541232,20.2665762,5.98109028) | 0.880010975 | 0.879836657 | 0.0175149559 |

`maxDist=1.03956311`，`exceedsBand=1`。

### 仅据本头数字的回答（不猜原因，不提修复）

1. **最近点相对采样点**：五个点的 `dz` 均为正（约 0.72～1.04），`horiz` 约 0.014～0.021；最近点在采样点**上方**，水平偏移远小于竖直差。
2. **竖直差 / 水平距离**：见上表 `dz` / `horiz`。
3. **顶面与簇**：留下支撑顶面 `5.10125362` **等于** `cluster1.minZ`；该簇 `maxZ=6.30011949`、`areaWeightedCz=5.97764654`，`hasHigherDownTris=1`（簇内确有更高朝下三角面）。

## 测例结果（本头 windows-build）

| 测例 | 结果 |
|---|---|
| #180 `LoadPipeline.OpenWhileReleaseInProgress` | Passed 0.05 sec |
| #310 `SlmGateSecondPass.ProgrammaticAdjustThenExportAfterInterference` | Passed 1.22 sec |
| #327 `SlmOpenedShapeSliceMainDataFlow.StepBoxYawZeroSlicesCompensationSolidNotOpenedPart` | Passed 2.64 sec |
| #342 | Failed（网格驱动贴合失败） |
| #343 | Failed（网格驱动贴合失败） |
