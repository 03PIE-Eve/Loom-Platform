/** @file plugins.hpp
 * @brief 供可信装配方注册的 Runtime 工厂。业务插件只依赖服务契约。
 */
#pragma once
#include <loom_platform/contracts.hpp>
#include <filesystem>

namespace loom::platform {
/** @brief 私有审批端口。每个权限插件只允许一个活动实例，不向服务目录发布审批端口。 */
struct PermissionPlugin {
    pr::Runtime runtime;
    std::function<pr::Result<pr::OperationId>(const Proposal&)> approve;
    std::function<bool(pr::OperationId)> revoke;
};

/** @brief 权限服务重装后原有授权失效。 */
PermissionPlugin permissionPlugin();
/** @brief 装配能力路由，使用与 Kernel 相同的调度器完成异步交接。 */
pr::Runtime capabilityPlugin(std::shared_ptr<pr::IScheduler> scheduler);
/** @brief 创建独立发布实例，显式消费业务服务与目录，保护普通业务的生命周期。 */
pr::Runtime publicationPlugin(pr::ServiceKey endpoint, CapabilityDescriptor descriptor);
/** @brief 创建异步任务记录服务。 */
pr::Runtime taskPlugin();
/** @brief 创建有界观测服务。 */
pr::Runtime tracePlugin();
/** @brief 宿主传入专用数据库和稳定命名空间。更换运行定义后需要重新配置绑定。 */
pr::Runtime storagePlugin(std::filesystem::path database, std::map<pr::RuntimeId, std::string> namespaces);
} // namespace loom::platform
