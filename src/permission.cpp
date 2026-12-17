/** @file permission.cpp
 * @brief 单次授权绑定调用者代次、能力发布代、审阅描述与精确输入。
 */
#include "loom_platform/plugins.hpp"
#include "internal.hpp"

namespace loom::platform {
namespace {
/** @brief 尚未核销的批准随请求者退役撤销，不保留其上下文。 */
struct Grant {
    Proposal request;
    pr::EffectToken cleanup;
};

/** @brief 授权只在本次服务激活期间有效，容量满时拒绝新增。 */
class Ledger final : public Permission, public Consent, public std::enable_shared_from_this<Ledger> {
public:
    /** @brief 审批策略由可信装配方注入，只有账本能签发授权。 */
    Ledger(pr::Context owner, Review review) : owner_(std::move(owner)), review_(std::move(review)) {}

    /** @brief 提供者先退役时撤下仍挂在请求者身上的清理回调。 */
    ~Ledger() override
    {
        for (const auto& entry : grants_) entry.second.cleanup.close();
    }

    /** @brief 用户答复可能晚于退役。签发前复核双方的有效性，关闭或失效均拒绝。 */
    pr::Task<void> request(pr::Context actor, Proposal proposal, std::shared_ptr<pr::OperationId> grant) override
    {
        const auto source = detail::actor(actor);
        const auto& capability = proposal.capability;
        if (!grant || grant->valid() || !source.hasValue() || !detail::same(source.value(), proposal.actor) ||
            !capability.revision.valid() || !valid(capability.descriptor) ||
            !matches(capability.descriptor.inputSchema, proposal.input))
            return pr::failedTask(detail::error("platform.approval", "invalid request"));
        pr::Promise<void> done;
        review_(owner_, actor, proposal, [weak = weak_from_this(), actor, proposal, grant, done](bool approved) {
            if (done.task().isReady()) return;
            auto self = weak.lock();
            if (!approved || !self || !detail::actor(self->owner_).hasValue() || !detail::actor(actor).hasValue() ||
                grant->valid() || self->grants_.size() >= 1024) {
                done.reject(detail::error("platform.approval", "approval unavailable or declined"));
                return;
            }
            const auto id = pr::allocateOperationId();
            auto cleanup = actor.onCleanup([weak, id](pr::CleanupContext) {
                if (auto ledger = weak.lock()) ledger->grants_.erase(id);
                return pr::completedTask();
            }, "approval.withdraw");
            if (!cleanup.hasValue()) {
                done.reject(cleanup.error());
                return;
            }
            self->grants_.emplace(id, Grant{proposal, cleanup.value()});
            *grant = id;
            done.resolve();
        });
        return done.task();
    }

    /** @brief 只能由原请求者在核销前撤回。 */
    bool withdraw(const pr::Context& actor, pr::OperationId grant) override
    {
        const auto source = detail::actor(actor);
        const auto it = grants_.find(grant);
        if (it == grants_.end() || !source.hasValue() || !detail::same(it->second.request.actor, source.value())) return false;
        return discard(it);
    }

    /** @brief 核销前做全量比较，错误请求不能消耗其他人的授权。 */
    bool consume(pr::OperationId grant, const Proposal& actual) override
    {
        const auto it = grants_.find(grant);
        if (it == grants_.end()) return false;
        const auto& expected = it->second.request;
        if (!detail::same(expected.actor, actual.actor) || expected.input != actual.input ||
            expected.capability.revision != actual.capability.revision ||
            !(expected.capability.descriptor == actual.capability.descriptor))
            return false;
        return discard(it);
    }

private:
    /** @brief 先移除批准再关闭作用域，清理回调可安全重复撤销。 */
    bool discard(std::map<pr::OperationId, Grant>::iterator it)
    {
        auto cleanup = it->second.cleanup;
        grants_.erase(it);
        cleanup.close();
        return true;
    }
    pr::Context owner_;
    Review review_;
    std::map<pr::OperationId, Grant> grants_;
};
} // namespace

Plugin permissionPlugin(Review review)
{
    return {[review = std::move(review)](pr::Context context) {
        if (!review) return pr::failedTask(detail::error("platform.approval", "missing reviewer"));
        auto ledger = std::make_shared<Ledger>(context, review);
        auto bound = context.provide<Permission>(permissionKey, ledger);
        if (!bound.hasValue()) return pr::failedTask(bound.error());
        auto consent = context.provide<Consent>(consentKey, ledger);
        return consent.hasValue() ? pr::completedTask() : pr::failedTask(consent.error());
    }, {}, {pr::ServiceOutput::of<Permission>(permissionKey), pr::ServiceOutput::of<Consent>(consentKey)}};
}
} // namespace loom::platform
