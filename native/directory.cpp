/** @file directory.cpp
 * @brief 使用当前宿主的调度器完成异步派发，不创建另一个队列。
 */
#include <loom_platform/plugins.hpp>
#include <plugin_runtime/qt/scheduler.hpp>

namespace loom::platform {
/** @brief 目录声明和消费同一份宿主调度器服务。 */
Plugin nativePlugin()
{
    using Scheduler = std::shared_ptr<pr::qt::QtScheduler>;
    const pr::ServiceKey key{"qt.scheduler"};
    auto plugin = capabilityPlugin([key](const pr::Context& owner) {
        Scheduler scheduler;
        owner.consume<Scheduler>(key).value().withService([&](const Scheduler& value) { scheduler = value; }).value();
        return scheduler;
    });
    plugin.dependencies.push_back(pr::ServiceRequirement::of<Scheduler>(key));
    return plugin;
}
} // namespace loom::platform
