# 岩相古地理 VDB 本地联调

本目录提供持久化的 VDB 测试服务、工作站代理模拟器、场景发起方、独立接收方和合成数据。业务端使用项目的 C++ 数据服务、SQLite 工区、工作站 SDK 和后台进程。两个测试服务都监听 IPv4 回环地址。运行这套环境只需要测试构建、Qt 运行库和 Python 3.10 或更高版本的标准库。

## 启动本地窗口

在已经配置好 Qt 和 MSVC 的 Windows 开发终端，从仓库根目录运行以下命令。第二个参数指定持久化目录，工区、模拟平台、服务启动记录都保存在其中。再次打开可继续查看之前的工作。

```powershell
.\build.ps1 -Vdb -BuildDirectory .\build-vdb
python -B tests/vdb_simulator/open_window.py --build .\build-vdb --directory "$env:LOCALAPPDATA\PaleoVdbLocalDemo"
```

本地入口打开数据底座主窗口，并从工具栏进入当前工区的“VDB 联调”。将 `--project <已有工区目录>` 加到上面的 Python 命令可直接打开现有数据库。只有默认的演示工区走样本准备流程。

本地工作站使用单独构建的 `paleo_vdb_local_agent`，模拟取票地址为 `http://127.0.0.1:19876/getTicket`，模拟业务前缀为 `http://127.0.0.1:19877/vdb/sim`。登记软件为 `paleo-vdb-fixture`，版本为 `1.0.0`。项目为 `sim-project`，侧钻井筒演示绑定为 `sim-side-strata`。示例不需要 CEC 账号、VPN、手机验证码或现场证书。

在窗口内核验当前工区后，选择下载方向、批次 `sim-package-1`、数据集 `sim-strata`、对象类型 `wellbore` 和对象 `SYN-01-SIDE`。将该对象关联到已声明的 `SYN-01 / SIDE-1` 井筒。接收完成后，打开对应修订可以查询和修改顶深。确认回传时使用新的稳定成果编号；界面和后台分别保存冻结修订号、转换状态和接收方核对结果。

## 可复验的数据

模拟平台按两份原始工作表配置了 21 个可下载数据集、18 个可场景推送数据集及 19 个可回传数据集。共有 23 份合成输入，下面的四份沿用最初的井筒、曲线和地震测试。全组验收另有带厚度和垂深的井分层资源，保持原四份测试数据的文件和编号稳定。

| 合成资源 | 数据集 | 文件和可核对的值 |
|---|---|---|
| `90071992547409931` | 井分层 `VDB_3` | JSON 内含同井两个井筒。MAIN 顶底深 100.25、108.75 m；SIDE-1 为 140.5、155 m。 |
| `90071992547409932` | 测井曲线 `VDB_5` | LAS 2.0 原件，含显式单位、文件声明的空值及合法负数。 |
| `90071992547409933` | 三维地震体 `VDB_2067` | SEG-Y 原件，2 × 2 道，每道 4 个 IEEE 浮点样点。 |
| `90071992547409934` | 井分层 `VDB_3` | 单独向 SIDE-1 推送的水平分层测试资源。接收后冻结顶深 141.25 m，再编辑为 142.75 m。接收方应读到 141.25 m。 |

资源 ID、转换日志 ID、文件 ID、场景批次和上传包 ID 各自有独立字段。合成资源 ID 均超过 JavaScript 可精确表示的整数范围，在线路上使用字符串。

## 运行验收

全组验收先按工作站手册模拟一次凭据下发。新启动的本机代理最初返回 `Credential not found`。测试通过 `/save` 下发与本次模拟平台匹配的临时合成授权，再核对 `/getTicket` 返回的软件、版本及完整服务前缀。`helper-bootstrap.json` 保留步骤结果。测试使用每次新生成的合成票据，正式程序的授权仍由现场平台或中软提供。

从仓库根目录运行逐组验收。两端服务自动选择本机空闲端口。带 `--output` 的命令要求一个新目录，以保留完整的工区数据库、模拟平台、命名输入和独立接收端下载的成果；在多配置构建中把两个程序路径换为配置子目录里的实际文件。

```powershell
python -B tests/vdb_simulator/all_groups.py --driver build-vdb/vdb_group_acceptance.exe --agent build-vdb/paleo_vdb_local_agent.exe --output "$env:TEMP\VdbAllGroups01"
```

`逐组验收.csv` 列出全部 25 组。`逐字段样本覆盖.csv` 标出每个原表字段在本次输入中是否有可比的值。场景推送前后的软件端资源可见性记录在 `scene.json`。用 `workstation.json`、`receiver.json` 和 `workstation-readback.json` 可以对齐冻结修订、接收文件及再次重开工作站后读出的作业回执。`results.json` 汇总逐组证据。接收端通过平台查到的文件 ID 下载，逐字段比对 JSON 的数值、类型和行序，并逐字节比对 LAS 与 SEG-Y。另有单井筒用例验证人工编辑后冻结和提交应答丢失。

自动测试 `vdb_attachment_field_matrix` 会运行 SDK 的字段清单导出示例，与原工作表独立转录的 178 行逐项核对三个方向。已有的字段清单文件也可用 `python -B tests/vdb_simulator/group_expectations.py <清单.csv>` 单独核对。

VDB_17、VDB_308 和 VDB_314 从已有平台资源走下载。VDB_17 同时验证成果回传。VDB_308 和 VDB_314 的上传方向分别在工作站和模拟平台验证拒绝。钻井基础、单井相证据、沉积相和交换绑定按各自本地用途验证；其独立传输的阻断依据保存在逐组记录中。JSON 记录数组与日期表现是这个本地模拟登记的约定。

```powershell
python -B tests/vdb_simulator/test_protocol.py -v
ctest --test-dir build-vdb -R vdb --output-on-failure
```

若需要持久保存业务验收的项目库、模拟服务端库和独立接收回执，可直接运行下面的命令。输出目录应为新目录。构建系统把可执行文件放入子目录时，将参数换为实际生成路径。端口 0 会为该次验收分配空闲的本地端口。

```powershell
python -B tests/vdb_simulator/acceptance.py --agent build-vdb/paleo_vdb_local_agent.exe --driver build-vdb/vdb_simulator_e2e.exe --helper-port 0 --port 0 --output "$env:TEMP\VdbAcceptance01"
```

场景端先取得合成平台身份，再按 §4.23 推送侧钻井筒资源，通过 §4.24 核对批次成员。工作站轮询授权目录和资源列表、申请转换、取得日志与文件 ID、下载文件并写入工区。模拟服务在首次 §4.7 提交已持久化后截断响应。测试重启工作站，用模拟平台的独立受理记录对账，经过 §4.10 确认转换。另一个接收端用 §4.16–4.18 和 §4.12 读取实际回传的文件，核对井、井筒、顶底深和完整 SHA-256。最终还检查只有一份平台提交，以及本地后续修订仍可读取。

## 附件协议采用范围

- 测试软件使用 §4.3、§4.7–4.15、§4.25–4.26 中本工作流需要的授权、文件、日志、批次和人员接口。普通上传的部件名是 `fileContent`；§4.10 请求为日志 ID 裸数组；§4.7 的 `fileIds` 是字符串。所有结构化成果也以文件传输。
- 模拟部署对 §4.14 选用整数尺寸、`partData` 文件部件及 1 起始片号。小文件可以显式执行分片协议测试以快速覆盖重启、查询已有片、拒绝冲突分片和合并。大文件工作站验收另以超过 4 GiB 的数据流测试完整摘要与偏移。以上是本地测试配置。现场启用条件见附件审阅表。
- §4.23 表与图对 `dataSource` 和 `dtoList` 的类型有分歧。模拟场景明确选用图示的字符串来源与资源数组，成功响应为布尔值。模拟场景批次预先约定为 `sim-scene-batch-1`。出站步骤不会用上传包或转换日志猜测场景批次。
- 重新启动模拟服务会更新模拟 Ticket，原件、分片、受理记录和转换状态保存到同一目录。验收用的“丢首次提交应答”仅对指定测试进程启用。使用 `--wait-for-scene` 可从未推送的初始状态开始。

实施与条款分别见[集成工程实施计划](../../docs/vdb-integration-plan.md)和[附件审阅及文件交换验收依据](../../docs/vdb-exchange-contract.md)。
