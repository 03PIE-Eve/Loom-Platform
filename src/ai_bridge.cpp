/** @file ai_bridge.cpp
 * @brief 独立的能力消费者。桥只转换协议，不直接执行任何业务动作。
 */
#include "loom_platform/ai_bridge.hpp"
#include "internal.hpp"
#include <array>

namespace loom::platform {
namespace {
/** @brief 每个发布代使用独立工具名，避免命名冲突或跨代重用旧请求。 */
std::string toolName(const Registration& entry)
{
    return "loom_" + std::to_string(entry.revision.value());
}

/** @brief 字段名由目录限制为 ASCII 标识符，必填列表只包含显式要求的字段。 */
std::string schema(const Schema& fields)
{
    constexpr std::array types{"string", "integer", "number", "boolean"};
    std::string properties, required;
    for (const auto& field : fields) {
        const auto name = "\"" + field.name + "\"";
        const auto* type = types.at(static_cast<std::size_t>(field.type));
        if (!properties.empty()) properties += ',';
        properties += name + ":{\"type\":\"" + type + "\"}";
        if (field.required) {
            if (!required.empty()) required += ',';
            required += name;
        }
    }
    return "{\"type\":\"object\",\"properties\":{" + properties + "},\"required\":[" +
           required + "],\"additionalProperties\":false}";
}

/** @brief 使用新鲜目录快照解析工具名，工具不可用时拒绝。 */
std::string resolve(Capabilities& directory, const std::string& name)
{
    for (const auto& item : directory.list())
        if (name == toolName(item)) return item.descriptor.id;
    return {};
}

/** @brief 转发工具请求时保留原调用者身份和原始参数。 */
class Bridge final : public ToolBridge {
public:
    /** @brief 保存随本代失效的服务引用。 */
    explicit Bridge(pr::ServiceRef<Capabilities> directory) : directory_(directory) {}
    /** @brief 工具说明不含路由对象、权限令牌或内部上下文。 */
    pr::Result<std::vector<Tool>> tools() const override
    {
        return detail::query(directory_, [](Capabilities& directory) {
            std::vector<Tool> result;
            for (const auto& cap : directory.list()) {
                const auto& d = cap.descriptor;
                result.push_back({toolName(cap), d.id + " " + d.description, schema(d.inputSchema)});
            }
            return pr::Result<std::vector<Tool>>::success(std::move(result));
        });
    }
    /** @brief 模型不能指定审批范围或替换当前调用者。 */
    pr::Result<Proposal> review(const pr::Context& actor, Selection selected) const override
    {
        return detail::query(directory_, [&](Capabilities& directory) {
            return directory.prepare(actor, resolve(directory, selected.name), std::move(selected.arguments));
        });
    }
    /** @brief 工具桥整段持有能力调用租约，保留目录中的一次性授权检查。 */
    pr::Task<void> invoke(pr::Context actor, Selection selected, pr::OperationId grant,
                          std::shared_ptr<Receipt> receipt) override
    {
        return directory_.invoke([actor, selected = std::move(selected), grant, receipt](Capabilities& directory) mutable {
            return directory.call(actor, resolve(directory, selected.name), std::move(selected.arguments), grant, receipt);
        });
    }
private:
    pr::ServiceRef<Capabilities> directory_;
};
} // namespace

pr::Runtime bridgePlugin()
{
    return pr::Runtime([](pr::Context ctx) {
        auto caps = ctx.consume<Capabilities>(capabilityKey);
        if (!caps.hasValue()) return pr::failedTask(caps.error());
        auto result = ctx.provide<ToolBridge>(bridgeKey, std::make_shared<Bridge>(caps.value()));
        return result.hasValue() ? pr::completedTask() : pr::failedTask(result.error());
    }, {pr::ServiceRequirement::of<Capabilities>(capabilityKey)}, {pr::ServiceOutput::of<ToolBridge>(bridgeKey)});
}
} // namespace loom::platform
