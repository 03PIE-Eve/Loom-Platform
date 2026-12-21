/** @file services.cpp
 * @brief 在真实 Kernel 中验证服务发现、审批、受管异步调用和选择性装配。
 */
#include "loom_platform/plugins.hpp"
#include "loom_platform/publication.hpp"
#include <plugin_runtime/kernel.hpp>
#include <plugin_runtime/testing/fake_scheduler.hpp>
#include <iostream>
#include <stdexcept>

using namespace loom::platform;
namespace {
#define CHECK(condition) do { if (!(condition)) throw std::runtime_error(#condition); } while (false)
const pr::ServiceKey documentKey{"demo.document", 1};
const CapabilityDescriptor descriptor{"document.read", {1, 0, 0}, "Read selected title",
                                      {{"id"}, {"page", FieldType::Integer, false}, {"scale", FieldType::Number, false},
                                       {"preview", FieldType::Boolean, false}}, {{"title"}},
                                      EffectKind::Read, {"document.read"}, Execution::Tracked};
const Fields input{{"id", "doc-1"}};
const Fields good{{"title", "Saved draft"}};

/** @brief 普通业务服务。没有目录、权限或模型依赖，由测试控制异步操作的结束时间。 */
class Document final : public Endpoint {
public:
    int reads = 0;
    Fields received;
    std::optional<pr::Promise<void>> delay;
    std::optional<Progress> current;
    bool badOutput = false;

    /** @brief 记录真实接单次数，为阻塞调用报告部分进度。 */
    pr::Task<void> run(Fields args, std::optional<Progress> progress, std::shared_ptr<Fields> output) override
    {
        CHECK(args.at("id") == input.at("id"));
        received = std::move(args);
        ++reads;
        if (!badOutput) *output = good;
        current = progress;
        if (progress) CHECK(progress->report(30));
        return delay ? delay->task() : pr::completedTask();
    }
};

/** @brief 用独立调用者与审批端测试真实绑定，FakeScheduler 只控制时序。 */
struct Environment {
    std::shared_ptr<pr::testing::FakeScheduler> scheduler = std::make_shared<pr::testing::FakeScheduler>();
    pr::Kernel kernel{scheduler};
    ConsentReply pendingReview;
    std::shared_ptr<Document> doc = std::make_shared<Document>();
    std::optional<pr::Context> actor, stranger;
    pr::RealmMap routing;
    std::optional<pr::Instance> business, publisher, caller, permission, observer, registry;
    std::optional<pr::ServiceRef<Capabilities>> directory;

    /** @brief 按公开 Core 入口登记并装配，主动覆盖目录依赖晚于使用者出现的时序。 */
    pr::Instance add(const std::string& name, pr::Runtime runtime, pr::RealmMap realms = {})
    {
        auto registered = kernel.registerRuntime(name, runtime).value();
        auto instance = kernel.mount(registered, {}, realms).value();
        pump();
        return instance;
    }

    /** @brief 启动业务和发布器，权限服务最后到达。 */
    explicit Environment(bool extras)
    {
        const auto domain = kernel.services().createRealm().value();
        routing = pr::RealmMap{}.isolate(documentKey.name, domain).value();
        business = add("document", pr::Runtime([this](pr::Context ctx){
            ctx.provide<Endpoint>(documentKey, doc).value();
            return pr::completedTask();
        }, {}, {pr::ServiceOutput::of<Endpoint>(documentKey)}), routing);
        publisher = add("document.export", publicationPlugin(documentKey, descriptor), routing);
        CHECK(business->snapshot().value().state == pr::InstanceState::Active);
        CHECK(publisher->snapshot().value().state == pr::InstanceState::Pending);
        if (extras) {
            observer = add("trace", tracePlugin().runtime());
            add("tasks", taskPlugin().runtime());
        }
        registry = add("registry", capabilityPlugin([this](const pr::Context&) { return scheduler; }).runtime());
        caller = add("caller", pr::Runtime([this](pr::Context ctx){
            actor = ctx;
            directory = ctx.consume<Capabilities>(capabilityKey).value();
            return pr::completedTask();
        }, {pr::ServiceRequirement::of<Capabilities>(capabilityKey)}));
        add("stranger", pr::Runtime([this](pr::Context ctx){
            stranger = ctx;
            return pr::completedTask();
        }));
        permission = add("permission", permissionPlugin([this](const pr::Context&, const pr::Context&,
                                                               const Proposal&, ConsentReply reply) {
            pendingReview = std::move(reply);
        }).runtime());
        CHECK(publisher->snapshot().value().state ==
              (extras ? pr::InstanceState::Active : pr::InstanceState::Pending));
        CHECK(directory && actor && stranger);
        CHECK(!actor->consume<Endpoint>(documentKey).hasValue());
    }
    /** @brief 执行所有已就绪工作。未完成的业务 Promise 不会自动完成。 */
    void pump() { scheduler->runUntilIdle().value(); }

    /** @brief 请求当前描述与当前代次对应的审批材料。 */
    Proposal review(const std::string& id = descriptor.id, const Fields& args = input)
    {
        std::optional<Proposal> submitted;
        directory->withService([&](Capabilities& caps){
            submitted = caps.prepare(*actor, id, args).value();
        }).value();
        return submitted.value();
    }
    /** @brief 审批方与请求方分别控制答复和请求。 */
    pr::OperationId approve(std::optional<Proposal> proposal = {}, std::optional<pr::Context> source = {})
    {
        auto grant = std::make_shared<pr::OperationId>();
        auto task = kernel.services().find<Consent>(consentKey).value().invoke([&](Consent& c) {
            return c.request(source.value_or(*actor), proposal ? *proposal : review(), grant);
        });
        CHECK(!task.isReady() && pendingReview && !grant->valid());
        std::exchange(pendingReview, {})(true);
        pump();
        CHECK(task.tryResult()->hasValue() && grant->valid());
        return *grant;
    }

    /** @brief 通过真实 Core 异步引用提交动作。 */
    pr::Task<void> call(pr::OperationId id, std::shared_ptr<Receipt> out,
                        Fields args = input, std::optional<pr::Context> subject = {},
                        const std::string& capability = descriptor.id)
    {
        auto task = directory->invoke([&](Capabilities& caps) {
            return caps.call(subject.value_or(*actor), capability, std::move(args), id, out);
        });
        pump();
        return task;
    }

    /** @brief 校验整棵服务树排空和服务引用释放。 */
    void close()
    {
        auto closing = kernel.close();
        pump();
        CHECK(closing.isReady() && closing.tryResult()->value().quiescent);
        CHECK(kernel.services().snapshot().value().empty());
    }
};

/** @brief 验证未安装任何模型适配器时正常执行普通业务。 */
void plain(Environment& env)
{
    auto out = std::make_shared<Receipt>();
    auto result = env.call(env.approve(), out);
    CHECK(result.isReady() && result.tryResult()->hasValue());
    CHECK(out->result == good && env.doc->reads == 1);
    env.kernel.services().find<Traces>(traceKey).value().withService([&](Traces& log) {
        auto rows = log.recent();
        CHECK(rows.size() == 2 && rows.front().stage == Stage::Started && rows.back().stage == Stage::Completed);
        CHECK(rows.front().operation == out->operation && rows.back().operation == out->operation);
    }).value();
    env.doc->badOutput = true;
    auto invalid = std::make_shared<Receipt>();
    CHECK(!env.call(env.approve(), invalid).tryResult()->hasValue());
    CHECK(invalid->result.empty());
}

/** @brief 越权、参数替换、撤销和重放不得增加真实业务调用次数。 */
void authorization(Environment& env)
{
    auto deny = [&](pr::OperationId id, Fields args = input, std::optional<pr::Context> actor = {}) {
        auto receipt = std::make_shared<Receipt>();
        auto task = env.call(id, receipt, args, actor);
        CHECK(task.isReady() && !task.tryResult()->hasValue() && receipt->result.empty());
    };
    deny({});
    auto request = env.review();
    auto consent = env.kernel.services().find<Consent>(consentKey).value();
    auto rejected = std::make_shared<pr::OperationId>();
    auto prompt = [&](const pr::Context& actor) {
        return consent.invoke([&](Consent& c) { return c.request(actor, request, rejected); });
    };
    auto foreign = prompt(*env.stranger);
    env.pump();
    CHECK(!foreign.tryResult()->hasValue() && !env.pendingReview);
    auto declined = prompt(*env.actor);
    auto reply = std::exchange(env.pendingReview, {});
    reply(false);
    reply(true);
    env.pump();
    CHECK(!declined.tryResult()->hasValue() && !rejected->valid());
    auto grant = env.approve();
    deny(grant, {{"id", "other"}});
    deny(grant, {{"id", "doc-1"}, {"preview", "false"}});
    deny(grant, {{"id", "doc-1"}, {"preview", false}});
    auto changed = env.review();
    changed.capability.descriptor.execution = Execution::Direct;
    deny(env.approve(changed));
    deny(grant, {{"id", "doc-1"}, {"hidden", "yes"}});
    deny(grant, input, env.stranger);
    CHECK(env.doc->reads == 0);
    env.kernel.services().find<Traces>(traceKey).value().withService([](Traces& trace) {
        CHECK(trace.recent().back().stage == Stage::Denied);
    }).value();
    CHECK(env.call(grant, std::make_shared<Receipt>()).tryResult()->hasValue());
    deny(grant);

    // 整数和双精度数都能满足 Number 声明，但改动原始类型必须重新审批。
    const Fields typed{{"id", "doc-1"}, {"page", 2}, {"scale", 1.0}, {"preview", true}};
    const auto exact = env.approve(env.review(descriptor.id, typed));
    auto different = typed;
    different["scale"] = 1;
    deny(exact, different);
    CHECK(env.call(exact, std::make_shared<Receipt>(), typed).tryResult()->hasValue());
    CHECK(env.doc->received == typed);
    const auto revoke = env.approve();
    env.kernel.services().find<Consent>(consentKey).value().withService([&](Consent& consent) {
        CHECK(!consent.withdraw(*env.stranger, revoke));
        CHECK(consent.withdraw(*env.actor, revoke) && !consent.withdraw(*env.actor, revoke));
    }).value();
    deny(revoke);
    const auto prior = env.approve();
    auto trace = env.kernel.services().find<Traces>(traceKey).value();
    std::size_t count = 0;
    trace.withService([&](Traces& records) { count = records.recent().size(); }).value();
    auto delayed = prompt(*env.actor);
    auto stopped = env.permission->stop();
    env.pump();
    std::exchange(env.pendingReview, {})(true);
    env.pump();
    CHECK(!delayed.tryResult()->hasValue() && !rejected->valid());
    CHECK(stopped.tryResult()->value().quiescent);
    CHECK(!env.kernel.services().find<Capabilities>(capabilityKey).hasValue());
    CHECK(env.kernel.services().find<Traces>(traceKey).hasValue());
    env.permission = env.kernel.remount(*env.permission).value();
    env.pump();
    CHECK(!consent.withService([](Consent&) {}).hasValue());
    env.kernel.services().find<Consent>(consentKey).value().withService([&](Consent& current) {
        CHECK(!current.withdraw(*env.actor, prior) && !current.withdraw(*env.actor, revoke));
    }).value();
    deny(prior);
    CHECK(env.doc->reads == 2);
    CHECK(env.call(env.approve(), std::make_shared<Receipt>()).tryResult()->hasValue());
    trace.withService([&](Traces& records) {
        const auto history = records.recent();
        CHECK(history.size() == count + 3 && history[count].stage == Stage::Denied);
        CHECK(history.back().stage == Stage::Completed);
    }).value();
}

/** @brief 发布器热拔出期间的完成结果必须丢弃，重挂后旧授权失效。 */
void lifecycle(Environment& env)
{
    const auto before = env.business->snapshot().value();
    auto old = env.approve();
    env.doc->delay.emplace();
    auto receipt = std::make_shared<Receipt>();
    auto inFlight = env.call(env.approve(), receipt);
    CHECK(!inFlight.isReady());
    auto stopping = env.publisher->stop();
    env.pump();
    CHECK(!stopping.isReady());
    env.directory->withService([](Capabilities& caps){ CHECK(caps.list().empty()); }).value();
    env.doc->delay->resolve();
    env.pump();
    CHECK(stopping.tryResult()->value().quiescent);
    CHECK(!inFlight.tryResult()->hasValue() && receipt->result.empty());
    env.publisher = env.kernel.remount(*env.publisher).value();
    env.pump();
    CHECK(!env.call(old, std::make_shared<Receipt>()).tryResult()->hasValue());
    CHECK(env.call(env.approve(), std::make_shared<Receipt>()).tryResult()->hasValue());
    auto after = env.business->snapshot().value();
    CHECK(before.instance == after.instance && before.epoch == after.epoch && env.doc->reads == 2);
}

/** @brief 没有任务或追踪服务时直接能力可用。撤下任务只撤回受管发布，不影响在途直接调用。 */
void optionalServices(Environment& env)
{
    auto direct = descriptor;
    direct.id = "document.preview";
    direct.execution = Execution::Direct;
    auto preview = env.add("preview", publicationPlugin(documentKey, direct), env.routing);
    const auto initial = env.review(direct.id);
    const auto call = [&] {
        return env.call(env.approve(initial), std::make_shared<Receipt>(), input, {}, direct.id);
    };
    CHECK(call().tryResult()->hasValue() && !env.doc->current);
    auto tasks = env.add("tasks", taskPlugin().runtime());
    CHECK(env.publisher->snapshot().value().state == pr::InstanceState::Active);
    const auto prior = env.approve();
    env.doc->delay.emplace();
    auto pending = call();
    auto stop = tasks.stop();
    env.pump();
    CHECK(stop.tryResult()->value().quiescent && !pending.isReady());
    CHECK(env.publisher->snapshot().value().state == pr::InstanceState::Pending);
    CHECK(preview.snapshot().value().state == pr::InstanceState::Active);
    CHECK(!env.call(prior, std::make_shared<Receipt>()).tryResult()->hasValue());
    env.doc->delay->resolve();
    env.pump();
    CHECK(pending.tryResult()->hasValue() && !env.doc->current);
    tasks = env.kernel.remount(tasks).value();
    env.pump();
    CHECK(!env.call(prior, std::make_shared<Receipt>()).tryResult()->hasValue());
    CHECK(env.call(env.approve(), std::make_shared<Receipt>()).tryResult()->hasValue() && env.doc->current);
    CHECK(call().tryResult()->hasValue() && env.doc->reads == 4);

    // 与上面的直接调用相反，受管工作结束前任务服务必须保持排空状态。
    env.doc->delay.emplace();
    auto late = std::make_shared<Receipt>();
    auto tracked = env.call(env.approve(), late);
    auto draining = tasks.stop();
    env.pump();
    CHECK(!draining.isReady() && !tracked.isReady());
    env.doc->delay->resolve();
    env.pump();
    CHECK(draining.tryResult()->value().quiescent);
    CHECK(!tracked.tryResult()->hasValue() && late->result.empty());
    CHECK(call().tryResult()->hasValue() && !env.doc->current);
}

/** @brief 观察者在途退出或抛错不能中断调用。恢复时仅订阅此后的阶段，调用者和发布修订保持。 */
void observation(Environment& env)
{
    auto original = env.review();
    auto ref = env.kernel.services().find<Traces>(traceKey).value();
    env.doc->delay.emplace();
    auto pending = env.call(env.approve(), std::make_shared<Receipt>());
    CHECK(!pending.isReady());
    auto stop = env.observer->stop();
    env.pump();
    CHECK(stop.tryResult()->value().quiescent);
    CHECK(!ref.withService([](Traces&) {}).hasValue());
    env.doc->delay->resolve();
    env.pump();
    CHECK(pending.tryResult()->hasValue());
    CHECK(env.call(env.approve(original), std::make_shared<Receipt>()).tryResult()->hasValue());
    env.observer = env.kernel.remount(*env.observer).value();
    env.pump();
    const auto active = env.review();
    CHECK(original.actor.instance == active.actor.instance && original.actor.epoch == active.actor.epoch);
    CHECK(original.capability.revision == active.capability.revision);
    auto calls = std::make_shared<int>(0);
    env.directory->withService([&](Capabilities& caps) {
        caps.observe(*env.actor, [calls](const TraceRecord&) {
            ++*calls;
            throw std::runtime_error("observer");
        }).value();
    }).value();
    CHECK(env.call(env.approve(), std::make_shared<Receipt>()).tryResult()->hasValue());
    CHECK(*calls == 2 && env.doc->reads == 3);
    env.kernel.services().find<Traces>(traceKey).value().withService([](Traces& traces) {
        const auto rows = traces.recent();
        CHECK(rows.size() == 2 && rows.front().stage == Stage::Started && rows.back().stage == Stage::Completed);
    }).value();
}

/** @brief 取消请求不能提前完成工作，非发起实例不能查询或取消任务。 */
void tasks(Environment& env)
{
    const auto baseline = env.caller->snapshot().value().resources.effects.size();
    auto tasks = env.kernel.services().find<Tasks>(taskKey).value();
    env.doc->delay.emplace();
    auto receipt = std::make_shared<Receipt>();
    auto pending = env.call(env.approve(), receipt);
    CHECK(!pending.isReady() && env.doc->current);
    auto work = *env.doc->current;
    CHECK(!work.report(29));
    auto id = receipt->operation;
    tasks.withService([&](Tasks& queue){
        CHECK(!queue.inspect(*env.stranger, id) && !queue.cancel(*env.stranger, id));
        CHECK(queue.inspect(*env.actor, id).value().percent == 30);
        CHECK(queue.cancel(*env.actor, id) && !queue.cancel(*env.actor, id));
        CHECK(queue.inspect(*env.actor, id).value().state == JobState::Cancelling);
    }).value();
    CHECK(work.cancellation.isCancellationRequested() && !pending.isReady() && !work.report(80));
    env.doc->delay->reject(pr::makeError(pr::ErrorCode::OperationCancelled, "worker cancelled"));
    env.pump();
    CHECK(!pending.tryResult()->hasValue() && receipt->result.empty());
    tasks.withService([&](Tasks& queue){
        CHECK(queue.inspect(*env.actor, id).value().state == JobState::Cancelled);
    }).value();
    CHECK(env.caller->snapshot().value().resources.effects.size() == baseline);

    // 调用方退出只请求取消。服务需要等待提供者真正结束才能完成退役。
    env.doc->delay.emplace();
    auto late = std::make_shared<Receipt>();
    auto next = env.call(env.approve(), late);
    auto stop = env.caller->stop();
    env.pump();
    CHECK(!stop.isReady() && !next.isReady());
    CHECK(env.doc->current->cancellation.isCancellationRequested());
    env.doc->delay->resolve();
    env.pump();
    CHECK(stop.tryResult()->value().quiescent);
    CHECK(!next.tryResult()->hasValue() && late->result.empty());
}

/** @brief 所有槽都在运行或等取消回执时，拒绝新工作。迟到结算不能改变终态或复用后的槽。 */
void taskCapacity(Environment& env)
{
    const auto ref = env.kernel.services().find<Tasks>(taskKey).value();
    const auto first = pr::allocateOperationId();
    const auto next = pr::allocateOperationId();
    ref.withService([&](Tasks& book) {
        auto old = book.begin(*env.actor, first).value();
        for (int i = 1; i < 512; ++i) book.begin(*env.actor, pr::allocateOperationId()).value();
        CHECK(!book.begin(*env.actor, next).hasValue());
        CHECK(book.cancel(*env.actor, first));
        CHECK(!book.begin(*env.actor, next).hasValue());
        old.settle(JobState::Cancelled);
        old.settle(JobState::Completed);
        CHECK(book.inspect(*env.actor, first).value().state == JobState::Cancelled);
        auto fresh = book.begin(*env.actor, next).value();
        CHECK(!book.inspect(*env.actor, first));
        CHECK(!old.progress.report(40));
        old.settle(JobState::Failed);
        CHECK(fresh.progress.report(40));
        fresh.settle(JobState::Completed);
        fresh.settle(JobState::Failed);
        const auto final = book.inspect(*env.actor, next).value();
        CHECK(final.state == JobState::Completed && final.percent == 100 && !fresh.progress.report(60));
    }).value();
}

/** @brief 目录撤回须等待在途动作。重建后业务本身继续运行，旧授权、旧引用和迟到进度失效。 */
void directoryRetirement(Environment& env)
{
    const auto original = env.business->snapshot().value();
    const auto oldDirectory = *env.directory;
    const auto proposal = env.review();
    const auto oldApproval = env.approve(proposal);
    env.doc->delay.emplace();
    auto receipt = std::make_shared<Receipt>();
    auto pending = env.call(env.approve(), receipt);
    CHECK(!pending.isReady() && env.doc->current);
    const auto progress = *env.doc->current;
    auto draining = env.registry->stop();
    env.pump();
    CHECK(!draining.isReady() && !pending.isReady());
    env.doc->delay->resolve();
    env.pump();
    CHECK(draining.tryResult()->value().quiescent);
    CHECK(!pending.tryResult()->hasValue() && receipt->result.empty() && !progress.report(50));
    CHECK(env.caller->snapshot().value().state == pr::InstanceState::Pending);
    CHECK(env.publisher->snapshot().value().state == pr::InstanceState::Pending);
    env.registry = env.kernel.remount(*env.registry).value();
    env.pump();
    CHECK(!oldDirectory.withService([](Capabilities&) {}).hasValue());
    CHECK(!env.actor->consume<Endpoint>(documentKey).hasValue());
    const auto fresh = env.review();
    CHECK(fresh.capability.revision != proposal.capability.revision);
    CHECK(!env.call(oldApproval, std::make_shared<Receipt>()).tryResult()->hasValue());
    CHECK(env.doc->reads == 1);
    env.doc->delay.reset();
    auto result = std::make_shared<Receipt>();
    CHECK(env.call(env.approve(fresh), result).tryResult()->hasValue());
    CHECK(result->result == good && env.doc->reads == 2 && !progress.report(80));
    const auto after = env.business->snapshot().value();
    CHECK(original.instance == after.instance && original.epoch == after.epoch);
}

} // namespace

/** @brief 每个用例在独立进程中运行，失败输出可复核的断言。 */
int main(int argc, char** argv)
{
    try {
        CHECK(argc == 2);
        const std::string mode = argv[1];
        Environment env(mode != "optional");
        if (mode == "plain") plain(env);
        else if (mode == "authorization") authorization(env);
        else if (mode == "lifecycle") lifecycle(env);
        else if (mode == "tasks") tasks(env);
        else if (mode == "capacity") taskCapacity(env);
        else if (mode == "directory") directoryRetirement(env);
        else if (mode == "optional") optionalServices(env);
        else if (mode == "observation") observation(env);
        else throw std::invalid_argument("unknown test");
        env.close();
        std::cout << mode << " passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
