/** @file observability.cpp
 * @brief 有界的进程内追踪插件，不采集业务参数。
 */
#include "loom_platform/plugins.hpp"
#include "internal.hpp"

namespace loom::platform {
Plugin tracePlugin(std::shared_ptr<TraceBuffer> restored)
{
    return {[restored = std::move(restored)](pr::Context context) {
        auto buffer = restored ? restored : std::make_shared<TraceBuffer>();
        auto result = context.provide<Traces>(traceKey, buffer);
        if (!result.hasValue()) return pr::failedTask(result.error());

        // 目录退出时只重建订阅子实例，已记录的阶段仍可查询。
        auto child = context.inject(pr::Runtime([buffer](pr::Context owner) {
            auto ref = owner.consume<Capabilities>(capabilityKey);
            if (!ref.hasValue()) return pr::failedTask(ref.error());
            auto subscribed = detail::query(ref.value(), [&](Capabilities& caps) {
                return caps.observe(owner, [buffer](const TraceRecord& event) { buffer->append(event); });
            });
            return subscribed.hasValue() ? pr::completedTask() : pr::failedTask(subscribed.error());
        }, {pr::ServiceRequirement::of<Capabilities>(capabilityKey)}));
        return child.hasValue() ? pr::completedTask() : pr::failedTask(child.error());
    }, {}, {pr::ServiceOutput::of<Traces>(traceKey)}};
}
} // namespace loom::platform
