# 外部资料导入实物验收

在本机使用获准的原件，把验收清单和输出保存在代码仓库之外。每次使用新目录。Windows 需要配套 Qt 运行库、SQLite 插件和读取旧版 Excel 的 FreeXL；程序应能在开发终端正常启动。同步构建 `paleo_data_cli`、`external_source_probe` 和 `prepared_import_tests`。

```text
python tests/external_import_acceptance.py --manifest <本地清单.json> --bin <程序目录> --runtime <Qt运行目录> --output <新的验收目录>
```

清单中 `inputs` 是具名来源，每项填写 `path`、原文件完整 `sha256`、预期的 `kind`、`status` 和 `issueCodes` 数组。路径相对于清单所在目录，或使用绝对路径。先独立读取原始文件，并按表头、单位和文件模型设定 `valueChecks` 基准。一条检查含 `name`、只读 `select` 和 `expected` 二维数组。查询可用以来源标识命名的参数（如 `:las`）核实来源归属。多行期望值需写明排序条件。

```json
{
  "inputs": {
    "las": {
      "path": "inputs/control.las",
      "sha256": "<原件的64位十六进制摘要>",
      "kind": "logs",
      "status": "parsed",
      "issueCodes": []
    }
  },
  "valueChecks": [
    {
      "name": "已选输入的曲线名与单位",
      "select": "SELECT c.name,c.unit FROM curves c JOIN log_sets l ON l.id=c.set_id WHERE l.source_id=:las ORDER BY c.id",
      "expected": [["GR", "API"]]
    }
  ]
}
```

程序复制选定的普通文件，使用正式底座导入，然后独立只读打开 SQLite，校验主外键、来源标识、完整摘要、业务属性和质量问题。关闭并重新运行底座，复核相同的值及重复导入计数。对保存了资料但需要单位、深度基准或表头映射的来源，应将实际审查状态和问题数作为验收条件。

可选项目如下。

- 依赖目录表示井号或照片类别的普通输入可设置 `parentLevels`（0 到 3）。程序在独立暂存目录保留原件末级父目录名称，用于验证实际路径归属。
- `rejectedImports` 按来源标签指定 `input` 和 `valueChecks`。例如层位格式不匹配时，检查原生导入返回拒收、原件摘要、诊断码次数和重开后的对象数。重复诊断可在输入中用 `issueCounts` 指定完整计数。
- `segy` 包含外部 SEG-Y 的 `path` 和 `sha256`。大文件按原位引用导入，工区重开后由底座 API 读取首道、三分之一道、中间道和尾道的全部采样，在源文件独立按 IBM32 或 IEEE32 解码并逐样比对。检查范围为固定长度四字节样点；不要求资料提供规则的面元几何。
- `vdbRejected` 包含外部井分层 JSON 的 `path`、`sha256` 和预期 `diagnostic`。程序在独立工区经正式 VDB 收件入口尝试发布，核对当次诊断并重开检查业务对象、修订及回传作业数。此项验证对真实字节的离线拒收，不调用远端业务。
- 每次另行执行 `prepared_import_tests` 验证明确注入的来源冲突与整批回滚。通过的合成反例与真实来源观测分别写入结果。

输出目录含本地资料副本、验收工区和 `summary.json`，仅在数据获得授权的范围内保管。
