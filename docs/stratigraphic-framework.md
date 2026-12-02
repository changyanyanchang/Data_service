# 地层框架（stratigraphic_framework）

每对相邻的解释界面（Boundary）构成一个完整层段（Interval）。井内层段取本井实际顶底，地震窗取每道的顶底界面。
头文件 `include/paleo_data/stratigraphic_framework.h`；纯算法 `src/flow/stratigraphic_framework.cpp`；
存储与 API `src/flow/stratigraphic_framework_service.cpp`（懒建表 `strat_schemes` / `strat_scheme_revisions` / `strat_result_bindings`，
`ds_meta.stratigraphic_framework_schema=1`，非破坏性，旧工程可读，只读工程不写）。

- 修订不可变（JSON 快照 + sha256），提交需 expected head，回退生成新修订。
- 成果以 interval 和 aggregate=true 登记。提交修订时按各成果使用的井段或地震界面核对几何，受影响的成果标为 `stale`。
- `invalidateSubIntervalResult(id, error)` 将输入变更后的成果单向标为 `stale`，保留原成果 ID、来源、修订及历史内容；重复失效幂等，只读工程拒绝写入。宿主可按不可变版本 ID 重建登记并同步输入失效，不用再次执行地质算法。
- 历史单界面标签只能 `legacy_unresolved`；E12/E3/E4 算法分段不变，`Interval.legacySegment` 仅为引用。
- 地震掩膜覆盖每道的完整顶底（含两端），缺失和倒置道值为 2。旧修订及既有小层成果按原 ID 保留，新的分析仅使用完整层段。

## 由地震层位与时深自动建框架（`buildSeismicStratigraphicFramework`）

`src/flow/seismic_stratigraphy_builder.cpp`。发布一个方案修订并在井上物化 `'地震层位'`、
`'地震小层'` 分层道与 `'地震层位标志层'`（`sheet.generated` / `payload.generated` 记生成者、
方案与修订）。

- 层位顶底顺序：逐对比较同一 inline/crossline 格点上的 |TWT|，多数更深者排后，再做
  拓扑排序；可发射节点之间取平均时间最小者。此前按平均时间排序会被覆盖范围带偏——
  只在隆起区有值的 Tg 平均时间小于 T83–T85，被排到它们之上，单元成了 `T80-Tg`。
  格点按 (inline, crossline) 整数散列取模抽样（全测网约 2 万格；点数不超过该上限时全取，
  抽样共同格点少于 8 个时不据此强行定序），各层位在同一批格点上抽样，声明为秒的
  时间先换算到毫秒；同名资源或同一资源的重复格点先按均值合并，不增加排序票数。
  少数方向占比 ≥10% 的层位对、没有共同格点或深浅持平的层位对进 `report.warnings`。
  中间层位在某口井没有拾取时，依赖它的单元在该井不出现（与此前缺层位的处理一致）。
- 时深归一化：自动识别符号与单位后，先按深度稳定排序、同深（≤1e-4 m）取均值，再
  剔除基准面以上的点和时间随深度回落的点、按深度序贪心保留时间严格递增点。同深均值
  若造成回落，该同深组也会被剔除；时间持平的相邻点不靠剔除伪造可逆校准，严格装配与
  建框架都拒用。剔除点数进 `report.tdPointsDropped` /
  `wellsWithDroppedTdPoints` 与逐井 `warnings`（归一化后不足两点的井也报告），并以
  `payload.timeDepth`（表 id、原始点数、保留点数）随标志层落库。显式逐井优选存在时只用
  该表，失效也不退回另一张表。混排表（5 m 采样曲线里夹着实测点）由此不再静默丢点；
  哪一族点权威仍由解释人员判断。主仓显示/连井/就绪装配前用同一套规则
  （`TimeDepthModel::normalizeCheckshots`），两边对同一张表得到同一条曲线。
- 物化：默认每修订各留一份生成道（旧修订保留）。`refreshMaterializedTracks=true` 时同井
  同方案上一次物化、物化后未被修改的生成道原地刷新到新修订（道与标志层对象 id 不变）；
  同一井的两类生成道与标志层共享深度解释，只要其中一条被修改，该井整套生成道与标志层
  都保留，不形成混合修订。是否被修改按物化时写入 sheet 的 `materializedRevision`（对象修订
  计数）与 `intervalCount` 判定，该字段出现之前物化的道按"修订 == 1 + 行数"判定。已不能
  关联层位的井，未修改的生成道移除，改过的道与标志层保留。

测试：`tests/stratigraphic_framework_tests.cpp`。
