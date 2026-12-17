/** @file observability.cpp
 * @brief 有界的进程内追踪插件，不采集业务参数。
 */
#include "loom_platform/plugins.hpp"
#include "internal.hpp"
#include <deque>

namespace loom::platform {
namespace {
/** @brief 按请求阶段记录最近 512 个事件。 */
class Buffer final : public Traces {
public:
    /** @brief 按事件发生顺序追加，超限时丢弃最老记录。 */
    void append(const TraceRecord& record)
    {
        if (history_.size() >= 512) history_.pop_front();
        history_.push_back(record);
    }
    /** @brief 复制隔离快照，避免暴露内部队列生命周期。 */
    std::vector<TraceRecord> recent() const override
    {
        return {history_.begin(), history_.end()};
    }
private:
    std::deque<TraceRecord> history_;
};
} // namespace

pr::Runtime tracePlugin()
{
    return pr::Runtime([](pr::Context context) {
        auto buffer = std::make_shared<Buffer>();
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
    }, {}, {pr::ServiceOutput::of<Traces>(traceKey)});
}
} // namespace loom::platform
