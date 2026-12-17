/** @file plugins.hpp
 * @brief 可信装配方提供平台依赖。业务插件只使用公开契约。
 */
#pragma once
#include <loom_platform/contracts.hpp>
#include <filesystem>
#include <utility>

namespace loom::platform {
/** @brief 声明和激活共用一个定义。原生工厂在协商阶段只读取声明。 */
struct Plugin {
    pr::Runtime::Activate activate;
    std::vector<pr::ServiceRequirement> dependencies;
    std::vector<pr::ServiceOutput> outputs;

    /** @brief 在便携宿主中装配同一份定义。 */
    pr::Runtime runtime() && { return pr::Runtime(std::move(activate), std::move(dependencies), std::move(outputs)); }
};

using ConsentReply = std::function<void(bool)>;
using Review = std::function<void(const pr::Context&, const pr::Context&, const Proposal&, ConsentReply)>;
/** @brief 审阅器接收服务和请求方上下文，须在所属线程回报选择。仅当前代第一次答复有效。 */
Plugin permissionPlugin(Review review);
/** @brief 在激活时取得与 Kernel 相同的调度器。 */
Plugin capabilityPlugin(std::function<std::shared_ptr<pr::IScheduler>(const pr::Context&)> scheduler);
/** @brief 创建异步任务记录服务。 */
Plugin taskPlugin();
/** @brief 创建有界观测服务。 */
Plugin tracePlugin();

/** @brief 仅在存储实例激活时确定数据库和可信来源解析器。 */
struct StorageOptions {
    std::filesystem::path database;
    std::function<std::optional<std::string>(const pr::Context&)> scope;
};
/** @brief 每次访问按真实上下文重新解析命名空间。 */
Plugin storagePlugin(std::function<StorageOptions(const pr::Context&)> configure);
} // namespace loom::platform
