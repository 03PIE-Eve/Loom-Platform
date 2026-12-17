/** @file ai_bridge.hpp
 * @brief 可选结构化工具桥。模型只提交工具名和参数，授权编号单独由可信调用方传递。
 */
#pragma once
#include <loom_platform/contracts.hpp>

namespace loom::platform {
inline const pr::ServiceKey bridgeKey{"loom.ai.capabilityBridge", 1};

/** @brief 工具名绑定能力发布修订，输出参数声明为 JSON Schema。 */
struct Tool {
    std::string name, description, parameters;
};

/** @brief 仅包含模型可选择的字段，不携带主体、权限或审批端。 */
struct Selection {
    std::string name;
    Fields arguments;
};

/** @brief 工具发现、审阅与执行分离。调用者为真实的上层适配插件。 */
struct ToolBridge {
    /** @brief 退役时由 Core 释放。 */
    virtual ~ToolBridge() = default;
    /** @brief 从当前已发布能力生成结构化调用参数。 */
    virtual pr::Result<std::vector<Tool>> tools() const = 0;
    /** @brief 将模型选择转换成待批准的普通业务动作。 */
    virtual pr::Result<Proposal> review(const pr::Context& actor, Selection selected) const = 0;
    /** @brief 通过 ServiceRef::invoke 执行，按原调用者核销授权。 */
    virtual pr::Task<void> invoke(pr::Context actor, Selection selected, pr::OperationId grant,
                                  std::shared_ptr<Receipt> receipt) = 0;
};

/** @brief 工具桥仅依赖能力服务，基础平台和业务均无需链接本模块。 */
pr::Runtime bridgePlugin();
} // namespace loom::platform
