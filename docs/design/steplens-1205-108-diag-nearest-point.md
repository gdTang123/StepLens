# StepLens-1205-108：留下支撑到补偿实体最近点诊断

状态：**未验证**；非上机；非已校准；非产品验收。本单**未实施修复**。

## 目的

107 已确认留下 `sup-1` 顶面 `world.max.z=5.10125362`，五采样距离均 >0.5 mm。
本单只加临时 stderr，打印采样点世界坐标、同一次 `BRepExtrema_DistShapeShape` 的最近点与距离、`dz` 与水平距离，以及 `generateFromCompensationMesh` 朝下簇（含 106 近底跳过标记）。

## 约束

- 起点：`e20f552110af2163768f7d17ef7a249b661e1b22`；独立诊断分支，不从 `cb77c0e` / `79dd46d` 接着改
- 不碰 PR 57；不改 SupportPlan 跳过/高度、SupportCheck 判定、夹具、断言
- `#342`/`#343` 仍 `twoPadOverhangLocalMm(6.0, 4.0)`；不改 `#180`
- 关键字：`STEPLENS-1205-108-DIAG`
- 保持 draft；不合并；不实施修复

## windows-build 实测

（等本诊断头 windows-build 结束后填写；未结束不借用旧头。）
