/** @file stats.cpp
 * @brief 普通文档的只读统计适配。无需任务、存储或 AI 服务，输出仅有空白分隔的词数。
 */
#include "scenario.hpp"
#include "document.hpp"
#include "fixture.hpp"
#include <loom_platform/publication.hpp>

namespace plugin_runtime::sample {
namespace {
const ServiceKey endpointKey{"sample.stats"};

/** @brief 仅读取本代文档，统计完成后不保留正文副本。 */
class Count final : public Endpoint {
public:
    /** @brief 调用计数和文档引用归本次激活。 */
    Count(ServiceRef<Document> document, std::shared_ptr<Statistics> counter)
        : document_(document), counter_(std::move(counter)) {}

    /** @brief 直接能力没有参数，不接受任务控制。 */
    Task<void> run(Fields fields, std::optional<Progress> progress, std::shared_ptr<Fields> result) override
    {
        ++counter_->calls;
        if (!fields.empty() || progress || !result)
            return failedTask(makeError(ErrorCode::InvalidArgument, "unexpected statistics arguments"));
        const auto read = document_.withService([&](Document& doc) {
            const auto text = doc.draft.simplified();
            result->emplace("words", std::int64_t(text.isEmpty() ? 0 : text.count(' ') + 1));
        });
        return read.hasValue() ? completedTask() : failedTask(read.error());
    }

private:
    ServiceRef<Document> document_;
    std::shared_ptr<Statistics> counter_;
};
} // namespace

/** @brief 目录缺席时文档和统计端点仍可独立工作。 */
module::QtServices services()
{
    return {{ServiceRequirement::of<Document>(documentKey)},
            {ServiceOutput::of<Endpoint>(endpointKey), ServiceOutput::of<Statistics>(statisticsKey)}};
}

/** @brief 发布者按目录代次重建，普通服务不更换。 */
Task<void> activate(Context context)
{
    auto counter = std::make_shared<Statistics>();
    context.provide(statisticsKey, counter).value();
    context.provide<Endpoint>(endpointKey, std::make_shared<Count>(
        context.consume<Document>(documentKey).value(), counter)).value();
    context.inject(publicationPlugin(endpointKey, {statsId, {1, 0, 0},
        "Count words in the active document. Call with an empty JSON object.", {}, {{"words", FieldType::Integer}},
        EffectKind::Read, {"document.read"}, Execution::Direct})).value();
    return completedTask();
}
} // namespace plugin_runtime::sample
