/** @file internal.hpp
 * @brief 在服务回调边界提取值类型结果，保留 Core 的错误语义。
 */
#pragma once
#include <loom_platform/contracts.hpp>
#include <type_traits>
#include <utility>

namespace loom::platform::detail {
/** @brief 同步访问期间复制结果，返回时不持有服务对象。 */
template<class Service, class Fn>
auto query(const pr::ServiceRef<Service>& ref, Fn action)
{
    using Return = std::invoke_result_t<Fn, Service&>;
    std::optional<Return> result;
    auto called = ref.withService([&](Service& service) { result.emplace(action(service)); });
    return called.hasValue() ? std::move(*result) : Return::failure(called.error());
}

/** @brief 为失败记录平台阶段，便于区分授权拒绝和载荷错误。 */
inline pr::ErrorInfo error(std::string phase, std::string message)
{
    auto detail = pr::makeError(pr::ErrorCode::InvalidArgument, std::move(message));
    detail.phase = std::move(phase);
    return detail;
}

/** @brief 从活动发布上下文取身份。拒绝隔离中的候选代提前访问公共数据。 */
inline pr::Result<pr::ContextIdentity> actor(const pr::Context& context)
{
    const auto source = context.source();
    using Result = pr::Result<pr::ContextIdentity>;
    if (!source.hasValue()) return Result::failure(source.error());
    if (source.value().replacement)
        return Result::failure(error("platform.actor", "unpublished replacement"));
    return Result::success({source.value().instance, source.value().epoch});
}

/** @brief 只在实例编号和代次均相同的条件下认定为原发起者。 */
inline bool same(pr::ContextIdentity a, pr::ContextIdentity b)
{
    return a.instance == b.instance && a.epoch == b.epoch;
}
} // namespace loom::platform::detail
