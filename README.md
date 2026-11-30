# Data Service · 多源数据服务原型

独立的 C++20 数据服务库和 Qt6 桌面演示程序。每个工区使用一个 SQLite 数据库，统一管理单井资料、地震资料、地质图件和来源信息，可通过公开 C++ 接口接入其他应用。

仓库只提供源码、构建脚本、说明和测试生成器。**不包含任何工区数据库、测井文件、地震体、工作簿、图片、报告或导出结果。** 测试中的输入由代码在临时目录生成；使用自己的资料时，请放在仓库外。

## 已实现的范围

- 测井曲线、地层/岩性分层、样品表、井口坐标、测斜、时深关系、岩心照片路径与附件关联。
- CSV/LAS、SpreadsheetML XML、XLS/XLSX、部分 Petrel 文本格式、地震层位文本和图件元信息解析。
- 每文件事务、重复检查、来源追溯、质量标记、人工修改、明确重导入、重开和数据库备份。
- [曲线真窗口、分页和显式旧库升级](docs/curve-windows.md)，按命中小块读取并携带预算/取消。
- [多源地质模型与编码质检标准](docs/multisource-model-quality.md)及[实际资料导入验收](docs/external-import-acceptance.md)。
- 工区工具栏的“成果影响追踪”可按来源或对象查询直接和间接使用它的成果及修订。宿主也可通过 SDK 登记和查询依赖，见[成果修订与影响核查](docs/result-impact.md)。
- [薄元数据变更日志与写入代次保护](docs/model-changes.md)，供宿主事务性维护增量投影。
- 基于 segyio 的有界文件检查、单道、INLINE/XLINE、时间切片和 XY 路径剖面；大地震体始终保持外部路径。
- 原始分辨率的剖面/切片、多点坐标剖面墙、1:1 缩放和原尺寸 PNG 导出；详情见 [高清地震指南](docs/hd-seismic.md)。
- 时间切片支持 IL/XL 范围、分块显示、相邻时间缓存和 1/2/4 线程；可比较旧通道、连续缓冲及 Windows 映射读取，见 [切片性能指南](docs/time-slice-performance.md)。
- 对返回振幅执行去均值、固定增益、AGC、限幅和统计，原文件保持不变。
- 目录导入支持 1～4 个准备线程，界面提供 1/2/4 选项，默认 2 个；数据库按原文件顺序发布。
- 界面展示 C++ 调用代码、返回对象摘要与曲线/剖面图；提供十一个可编译入门案例。

## 三层结构

| 层 | 目录 | 职责 |
|---|---|---|
| 文件解析 | `src/parsers` | 文件转换为普通数据对象及问题列表，不依赖 SQL/UI |
| 数据流转 | `src/flow`、`src/store` | 工区、导入、事务、归井、CRUD、持久化、来源核验 |
| 业务服务 | `src/services`、`src/adapters` | 曲线特征表、多井分层查询、图件查找、按需地震读取 |

`include/paleo_data` 是公开接口；`demo` 只调用服务接口；`tests` 和 `tools/create_api_demo_project.cpp` 生成合成输入。无需依赖完整工作站或 QGIS 界面。

## 编译

需要 C++20 编译器、CMake 3.24 或更高版本、Qt6 Core/Gui/Sql/Widgets、Zlib，以及 Qt SQLite 驱动；构建测试还需 Qt6 Test。可选 Zstd 用于 SF3P 压缩页读取，未提供时只支持未压缩页。Windows 使用与 Qt 匹配的 MSVC x64 工具链。以下为单配置 Ninja 示例，路径应替换为自己的安装位置：

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DPALEO_DEPENDENCY_PREFIX="C:/deps/osgeo4w-native"
cmake --build build --parallel 8
ctest --test-dir build --output-on-failure
cmake --install build --prefix sdk
```

受控前缀使用 OSGeo4W 根目录或 Linux 解包前缀的 usr 目录，须提供 Qt、Zlib、Zstd 和
XLS 依赖（Windows 的 libiconv、Linux 的 FreeXL）。受控构建把 XLS 动态库放到安装树的
bin 目录。使用已安装 SDK 的宿主将该库放在自身可执行文件旁，同时携带同一前缀的运行依赖。
配置会核对 Qt 工具、头文件和库均来自该前缀。安装后的 SDK 可在使用同一前缀的工程中
通过 `find_package(PaleoDataService CONFIG REQUIRED)` 接入。

运行时应能找到 Qt DLL、`platforms` 和 `sqldrivers` 插件。无窗口测试可设置 `QT_QPA_PLATFORM=offscreen`。多配置构建器需要在构建、安装和测试命令中选定 `Release`，程序通常位于 `build/Release`。

Windows 也可在 MSVC x64 开发终端运行 `build.ps1`，通过 `-QtRoot`、`-DependencyRoot` 指定依赖路径；可选 `-CompilerSetup` 指向自己的编译环境初始化脚本。所有路径由调用者提供，不依赖其他工作站仓库。

旧式 `.xls` 读取动态使用 FreeXL。维护的源码在 `vendor/freexl`，Windows 构建说明见其 `NOTICE.txt` 和构建脚本；运行时还需对应的 libiconv 库。`.xlsx` 使用本项目的 ZIP/XML 解析器。这里给出标准 CMake 构建方法，不宣称所有系统或工具链均已验证。

源码可在 Windows x64 Release 环境独立构建并运行合成回归测试；安装后的 SDK 可编译全部十一个入门案例。验证过程不依赖随仓库发布的数据文件。

## 不带真实资料的演示

先在仓库外的新目录生成合成工区，再运行界面：

```powershell
.\build\create_api_demo_project.exe "D:/PaleoDemo/synthetic-project"
.\build\paleo_data_demo.exe --project "D:/PaleoDemo/synthetic-project"
```

生成器使用数学公式产生曲线、小型地震体和相关记录，不会覆盖已有 `data.sqlite`。生成结果只用于程序演示。移动生成工区后，应重新定位外部来源，或在新位置重新生成。

也可以启动 `paleo_data_demo`，新建工区后导入自己的目录。默认“引用原文件”可省去普通资料复制；原文件需保留在可访问位置。“打开工区”只查询已有数据库，不会重新导入输入目录。

## C++ 接入

```cmake
find_package(PaleoDataService CONFIG REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Core)
target_link_libraries(your_application PRIVATE Paleo::paleo_data_service Qt6::Core)
```

配置消费工程时，在 `CMAKE_PREFIX_PATH` 中提供安装后的 SDK 与 Qt 路径。在代码中包含 `paleo_data/service.h`，宿主进程先建立 `QCoreApplication`；已有 `QApplication` 的界面程序不需要再创建一个。

```cpp
#include <paleo_data/service.h>

// 假定已经建立 QCoreApplication，并取得同一工区中的有效 curveId。
paleo::data::DataService service;
std::string error;
if (!service.openProject(projectDirectory, error)) {
    // 把 error 交给调用方处理。
    return;
}
paleo::data::CurveSlice result;
if (service.readCurveSlice(curveId, paleo::data::Missing,
                          paleo::data::Missing, true, result, error)) {
    // result.depths / result.values 是实际数组，可直接计算或绘图。
}
```

`listData` 返回可供选择的资料卡片，`readCurveSlice` 等方法返回实际数据对象。JSON 是可选的导出形式，不是 C++ 调用的必经步骤。每个调用线程使用自己的 `DataService` 实例，不跨线程共享同一实例。

## 阅读顺序

- **VDB 工作站与本地联调。** SDK 0.2 扩展了井、轨迹和地震解释等按值传递的 C++ 对象。升级 0.1 的宿主时，使用配套头文件重新编译并链接。联网收发由可选的 `PDS_BUILD_VDB` 组件提供，工作站协议主版本为 1。字段、格式和验收步骤见[附件交换依据](docs/vdb-exchange-contract.md)和[本地模拟工作站](tests/vdb_simulator/README.md)。

已有独立 VDB 模拟服务检出目录时，在配置本项目的 CMake 命令中加上 `-DPDS_BUILD_VDB=ON -DPDS_BUILD_TESTS=ON -DPDS_VDB_SIMULATOR_ROOT=<模拟器根目录>`。完成构建后，从同一套 Qt 运行环境执行 `ctest --test-dir <构建目录> -R vdb_ --output-on-failure`。不指定模拟器目录时沿用随项目提供的本地测试。使用 `-DPDS_VDB_ENABLE_SCALE_TESTS=ON` 可同时运行超过 4 GiB 的流式传输回归。

本分支的桌面集成包配套独立模拟器 `v1.3.0`。它提供 25 组、178 项合成样本、逐项附件依据和待确认清单，可用同一批文件核对平台与底座对缺字段、错类型及边界值的处理。井头单侧名称可双向补全，原件及来源保留。分层厚度和井斜测点坐标按附件及已登记的基准派生。工作站的“平台查询”页支持项目、工区、对象、用户及坐标系查询。选定的 WKT 随下载请求发送，来源与交付坐标系分别保存在工区。[模拟器规则](https://github.com/changyanyanchang/VDB-simulator/blob/v1.3.0/WORKBOOK_RULES.md) · [模拟器发布页](https://github.com/changyanyanchang/VDB-simulator/releases/tag/v1.3.0)

**从数据底座主程序使用本地 VDB。** 在带本地模拟组件的 `paleo_data_demo` 中打开或创建工区，点击工具栏“本地 VDB”。工作站会启动或复用本机服务、核验代理及 HTTPS 连接，然后打开当前工区的收发面板。点击“在浏览器中打开 VDB 管理界面”可查看 25 组数据的方向授权、推送样本、查看回传成果并下载文件核对。“VDB 联调”继续使用单独的现场代理和配置。构建、打包和首次收件的入口见[便携运行与测试](docs/portable-testing.md#本地-vdb-工作站)。

使用 OpenSSL 和上述独立模拟器运行 `ctest --test-dir <构建目录> -R vdb_cec_panel_ --output-on-failure` 可核验工作站接入。测试在同一个本机服务实例中操作合成 CEC 账号、一次性短信、隧道和代理授权，实际打开 Qt 面板，分别验证开发自签证书与现场证书链。代理始终走本机 HTTP，业务端走经过校验的 HTTPS。桌面准备程序在收到代理凭据并核实井分层双向目录后才创建演示工区；重连时再次核查授权。测试还检查了缺少代理授权、根证书不匹配和代理离线时的界面诊断。CEC 在此模拟客户端可观察的接入状态；厂商 VPN、Windows 路由和真实短信由现场联调验证。

外部靶标的全组用例逐组关闭、重开工区并经独立接收进程核对成果。现场样型用例让两页返回同一份井分层原件，文件有八个层顶，但缺少层底和目标井筒。工作站按已授权的 typeId 发现资源，同一身份且元数据一致的重复行只产生一份收件任务。页面总数变化或同一身份的元数据冲突会保留扫描断点。已封存的原件、SHA-256、转换日志和拒收原因保存在工区收件箱，界面中的“工区内原件”可定位文件。停用模拟平台后重新打开工区，仍可核查原始记录。安装 OpenSSL 后可用这份样型分别验证受信自签测试证书和根证书加下级证书的 HTTPS 连接。

工作站可通过 §4.19 查询目标坐标系，将返回的 WKT 随 §4.9 下载转换请求发送。下载范围固定该选择，收件箱保留资源目录中的来源坐标系和所选 WKT。若返回井头文件显式声明了冲突的坐标系，文件会留在待核区。成果冻结时使用对应修订中保存的文件坐标系。独立靶标的 `vdb_target_crs_contract` 从 UTM 井口样例开始，核对重开后的 Web Mercator 米制坐标，并在平台接收端独立读取回传文件、核对 UTM 控制点。

- [宿主嵌入、资产版本目录与只读会话](docs/workstation-embedding.md)

- [接口与界面演示](docs/api-demo.md)
- [怎样读懂一次 C++ 调用](docs/cpp-reading-guide.md)
- [十一个完整入门案例](examples/getting_started/README.md)
- [SEG-Y 读取与基础处理](docs/segyio-guide.md)
- [多线程与增量导入](docs/import-performance.md)
- [便携运行与测试](docs/portable-testing.md)
- [开发范围与约束](docs/requirements.md)

## 数据解释边界

原始数值与来源信息保留；不把所有负数当成异常。单位、坐标系、深度基准和时深约定不根据数值猜测。未知或冲突的信息进入核对流程。专有文档、媒体和归档文件可能仅登记路径，登记成功不表示已经解析其中的全部内容。

本原型不包含通用 OCR、自动地质解释模型或完整地震处理系统。第三方组件保留各自来源和许可声明，见 [第三方组件说明](THIRD_PARTY_NOTICES.md) 和 `vendor` 中的说明文件。
