/** @file capability.cpp
 * @brief 使用独立发布实例连接已有业务服务与目录，按一次性授权路由异步调用。
 */
#include "loom_platform/plugins.hpp"
#include "internal.hpp"
#include <plugin_runtime/event.hpp>

namespace loom::platform {
namespace {
const pr::EventKey activity{"loom.platform.activity"};

/** @brief 记录真实发布实例的弱上下文和 Core 已管理的服务引用。 */
struct Route {
    Registration registration;
    pr::Context publisher;
    pr::ServiceRef<Endpoint> endpoint;
    std::optional<pr::ServiceRef<Tasks>> tasks;
};

/** @brief 注册生命周期绑定发布者，异步执行通过 ServiceRef 的实际租约排空。 */
class Directory final : public Capabilities, public std::enable_shared_from_this<Directory> {
public:
    /** @brief 每一代目录拥有自己的事件总线，只有审批服务是全局必要依赖。 */
    Directory(std::shared_ptr<pr::IScheduler> scheduler, pr::ServiceRef<Permission> approvals)
        : scheduler_(std::move(scheduler)), permission_(approvals), events_(scheduler_)
    {
        events_.declare(activity, pr::EventMode::Observer).value();
    }

    /** @brief 用订阅者的作用域持有回调，单个监听器抛错由 Observer 分发隔离。 */
    pr::Result<pr::EffectToken> observe(const pr::Context& owner,
                                        std::function<void(const TraceRecord&)> listener) override
    {
        if (!listener) return pr::Result<pr::EffectToken>::failure(detail::error("platform.observe", "empty listener"));
        return events_.on(owner, activity, [listener = std::move(listener)](const TraceRecord& event) {
            listener(event);
            using Decision = pr::EventDecision<TraceRecord>;
            return pr::Result<Decision>::success(Decision::Continue());
        });
    }

    /** @brief 登记清理后再公开路由，旧清理回调不得撤销新一代的同名能力。 */
    pr::Result<void> publish(pr::Context publisher, CapabilityDescriptor descriptor,
                             pr::ServiceRef<Endpoint> endpoint) override
    {
        using Result = pr::Result<void>;
        const auto name = descriptor.id;
        if (!publisher.usesScheduler(scheduler_) || !detail::actor(publisher).hasValue() || !valid(descriptor))
            return Result::failure(detail::error("platform.descriptor", "invalid publication"));
        if (routes_.count(name))
            return Result::failure(pr::makeError(pr::ErrorCode::ServiceConflict, "duplicate capability"));
        std::optional<pr::ServiceRef<Tasks>> tasks;
        if (descriptor.execution == Execution::Tracked) {
            auto ref = publisher.consume<Tasks>(taskKey);
            if (!ref.hasValue()) return Result::failure(ref.error());
            tasks = ref.value();
        }
        const auto revision = pr::allocateOperationId();
        auto cleanup = publisher.onCleanup([weak = weak_from_this(), name, revision](pr::CleanupContext) {
            if (auto self = weak.lock()) {
                auto it = self->routes_.find(name);
                if (it != self->routes_.end() && it->second.registration.revision == revision)
                    self->routes_.erase(it);
            }
            return pr::completedTask();
        }, "capability.withdraw");
        if (!cleanup.hasValue()) return Result::failure(cleanup.error());
        routes_.emplace(name, Route{{std::move(descriptor), revision}, std::move(publisher), endpoint, tasks});
        return Result::success();
    }

    /** @brief 退役开始即停止返回旧路由，无需等待清理完成。 */
    std::vector<Registration> list() const override
    {
        std::vector<Registration> out;
        for (const auto& entry : routes_)
            if (detail::actor(entry.second.publisher).hasValue()) out.push_back(entry.second.registration);
        return out;
    }

    /** @brief 只对当前有效的发布者和调用者生成可审阅快照。 */
    pr::Result<Proposal> prepare(const pr::Context& context, const std::string& id, Fields input) const override
    {
        using Result = pr::Result<Proposal>;
        auto actor = detail::actor(context);
        if (!actor.hasValue()) return Result::failure(actor.error());
        if (!context.usesScheduler(scheduler_))
            return Result::failure(detail::error("platform.actor", "foreign scheduler"));
        const auto found = routes_.find(id);
        if (found == routes_.end() || !detail::actor(found->second.publisher).hasValue())
            return Result::failure(pr::makeError(pr::ErrorCode::DependencyMissing, "capability unavailable"));
        const auto& registration = found->second.registration;
        if (!matches(registration.descriptor.inputSchema, input))
            return Result::failure(detail::error("platform.input", "input schema mismatch"));
        return Result::success({actor.value(), registration, std::move(input)});
    }

    /** @brief 重新构造申请，审批成功后执行一次，拒绝向退役实例交付结果。 */
    pr::Task<void> call(pr::Context actor, std::string id, Fields input, pr::OperationId grant,
                        std::shared_ptr<Receipt> receipt) override
    {
        if (!receipt || receipt->operation.valid())
            return pr::failedTask(detail::error("platform.receipt", "new receipt required"));
        auto proposal = prepare(actor, id, std::move(input));
        if (!proposal.hasValue()) return pr::failedTask(proposal.error());
        auto& action = proposal.value();
        const auto operation = pr::allocateOperationId();
        receipt->operation = operation;
        const auto route = routes_.at(id);
        auto record = [events = events_, operation, actor = action.actor, id](Stage stage) {
            (void)events.observe(activity, {operation, actor, id, stage});
        };
        bool allowed = false;
        auto checked = permission_.withService([&](Permission& p) { allowed = p.consume(grant, action); });
        if (!checked.hasValue() || !allowed) {
            record(Stage::Denied);
            return pr::failedTask(checked.hasValue()
                ? detail::error("platform.permission", "missing or mismatched approval") : checked.error());
        }
        std::optional<Job> job;
        if (route.tasks) {
            auto task = detail::query(*route.tasks, [&](Tasks& tasks) { return tasks.begin(actor, operation); });
            if (!task.hasValue()) {
                record(Stage::Failed);
                return pr::failedTask(task.error());
            }
            job = std::move(task).value();
        }
        record(Stage::Started);
        auto scratch = std::make_shared<Fields>();
        auto source = route.endpoint.invoke(
            [scratch, payload = std::move(action.input), progress = job ? std::optional(job->progress) : std::nullopt]
            (Endpoint& endpoint) mutable {
                return endpoint.run(std::move(payload), std::move(progress), scratch);
            });
        pr::Promise<void> completed;
        source.thenOn(scheduler_, [job = std::move(job), actor, route, scratch, receipt, completed, record]
                      (const pr::Result<void>& result) {
            const auto& d = route.registration.descriptor;
            auto fail = [&](Stage stage, pr::ErrorInfo issue) {
                if (job) job->settle(stage == Stage::Cancelled ? JobState::Cancelled : JobState::Failed);
                record(stage);
                completed.reject(std::move(issue));
            };
            if (!result.hasValue()) {
                fail(result.error().code == pr::ErrorCode::OperationCancelled ? Stage::Cancelled : Stage::Failed,
                     result.error());
            } else if (!detail::actor(actor).hasValue() || !detail::actor(route.publisher).hasValue()) {
                fail(Stage::Stale, pr::makeError(pr::ErrorCode::StaleContext, "late completion"));
            } else if (!matches(d.outputSchema, *scratch)) {
                fail(Stage::Failed, detail::error("platform.output", "output schema mismatch"));
            } else {
                // 取消请求可能输给已成功的业务提交，真实成功不能被改写成可重试的失败。
                receipt->result = *scratch;
                if (job) job->settle(JobState::Completed);
                record(Stage::Completed);
                completed.resolve();
            }
        });
        return completed.task();
    }
private:
    std::shared_ptr<pr::IScheduler> scheduler_;
    pr::ServiceRef<Permission> permission_;
    pr::EventBus<TraceRecord> events_;
    std::map<std::string, Route> routes_;
};
} // namespace

pr::Runtime capabilityPlugin(std::shared_ptr<pr::IScheduler> scheduler)
{
    return pr::Runtime([scheduler](pr::Context ctx) {
        if (!scheduler || !ctx.usesScheduler(scheduler))
            return pr::failedTask(detail::error("platform.scheduler", "scheduler mismatch"));
        auto p = ctx.consume<Permission>(permissionKey);
        if (!p.hasValue()) return pr::failedTask(p.error());
        auto service = std::make_shared<Directory>(scheduler, p.value());
        auto provided = ctx.provide<Capabilities>(capabilityKey, std::move(service));
        return provided.hasValue() ? pr::completedTask() : pr::failedTask(provided.error());
    }, {pr::ServiceRequirement::of<Permission>(permissionKey)}, {pr::ServiceOutput::of<Capabilities>(capabilityKey)});
}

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
