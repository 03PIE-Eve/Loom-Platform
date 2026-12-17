# Loom Platform

通用服务的 C++17 实现与独立验收工程。五个服务分别生成静态库，由装配方在同一 Kernel 中登记 Runtime。工具桥默认关闭。当前交付范围是服务协作与生命周期测试，工作台原生安装包和审批界面留在后续阶段。见[设计记录](DESIGN.md)。

## 构建

先按 [Loom-Platform-Contracts](https://github.com/03PIE-Eve/Loom-Platform-Contracts) 的说明安装 1.0.0 契约。只从安装目录获取 Loom::Contracts。使用 CMake 3.21 以上版本。默认存储目标需要 SQLite 3.24 以上开发库，可用 `-DLOOM_BUILD_STORAGE=OFF` 关闭。

Windows 使用与 PluginRuntime SDK 0.5.0 匹配的 MSVC x64、动态 CRT 和单配置构建。将 SDK 的 bin 目录加入 PATH。PowerShell 示例使用已安装的两个前缀。

```powershell
cmake -S . -B build/base -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$env:LOOM_CONTRACTS;$env:PLUGIN_RUNTIME_WORKBENCH_SDK"
cmake --build build/base
ctest --test-dir build/base --output-on-failure
```

Linux 便携测试使用同一版 Loom 的公开头和静态 Core。以下命令假定三个仓库同级，契约安装到其 out 目录。配置时另加 `-DLOOM_BUILD_AI_BRIDGE=ON` 可验证结构化工具适配，无需模型、网络或 AI 仓库。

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
| Loom::Permission | 装配方保留 approve 和 revoke，只登记 runtime | 未核销批准失效，目录和调用者等待 |
| Loom::Capability | 目录依赖审批。单独的发布实例连接业务 Endpoint 和目录 | 发布者退出即撤回相应能力，业务本身继续运行 |
| Loom::Task | 仅 Tracked 发布者绑定任务服务 | 相应发布者等待，Direct 仍可调用 |
| Loom::Observability | 独立子实例订阅目录，保存最近 512 个阶段 | 目录、业务、在途调用和其他订阅者不换代 |
| Loom::Storage | 装配者将运行定义绑定至稳定命名空间 | 重开数据库并重新绑定后按修订读取 |
| Loom::AiBridge | [工具桥](include/loom_platform/ai_bridge.hpp)按发布修订解析结构化调用 | 仅工具消费者等待 |

## 业务接入

1. 普通业务发布 Endpoint。用 RealmMap 隔离业务入口，只把该映射交给业务和相应的 publicationPlugin。每项能力单独发布，便于独立退役。
2. 调用者用当前 Context 调用 prepare，可信审批方展示主体、能力、影响、权限和精确参数。用户同意后调用 approve。工具选择只包含名称和字段，授权号由可信端另行传递。
3. 通过 ServiceRef::invoke 调用 call。目录按当前发布与实际主体重新核对请求。一次批准核销后，即使业务失败也不能重用。业务持有输出直至工作完成，调用者只在成功后读取 Receipt。
4. 受管任务用操作号查询进度及申请取消。只有业务确认取消才能进入 Cancelled，已成功提交的副作用仍按成功处理。发布者或调用者退役后丢弃迟到输出。

## 边界与验证

同进程服务面向可信插件。批准约束经过目录的调用。每个权限工厂一次只能激活一份，最多保留 1,024 条未核销授权，关闭审批页面时应撤销未使用的批准。任务上限 512 条，满时先回收已结束项。阶段记录不承担持久审计。

存储为同步短事务，单批最多 64 个键、1 MiB 数据。新运行定义必须显式绑定。替换中的候选不能提前访问在线目录和数据。业务代码应在候选提交后重新装配发布者。

[服务回归](tests/services.cpp)包含停用与重挂、审批范围、协作取消和工具桥。重点检查 platform.optional 和 platform.observation 的运行代次及真实调用结果。[存储回归](tests/storage.cpp)检查事务回滚、命名空间和重启重开。
