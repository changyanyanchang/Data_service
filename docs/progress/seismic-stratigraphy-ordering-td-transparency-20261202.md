# 地震层序排序、时深归一化透明与生成道原地刷新

日期：2026-12-02。基线 `abbc489`；主仓工作分支 `codex/paleo-td-horizon-tie-fixes-20261202`。

## 起因

主仓单井综合柱状图上，地震层位 T80 换算到井上的深度与地层单位道的恩平组底相差约
25 m。逐项核对后换算本身无误，但沿 `buildSeismicStratigraphicFramework` 查出三处缺陷：

1. 层位按平均 |TWT| 排序。只在隆起区有值的 Tg 平均时间小于 T83–T85，被排到它们之上，
   方案里出现 `T80-Tg`、`Tg-T83` 而没有 `T85-Tg`，`T80-Tg` 在井上把 T83–T85 整段包住。
2. 时深归一化静默丢点。混排表（5 m 采样曲线里夹着整毫秒实测点）里时间回落的点被
   剔除而无处可查；解析器只检查 MD 递增，时间方向不一致不进复核问题。
3. 重建只增不减。每次重建发布新修订，旧修订的生成道一律保留，同名道随重建次数积累。

## 改动

- `orderHorizonsByColocatedDepth`：逐对比较同一 inline/crossline 格点上的 |TWT|，多数
  更深者排后，再做拓扑排序；可发射节点之间取平均时间最小者。格点按 (inline, crossline)
  的整数散列取模抽样（全测网约 2 万格；点数不超过上限时全取，抽样共同格点少于 8 个时
  不强行建立拓扑边），声明为秒的层位先换算到毫秒。矛盾
  （少数方向 ≥10%）、无共同格点、深浅持平的层位对进 `report.warnings`。
- `TdNormalization`：所用时深表 id、原始点数、保留点数；汇总进 `report.tdPointsDropped`
  / `wellsWithDroppedTdPoints` 与逐井 `warnings`，并以 `payload.timeDepth` 随
  `地震层位标志层` 落库。归一化规则未改。
- `SeismicStratigraphyBuildOptions::refreshMaterializedTracks`（默认 false）：同井同方案
  上一次物化、且物化后未被修改的生成道原地刷新到新修订（道与标志层对象 id 不变），
  清掉未改的重复副本；被修改过的旧道保留并进 `warnings`；已不能关联层位的井，其未
  修改的生成道移除。"是否被修改"按物化时写入 sheet 的 `materializedRevision`（对象修订
  计数）与 `intervalCount` 判定，字段出现之前物化的道按"修订 == 1 + 行数"判定。这是
  `requirements.md` 中"不删除历史修订产物"的显式例外，仅宿主为同一方案重建时选择。
- `time_depth_parser.cpp`：同一井内时间随深度回落的行数计为 `TIME_DEPTH_ORDER_REVIEW`。
- 逐井优选是权威输入：`extractWellTdCurve` 有 preferred id 时只读该表，失效或不可用时
  不回退另一张表。主仓在确认/切换时写入 `correlation_time_depth_preferences_v1`；整来源
  确认与优选在同一事务中提交，单条确认亦同事务，失败整体回滚。已确认的 `negated` 不再
  二次自动取反；同名层位资源按各自单位统一为 ms 后再比较。
- 重复网格点按格点均值合并；同深时深点先取均值再做单调过滤，避免均值造成非严格表。

契约见 [requirements](../requirements.md) 与
[stratigraphic-framework](../stratigraphic-framework.md)。

## 测试

`tests/stratigraphic_framework_tests.cpp` 新增：
`horizonOrderAndTimeDepthTransparency`（均值序错、共同格点序对；剔除点数进报告与
payload；矛盾/无共同点告警；TA/TB/TC 的 MD 与主仓 `TimeDepthModel::normalizeCheckshots`
测试用同一组数值钉住两处等价）、`refreshKeepsUnmodifiedGeneratedIds`（原地刷新保 id、
被修改的道保留、默认口径仍积累、失去时深表后清理）、
`timeDepthBacktracksBecomeReviewIssues`。另补同深均值回落、归一化后不足两点、
显式优选失效不得换表、重复网格点/同名资源和原地刷新回滚用例。主仓以
`tst_dataservice_framework` 原样编译本文件。主仓侧实测见主仓
`docs/progress/time-depth-horizon-tie-fixes-20261202.md`。

## 注意

中间层位在某口井没有拾取时，依赖它的单元在该井不出现（与此前一致）。评估工区里
21 口井原先显示的 `T80-Tg` 是错序的副产物，修正后这些井在 T80–Tg 井段没有地震单元；
跨层位的合并单元需要显式的父单元或尖灭处理，不在本次范围。
