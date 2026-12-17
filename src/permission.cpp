/** @file permission.cpp
 * @brief 单次授权绑定调用者代次、能力发布代、审阅描述与精确输入。
 */
#include "loom_platform/plugins.hpp"
#include "internal.hpp"

namespace loom::platform {
namespace {
/** @brief 授权只在本次服务激活期间有效，容量满时拒绝新增。 */
class Ledger final : public Permission {
public:
    /** @brief 保存服务上下文以便私有审批端检查该代是否仍可用。 */
    explicit Ledger(pr::Context owner) : owner_(std::move(owner)) {}
    /** @brief 核销前做全量比较，错误请求不能消耗其他人的授权。 */
    bool consume(pr::OperationId grant, const Proposal& actual) override
    {
        const auto it = grants_.find(grant);
        if (it == grants_.end()) return false;
        const auto& expected = it->second;
        if (!detail::same(expected.actor, actual.actor) || expected.input != actual.input ||
            expected.capability.revision != actual.capability.revision ||
            !(expected.capability.descriptor == actual.capability.descriptor))
            return false;
        grants_.erase(it);
        return true;
    }
    /** @brief 由装配方在审阅之后调用，插件不可透过 Permission 接口创建批准。 */
    pr::Result<pr::OperationId> approve(const Proposal& proposal)
    {
        using Result = pr::Result<pr::OperationId>;
        if (!detail::actor(owner_).hasValue() || !proposal.actor.instance.valid() ||
            !proposal.capability.revision.valid() || grants_.size() >= 1024)
            return Result::failure(detail::error("platform.approval", "approval unavailable"));
        auto id = pr::allocateOperationId();
        grants_.emplace(id, proposal);
        return Result::success(id);
    }
    /** @brief 已核销或不存在的编号不产生任何写入。 */
    bool revoke(pr::OperationId id)
    {
        return detail::actor(owner_).hasValue() && grants_.erase(id) == 1;
    }

private:
    pr::Context owner_;
    std::map<pr::OperationId, Proposal> grants_;
};
} // namespace

PermissionPlugin permissionPlugin()
{
    auto slot = std::make_shared<std::weak_ptr<Ledger>>();
    auto runtime = pr::Runtime([slot](pr::Context context) {
        if (!slot->expired()) return pr::failedTask(detail::error("platform.approval", "already active"));
        auto ledger = std::make_shared<Ledger>(context);
        auto bound = context.provide<Permission>(permissionKey, ledger);
        if (!bound.hasValue()) return pr::failedTask(bound.error());
        *slot = ledger;
        return pr::completedTask();
    }, {}, {pr::ServiceOutput::of<Permission>(permissionKey)});
    return {std::move(runtime), [slot](const Proposal& request) {
        if (auto ledger = slot->lock()) return ledger->approve(request);
        return pr::Result<pr::OperationId>::failure(detail::error("platform.approval", "offline"));
    }, [slot](pr::OperationId id) {
        auto ledger = slot->lock();
        return ledger && ledger->revoke(id);
    }};
}
} // namespace loom::platform
