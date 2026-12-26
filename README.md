# Loom Platform

五个 C++17 通用服务各自生成一个可安装的 Qt 原生包。装配方也可用同一份定义在 Kernel 内登记 Runtime。平台与测试均可在不下载任何 AI 仓库的条件下运行。见[设计记录](DESIGN.md)。

## 安装 0.2.2 原生服务集

推荐 [Loom 2.2.9](https://github.com/03PIE-Eve/Loom/releases/tag/v2.2.9) Windows x64 工作台（契约 9）。Loom 2.1.0（契约 8）请继续使用 [0.1.0](https://github.com/03PIE-Eve/Loom-Platform/releases/tag/v0.1.0)。不同工作台契约的原生包不能混装。

从[发行页](https://github.com/03PIE-Eve/Loom-Platform/releases/tag/v0.2.2)下载所需的 `.pluginpkg` 和 `SHA256SUMS`，也可以用 GitHub CLI 一次下载五个包。核对摘要后，在扩展管理器中逐个选择本地包。无需解压或安装开发契约。

```powershell
gh release download v0.2.2 -R 03PIE-Eve/Loom-Platform -p '*.pluginpkg' -p SHA256SUMS
Get-FileHash -Algorithm SHA256 .\*.pluginpkg
```

需要调用业务能力时先装 Permission，再装 Capability。带进度和取消的发布者还需要 Task。Storage 和 Observability 按需安装。服务本身不添加业务命令。本次只有 Observability 更新到 0.2.2，其他四项沿用 0.2.0，无需重装。

已加载的 Observability 0.2.0 首次升级后请完全退出再打开工作台。0.2.1 起的兼容版本可经工作台审阅后空闲换版，保留最近 512 条操作阶段，失败恢复也保留。追踪只在本次进程内有效，重开后清空。没有 Capability 时服务仍可查询历史。

## 从源码构建

准备 [Workbench SDK 2.2.0](https://github.com/03PIE-Eve/Loom/releases/tag/sdk-v2.2.0) 和 [Platform Contracts 1.2.0](https://github.com/03PIE-Eve/Loom-Platform-Contracts/releases/tag/v1.2.0)。精确提交见[验证工作流](.github/workflows/verify.yml)。

在匹配的 MSVC x64 PowerShell 中指定安装前缀和静态 SQLite 开发库。使用动态 CRT 编译 SQLite，避免存储包依赖额外 DLL。

```powershell
cmake -S . -B build/native -G Ninja -DCMAKE_BUILD_TYPE=Release -DLOOM_BUILD_NATIVE=ON -DBUILD_TESTING=OFF `
  "-DCMAKE_PREFIX_PATH=$env:LOOM_CONTRACTS;$env:PLUGIN_RUNTIME_WORKBENCH_SDK;$env:PLUGIN_RUNTIME_QT5152_ROOT" `
  "-DSQLite3_INCLUDE_DIR=$env:SQLITE_INCLUDE" "-DSQLite3_LIBRARY=$env:SQLITE_LIB"
cmake --build build/native --target platform_packages
```

本地生成的插件包位于 `build/native/native`。

[Windows 端到端验收](tests/native/verify.ps1)使用包含 Loom、Loom-Platform-Contracts、Loom-Runtime-Logs、Loom-Workspace-Extensions、Loom-Desktop-Ela 的同级源码目录。在匹配的开发终端设置 `PLUGIN_RUNTIME_QT5152_ROOT`，用 PowerShell 7.4 及以上执行 `./tests/native/verify.ps1 -Sources .. -Work ./build/acceptance`。它从固定摘要的上游源码构建 SQLite，单独生成宿主、安装版 SDK、五个服务和五个样例包，用三个预装角色启动隔离的测试工作区。

- 首次启动先编辑普通文档。独立桌面命令和自动化插件以各自身份调用同一导出能力。确认窗口由测试驱动点击，生产实现没有自动批准路径。
- 检验拒绝、撤回、重放、取消、任务进度和阶段关联。撤下五个服务后仍能编辑同一代草稿。关闭追踪、管理器和桌面，已获批准的后台导出继续提交原快照。
- 核对五个服务包的摘要和六个服务接口，确认停用后原引用失效。核对事务回滚和存储重挂时的分区与修订。第二次进程启动后，读回已保存的草稿并重新授权导出。测试包与五个服务包分开保存。

## 便携构建

先按 [Loom-Platform-Contracts](https://github.com/03PIE-Eve/Loom-Platform-Contracts) 的说明安装 1.2.0 契约。只从安装目录获取 Loom::Contracts。使用 CMake 3.21 以上版本。默认存储目标需要 SQLite 3.24 以上开发库，可用 `-DLOOM_BUILD_STORAGE=OFF` 关闭。

Windows 使用与 PluginRuntime SDK 1.0.0 匹配的 MSVC x64、动态 CRT 和单配置构建。将 SDK 的 bin 目录加入 PATH。PowerShell 示例使用已安装的两个前缀。

```powershell
cmake -S . -B build/base -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$env:LOOM_CONTRACTS;$env:PLUGIN_RUNTIME_WORKBENCH_SDK"
cmake --build build/base
ctest --test-dir build/base --output-on-failure
```

Linux 便携测试使用同一版 Loom 的公开头和静态 Core。以下命令假定三个仓库同级，契约安装到其 out 目录。这些测试无需模型或 AI 仓库。

```sh
(cd ../Loom && cmake --preset core-gcc-release && cmake --build --preset core-gcc-release --target plugin_runtime_core)
cmake -S . -B build/base -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$PWD/../Loom-Platform-Contracts/out" \
  -DLOOM_SDK_INCLUDE="$PWD/../Loom/sdk/include" \
  -DLOOM_CORE_ARCHIVE="$PWD/../Loom/build/core-gcc-release/src/core/libplugin_runtime_core.a"
cmake --build build/base --parallel 3
ctest --test-dir build/base --output-on-failure
```

## 装配与退役

[服务工厂](include/loom_platform/plugins.hpp)只对可信装配方开放。业务只需契约头。所有服务调用、进度回报和审批动作在调度器所属线程执行。工作线程可查询取消令牌，结果须投回所属线程。

| 构建目标 | 运行时职责 | 退出影响 |
| --- | --- | --- |
| Loom::Permission | 由装配方注入审阅方式，账本同时提供 Consent 和 Permission | 未核销批准失效，目录和调用者等待 |
| Loom::Capability | 目录依赖审批。Loom::Publication 只连接 Endpoint 和目录 | 发布者退出即撤回相应能力，业务本身继续运行 |
| Loom::Task | 仅 Tracked 发布者绑定任务服务 | 相应发布者等待，Direct 仍可调用 |
| Loom::Observability | 独立子实例订阅目录，保存最近 512 个阶段 | 目录、业务、在途调用和其他订阅者不换代 |
| Loom::Storage | 由工作台来源查询解析模块和插件的稳定命名空间 | 重开数据库并重新绑定后按修订读取 |

## 业务接入

1. 普通业务发布 Endpoint。用 RealmMap 隔离业务入口，只把该映射交给业务和相应的 publicationPlugin。每项能力单独发布，便于独立退役。
2. 调用者用当前 Context 调用 prepare，可信审批方展示主体、能力、影响、权限和精确参数。通过 ServiceRef::invoke 调用 Consent::request，明确同意后取得单次编号。核销前可调用 withdraw 撤回。
3. 通过 ServiceRef::invoke 调用 call。目录按当前发布与实际主体重新核对请求。一次批准核销后，即使业务失败也不能重用。业务持有输出直至工作完成，调用者只在成功后读取 Receipt。
4. 受管任务用操作号查询进度及申请取消。只有业务确认取消才能进入 Cancelled，已成功提交的副作用仍按成功处理。发布者或调用者退役后丢弃迟到输出。

## 边界与验证

同进程服务面向可信插件。批准约束经过目录的调用。每份权限账本最多保留 1,024 条未核销授权。发起者或权限服务退役会使相应批准失效。任务上限 512 条，满时先回收已结束项。阶段记录不承担持久审计。

存储为同步短事务，单批最多 64 个键、1 MiB 数据。原生包在用户工作台数据目录的 `org.loom.platform.storage/records.sqlite` 中，按模块和插件标识划分命名空间。不同工作区内同一插件共享数据。替换中的候选不能提前访问在线目录和数据。业务代码应在候选提交后重新装配发布者。

[服务回归](tests/services.cpp)覆盖审批的晚到答复和跨代失效、在途撤回、协作取消和目录重建。任务表只保留 512 个槽，满载时拒绝新任务。请求取消尚未释放槽，结算后才能复用，旧回调不能改写终态。目录重挂后原业务实例和代次保持，新发布必须重新审批。

[存储回归](tests/storage.cpp)在临时库的真实写事务内请求停用，分别覆盖提交与第二个键冲突后的回滚。事务及服务借用结束后连接关闭，重挂后仅新引用可按原命名空间读回数据。测试进程单独订阅 SQLite 事件，不向产品引入调试接口。

以上四项服务沿用 `recreate`。同一镜像下的退役和重建已经覆盖，跨 DLL 换版尚缺事务连接、任务回执、授权和发布者在不同镜像之间的恢复验证。只允许观测服务按下方条件跨版接管。

业务夹具 [document.stats](tests/native/stats.cpp) 直接统计草稿词数。[document.export](tests/native/export.cpp) 由 Task 管理取消和原子提交。菜单与脚本调用同一端点，业务夹具不随服务发布。AI 适配及第三个调用方的验收由独立的 [Loom-AI-Capability-Bridge](https://github.com/03PIE-Eve/Loom-AI-Capability-Bridge) 维护。

## 空闲换版复验

使用 `verify.yml` 的 Windows 作业。将正式构建制品放到 `release`，按工作流的提交检出 `loom` 和 `contracts`，运行 `./loom/tests/installed_update/verify.ps1 -Project .`。测试预设仅构建观测对照包，不依赖 SQLite。完整的五项原生服务和存储测试仍由原生作业构建。从正式版 0.2.1 更新到待发布的 0.2.2。联装时先生成 513 条事件，再逐条检查换版后的最近 512 条记录。用隔离的 0.2.3 和 0.2.4 分别验证导入和激活失败，两包均不得发布。
