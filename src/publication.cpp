/** @file publication.cpp
 * @brief 独立发布器连接公开的业务端点和目录，业务包不链接服务实现。
 */
#include "loom_platform/publication.hpp"
#include "internal.hpp"

namespace loom::platform {
pr::Runtime publicationPlugin(pr::ServiceKey endpoint, CapabilityDescriptor descriptor)
{
    std::vector<pr::ServiceRequirement> inputs{pr::ServiceRequirement::of<Endpoint>(endpoint),
                                               pr::ServiceRequirement::of<Capabilities>(capabilityKey)};
    if (descriptor.execution == Execution::Tracked)
        inputs.push_back(pr::ServiceRequirement::of<Tasks>(taskKey));
    return pr::Runtime([endpoint, descriptor = std::move(descriptor)](pr::Context ctx) {
        auto service = ctx.consume<Endpoint>(endpoint);
        if (!service.hasValue()) return pr::failedTask(service.error());
        auto directory = ctx.consume<Capabilities>(capabilityKey);
        if (!directory.hasValue()) return pr::failedTask(directory.error());
        auto result = detail::query(directory.value(), [&](Capabilities& caps) {
            return caps.publish(ctx, descriptor, service.value());
        });
        return result.hasValue() ? pr::completedTask() : pr::failedTask(result.error());
    }, std::move(inputs));
}
} // namespace loom::platform
