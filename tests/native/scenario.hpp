/** @file scenario.hpp
 * @brief 无 AI 业务包与验收端共享的值和测试控制入口，不暴露上下文或宿主。
 */
#pragma once
#include <loom_platform/contracts.hpp>

namespace plugin_runtime::sample {
using namespace loom::platform;
inline const ServiceKey menuKey{"sample.menu"}, scriptKey{"sample.script"}, gateKey{"sample.gate"};
inline const ServiceKey statisticsKey{"sample.statistics"};
inline constexpr char statsId[] = "document.stats";
inline constexpr char exportId[] = "document.export";

/** @brief 在文件提交前停下，便于确定性地测试取消和桌面退出。 */
struct Gate {
    std::function<void()> finish;
    std::function<bool()> stopping;
    int started = 0;
    int committed = 0;
};

/** @brief 只提供调用计数，不把文档正文带入结果。 */
struct Statistics {
    int calls = 0;
};

/** @brief 两个独立入口均以自己的身份申请和使用授权。 */
struct Client {
    ContextIdentity subject;
    std::function<std::optional<Value>(const std::string&)> read;
    std::function<Result<void>(const std::vector<Mutation>&)> commit;
    std::function<Task<void>(Fields, std::shared_ptr<OperationId>)> request;
    std::function<bool(OperationId)> withdraw;
    std::function<Task<void>(Fields, OperationId, std::shared_ptr<Receipt>)> submit;
    std::function<JobSnapshot(OperationId)> inspect;
    std::function<bool(OperationId)> cancel;
};
} // namespace plugin_runtime::sample
