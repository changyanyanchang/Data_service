# 便携运行与测试

本仓库是源码仓库，不包含已编译程序或任何预置数据。先按 [README](../README.md) 编译，再使用项目打包脚本部署运行依赖。打包工具参数以脚本的 `param` 定义为准。

Windows 运行目录需要应用程序、Qt DLL、`platforms`/`sqldrivers` 插件以及使用到的 FreeXL/libiconv 运行库。应移动完整运行目录，不能只复制一个 EXE。运行时无需编译器，但开发新 SDK 消费程序仍需匹配的工具链与依赖。

在 MSVC x64 开发终端中，以下命令示意将已构建程序打包到 `dist/PaleoDataService-Windows-x64`。路径换为自己的安装目录；依赖根目录应包含对应的 `include`、`lib` 和 `bin`。

```powershell
.\package-portable.ps1 -BuildDirectory .\build -QtRoot "C:/Qt/6.x/msvc2022_64" -DependencyRoot "C:/deps/runtime"
```

若工具不在当前环境中，可指定 `-CompilerSetup`、`-CMake`、`-Dumpbin`；额外运行库搜索目录通过 `-RuntimeDirectories` 提供。程序和示例的构建输出须匹配同一个 SDK 版本。已有同名打包目录时使用新的 `-PackageName`，脚本不会覆盖该目录。

## 合成演示

### 本地 VDB 工作站

使用独立模拟器 `v1.3.0` 配对构建。在 Windows 开发终端向 `build.ps1` 传入 `-VdbSimulatorRoot <模拟器检出目录>`。使用 CMake 时指定 `-DPDS_BUILD_DEMO=ON -DPDS_BUILD_VDB=ON -DPDS_INSTALL_VDB_SIMULATOR=ON -DPDS_VDB_SIMULATOR_ROOT=<模拟器检出目录>`。可以关闭 `PDS_BUILD_TESTS`。主程序、本地代理、模拟平台模块和模型登记会随构建及安装交付。Windows 运行目录用 `package.ps1` 或 `package-portable.ps1` 部署 Qt 插件及依赖，整体复制后仍可工作。

运行本地平台需要 Python 3.10 或更新版本，首次创建本机证书需要 OpenSSL。可通过 `PALEO_VDB_SIM_PYTHON` 和 `PALEO_VDB_SIM_OPENSSL` 分别指定本机可执行文件的绝对路径。服务使用当前用户的应用数据目录，保存平台状态、端口及本机证书。若网页已用 `open_window.py --web-admin --directory <目录>` 启动，使用 `paleo_data_demo --local-vdb-state <同一目录> --project <工区>` 可让两端共享样本和回执。合成账号和授权用于本机回环服务。

1. 启动 `paleo_data_demo`，打开自己的工区，选“本地 VDB”。首次使用会完成模拟 CEC 登录、代理授权和 HTTPS 核验，后续连接复用同一平台。点击面板上的“在浏览器中打开 VDB 管理界面”，可按 25 组目录选择样本推送给当前模拟平台。推送记录显示平台回执。
2. 点击“核验当前工区”。在“登记与数据集”读取下载或上传授权，选择具体数据集，再点“填入本地模型登记”。工作站会以实时授权目录中的 ID 和编码匹配配套模板，并填入对应方向、文件布局及有依据的转换规则。核对后点“保存工区登记”。
3. 在“平台查询”选取需要的对象，再到“发现与接收”设置包或时间范围，发现资源并推进接收任务。井资料需要确认工区内的井和井筒归属。收件箱可查看来源文件、修订和待核原因。
4. 在“工区成果与冲突”查看已持久化的修订。在“成果回传”填写目标对象、接收者等登记要求，冻结选定修订并推进任务。在网页的“回传成果”刷新，按成果包查看文件、核对 SHA-256、下载接收方读到的原件。接收方实际读回文件后登记回读凭据。关闭工作站面板后，主窗口会刷新当前工区。

自动验收可运行 `ctest --test-dir <构建目录> -R "vdb_installed_exchange_contract|vdb_integrated_host_toolbar|vdb_all_groups_contract" --output-on-failure`。三项分别核查安装目录移位后的既有工区收发、主程序界面操作，以及 25 个数据组的方向与读回。

### 生成普通示例工区

`create_api_demo_project <新的工区目录>` 在指定目录生成数学合成输入和数据库。生成器不会覆盖已有数据库，生成结果不用于真实地质解释，也不提交到仓库。

界面选择该工区后，可以检查井清单、GR/SP 曲线、分层、剖面和切片。若搬移了合成工区，应更新外部来源路径，或直接在新位置重新生成。

## 回归检查

```text
ctest --test-dir build --output-on-failure
```

使用多配置构建器时添加 `-C Release`。GUI 测试在无显示环境中可设置 `QT_QPA_PLATFORM=offscreen`；Windows 如需正确绘制文字，应提供可访问的字体目录。当前 CMake 定义包含解析、事务/重开/编辑、线程一致性、来源校验、地震读取与处理、界面契约等测试目标。

发布运行包前，在新的空目录中解压或复制完整包，隔离开发机路径后运行随包的自检入口。测试输出、临时工区、日志和截图只保存在本地，不纳入源码提交。

## 使用外部资料

1. 在仓库外建立自己的工区。
2. 导入目录时先用“引用原文件”，确认文件状态和待核对项。
3. 对照自有资料检查曲线数量、样点、分层、坐标及时间约定。
4. 对大地震体先读取文件信息和少量单道，再请求有界剖面或切片。
5. 关闭重开，检查记录仍然可读取。

来源文件不会因读取而被改写。数据库备份不自动包含外部文件；搬移工区需要同时保留或重新定位这些来源。不要把导入结果、真实截图或带数据路径的日志提交到代码仓库。
