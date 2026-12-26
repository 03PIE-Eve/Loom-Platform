/** @file scenario.hpp
 * @brief 用正式权限、能力和任务包核对追踪记录、实际监听数量和独立任务连续性。
 */
#pragma once
#include <loom_platform/contracts.hpp>
#include <QStringList>

namespace pilot {
namespace platform = loom::platform;
inline constexpr auto moduleId = "org.loom.platform.observability";
inline constexpr auto pluginId = "org.loom.platform.observability";
inline constexpr auto oldVersion = "0.2.0", firstVersion = "0.2.1", nextVersion = "0.2.2";
inline constexpr FailureVersions failures{"0.2.4", "0.2.3"};
inline constexpr auto oldPolicy = "recreate";
inline constexpr bool transfersState = true;

using Primary = platform::Traces;
inline const ServiceKey primaryKey = platform::traceKey;

/** @brief 不提供审批票据，目录必须记录拒绝且不得进入此业务端点。 */
struct Endpoint final : platform::Endpoint {
    /** @brief 进入端点说明前置拒绝失效。 */
    Task<void> run(platform::Fields, std::optional<platform::Progress>, std::shared_ptr<platform::Fields>) override
    { throw std::runtime_error("unapproved endpoint entered"); }
};

/** @brief 以原始引用和真实操作号验证业务、任务和记录分别归属哪一代。 */
struct Scenario {
    std::optional<Context> actor;
    std::optional<ServiceRef<platform::Capabilities>> catalog;
    std::optional<ServiceRef<platform::Tasks>> tasks;
    const OperationId operation = allocateOperationId();
    std::optional<platform::Job> job;
    std::vector<OperationId> events;
    std::optional<InstanceId> oldListener;

    /** @brief 首次迁移和独立模式都不提供能力目录。 */
    void prepare(Kernel&, bool) const {}

    /** @brief 保持一个真实任务运行，另外登记一个需要逐次审批的只读能力。 */
    void attach(Kernel& kernel, bool integrated)
    {
        if (!integrated) return;
        const ServiceKey endpoint{"test.observation.endpoint"};
        const auto owner = kernel.registerPlugin("test.observation", [endpoint](Context context) {
            context.provide<platform::Endpoint>(endpoint, std::make_shared<Endpoint>()).value();
            return completedTask();
        }, {}, {ServiceOutput::of<platform::Endpoint>(endpoint)}).value();
        actor = completed(kernel.mount(owner).value().whenActiveAfter())->value();
        const auto source = kernel.services().find<platform::Endpoint>(endpoint).value();
        catalog = kernel.services().find<platform::Capabilities>(platform::capabilityKey).value();
        tasks = kernel.services().find<platform::Tasks>(platform::taskKey).value();
        catalog->withService([&](auto& directory) {
            const platform::CapabilityDescriptor description{"sample.execute", {1, 0, 0}, "Test observation", {}, {},
                                                             platform::EffectKind::Read, {"sample.read"}};
            directory.publish(*actor, description, source).value();
        }).value();
        tasks->withService([&](auto& book) { job = book.begin(*actor, operation).value(); }).value();
        CHECK(job->progress.report(25));
    }

    /** @brief 即使没有目录，也必须发布可独立使用的追踪入口。 */
    std::vector<Expected> ports(bool) const { return {{primaryKey, 1}}; }

    /** @brief 代次切换时禁止旧追踪引用被重新使用。 */
    auto retirement(Kernel& kernel, bool) const { return checkRetired<Primary>(kernel, primaryKey); }

    /** @brief 只有新追踪实例的子连接能继续观察目录。 */
    void checkObserver(Kernel& kernel)
    {
        until([&] {
            const auto graph = kernel.services().dependencyGraph().value();
            const auto tree = kernel.snapshot(KernelView::Tree).value();
            InstanceId provider;
            for (const auto& row : graph.bindings)
                if (row.binding.key.name == primaryKey.name && row.binding.state == BindingState::Published)
                    provider = row.provider;
            CHECK(provider.valid());
            std::optional<InstanceId> connected;
            for (const auto& row : graph.bindings) {
                if (row.binding.key.name != platform::capabilityKey.name || row.binding.state != BindingState::Published)
                    continue;
                for (const auto& binding : row.consumers) {
                    for (const auto& consumer : tree.instances) {
                        if (consumer.instance != binding.instance || consumer.parent != provider) continue;
                        CHECK(!connected && binding.managed);
                        // 服务租约可先于观察回调的激活完成。等同一代进入活跃状态后再调用。
                        if (consumer.state != InstanceState::Active) return false;
                        CHECK(consumer.epoch == binding.epoch && !binding.activeCalls);
                        connected = binding.instance;
                    }
                }
            }
            if (!connected) return false;
            CHECK(!oldListener || connected != oldListener);
            oldListener = connected;
            return true;
        }, "missing observer");
    }

    /** @brief 先核对旧记录，再让历史越过容量上限，逐项验证换版和两次回退都保留最后 512 条。 */
    void verify(Kernel& kernel, const char* phase, bool integrated)
    {
        const auto traces = kernel.services().find<Primary>(primaryKey).value();
        const auto checkHistory = [&] {
            traces.withService([&](auto& service) {
                const auto rows = service.recent();
                CHECK(rows.size() == events.size());
                for (size_t i = 0; i < rows.size(); ++i) {
                    const auto source = actor->identity().value();
                    CHECK(rows[i].operation == events[i] && rows[i].capability == "sample.execute");
                    CHECK(rows[i].actor.instance == source.instance && rows[i].actor.epoch == source.epoch);
                    CHECK(rows[i].stage == platform::Stage::Denied);
                }
            }).value();
        };
        checkHistory();
        if (integrated) {
            checkObserver(kernel);
            constexpr size_t limit = 512;
            const size_t count = std::string(phase) == "first" ? limit + 1 : 1;
            for (size_t i = 0; i < count; ++i) {
                auto receipt = std::make_shared<platform::Receipt>();
                const auto denied = settled(catalog->invoke([&](auto& directory) {
                    return directory.call(*actor, "sample.execute", {}, {}, receipt);
                }));
                CHECK(!denied->hasValue() && receipt->operation.valid());
                events.push_back(receipt->operation);
                if (events.size() > limit) events.erase(events.begin());
            }
            checkHistory();
            tasks->withService([&](auto& book) {
                const auto status = book.inspect(*actor, operation).value();
                CHECK(status.state == platform::JobState::Running && status.percent == 25);
            }).value();
            CHECK(!job->progress.cancellation.isCancellationRequested());
            if (std::string(phase) == "restored" || std::string(phase) == "reopen") {
                job->settle(platform::JobState::Completed);
                tasks->withService([&](auto& book) {
                    CHECK(book.inspect(*actor, operation)->state == platform::JobState::Completed);
                }).value();
            }
        }
        std::cout << "UPDATE observation=" << phase << " events=" << events.size()
                  << " listener=" << (oldListener ? oldListener->value() : 0) << " task=" << bool(job) << std::endl;
    }
};
} // namespace pilot
