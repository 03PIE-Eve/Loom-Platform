/** @file export.cpp
 * @brief 独立增强包把普通文档的异步原子导出发布为受管能力。文档不引用平台契约。
 */
#include "scenario.hpp"
#include "document.hpp"
#include "fixture.hpp"
#include <loom_platform/publication.hpp>
#include <plugin_runtime/qt/scheduler.hpp>

namespace plugin_runtime::sample {
namespace {
using Scheduler = std::shared_ptr<qt::QtScheduler>;
const ServiceKey endpointKey{"sample.export"}, schedulerKey{"qt.scheduler"};

/** @brief 写入暂存文件后等待测试放行。取消由业务确认，完成前始终持有真实文档租约。 */
struct Export final : Endpoint {
    ServiceRef<Document> document;
    Scheduler scheduler;
    std::shared_ptr<Gate> gate;

    /** @brief 持有业务引用，本代之外无法继续发起导出。 */
    Export(ServiceRef<Document> doc, Scheduler owner, std::shared_ptr<Gate> control)
        : document(doc), scheduler(std::move(owner)), gate(std::move(control)) {}

    /** @brief 以文件提交结果为准，放行前取消不会覆盖已有文件。 */
    Task<void> run(Fields input, std::optional<Progress> progress, std::shared_ptr<Fields> result) override
    {
        if (!progress || !progress->report(50)) return failedTask(makeError(ErrorCode::InvalidArgument, "no task"));
        ++gate->started;
        gate->stopping = [token = progress->cancellation] { return token.isCancellationRequested(); };
        const auto path = std::get<std::string>(input.at("path"));
        Promise<void> commit, done;
        const auto file = document.invoke([&](Document& doc) {
            return doc.exportDraft(QString::fromStdString(path), commit.task(), scheduler);
        });
        gate->finish = [token = progress->cancellation, commit] {
            if (token.isCancellationRequested()) commit.reject(makeError(ErrorCode::OperationCancelled, "cancelled"));
            else commit.resolve();
        };
        file.thenOn(scheduler, [done, commit, result, path, control = gate](const Result<void>& saved) {
            const auto decision = commit.task().tryResult();
            if (decision && !decision->hasValue()) done.reject(decision->error());
            else if (!saved.hasValue()) done.reject(saved.error());
            else {
                ++control->committed;
                result->emplace("path", path);
                done.resolve();
            }
        });
        return done.task();
    }
};
} // namespace

/** @brief 增强包只依赖原有文档和调度器，目录与任务由子发布者绑定。 */
module::QtServices services()
{
    return {{ServiceRequirement::of<Document>(documentKey), ServiceRequirement::of<Scheduler>(schedulerKey)},
            {ServiceOutput::of<Endpoint>(endpointKey), ServiceOutput::of<Gate>(gateKey)}};
}

/** @brief 本代端点交给单独的发布实例，目录离开时文档和导出适配仍存活。 */
Task<void> activate(Context ctx)
{
    Scheduler scheduler;
    ctx.consume<Scheduler>(schedulerKey).value().withService([&](const Scheduler& q) { scheduler = q; }).value();
    auto gate = std::make_shared<Gate>();
    ctx.provide(gateKey, gate).value();
    ctx.provide<Endpoint>(endpointKey, std::make_shared<Export>(ctx.consume<Document>(documentKey).value(),
                                                                scheduler, gate)).value();
    const Schema path{{"path", FieldType::String}};
    ctx.inject(publicationPlugin(endpointKey, {exportId, {1, 0, 0}, "Export draft", path, path, EffectKind::Write,
                                               {"file.write"}, Execution::Tracked})).value();
    return completedTask();
}
} // namespace plugin_runtime::sample
