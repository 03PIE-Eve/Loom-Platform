/** @file failure.cpp
 * @brief 仅在测试目录链接。保证候选经过正确的协商与状态恢复后，因业务激活失败回退。
 */
#include <loom_platform/plugins.hpp>

namespace loom::platform {
/** @brief 声明与真实端口相同，不注册监听。 */
Plugin tracePlugin(std::shared_ptr<TraceBuffer>)
{
    return {[](pr::Context) {
        return pr::failedTask(pr::makeError(pr::ErrorCode::ActivationFailed, "fixture activation rejected"));
    }, {}, {pr::ServiceOutput::of<Traces>(traceKey)}};
}
} // namespace loom::platform
