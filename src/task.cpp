/** @file task.cpp
 * @brief 管理任务的可见性、进度和协作取消。终态只由工作完成方确认。
 */
#include "loom_platform/plugins.hpp"
#include "internal.hpp"
#include <algorithm>

namespace loom::platform {
namespace {
/** @brief 任务由所属服务保留，工作句柄只捕获弱引用。 */
struct Record {
    pr::ContextIdentity owner;
    JobSnapshot view;
    pr::CancellationSource source;
    std::optional<pr::EffectToken> cleanup;

    /** @brief 调用者退役和手动取消走相同的幂等路径。 */
    bool cancel()
    {
        if (view.state != JobState::Running) return false;
        view.state = JobState::Cancelling;
        return source.requestCancel();
    }

    /** @brief 收到取消请求后仍然必须等待实际工作结束。 */
    bool pending() const
    {
        return view.state == JobState::Running || view.state == JobState::Cancelling;
    }
};

/** @brief 有界任务表只淘汰已完成记录，不能驱逐运行中的任务。 */
class TaskBook final : public Tasks {
public:
    /** @brief 退役时向尚未收尾的工作发送协作取消。 */
    ~TaskBook() override
    {
        for (const auto& entry : jobs_) {
            entry.second->cancel();
            if (entry.second->cleanup) entry.second->cleanup->close();
        }
    }
    /** @brief 拒绝无效代次、重复编号和超出容量的并发请求。 */
    pr::Result<Job> begin(const pr::Context& actor, pr::OperationId id) override
    {
        using Result = pr::Result<Job>;
        auto owner = detail::actor(actor);
        if (!owner.hasValue()) return Result::failure(owner.error());
        if (!id.valid() || jobs_.count(id)) return Result::failure(detail::error("platform.task", "invalid ID"));
        if (jobs_.size() >= 512) {
            auto first = std::find_if(jobs_.begin(), jobs_.end(), [](const auto& entry) {
                return !entry.second->pending();
            });
            if (first == jobs_.end()) return Result::failure(detail::error("platform.task", "busy"));
            jobs_.erase(first);
        }
        auto record = std::make_shared<Record>(Record{owner.value(), {id, JobState::Running, 0}, {}, {}});
        std::weak_ptr<Record> weak = record;
        auto token = actor.onCleanup([weak](pr::CleanupContext) {
            if (auto row = weak.lock()) row->cancel();
            return pr::completedTask();
        }, "task.cancel");
        if (!token.hasValue()) return Result::failure(token.error());
        record->cleanup = token.value();
        jobs_.emplace(id, record);
        return Result::success({{record->source.token(), [weak](unsigned progress) {
            auto row = weak.lock();
            if (!row || row->view.state != JobState::Running || progress < row->view.percent || progress >= 100)
                return false;
            row->view.percent = progress;
            return true;
        }}, [weak](JobState final) {
            auto row = weak.lock();
            if (!row || !row->pending() || final == JobState::Running || final == JobState::Cancelling) return;
            row->view.state = final;
            if (final == JobState::Completed) row->view.percent = 100;
            row->cleanup->close();
            row->cleanup.reset();
        }});
    }
    /** @brief 不向无权用户区分任务缺失和身份不匹配。 */
    std::optional<JobSnapshot> inspect(const pr::Context& actor, pr::OperationId id) const override
    {
        auto owner = detail::actor(actor);
        auto it = jobs_.find(id);
        if (it == jobs_.end() || !owner.hasValue() || !detail::same(owner.value(), it->second->owner)) return {};
        return it->second->view;
    }
    /** @brief 取消幂等，最终状态到达前不向外部声明已释放资源。 */
    bool cancel(const pr::Context& actor, pr::OperationId id) override
    {
        auto job = inspect(actor, id);
        return job && jobs_.at(id)->cancel();
    }
private:
    std::map<pr::OperationId, std::shared_ptr<Record>> jobs_;
};
} // namespace

pr::Runtime taskPlugin()
{
    return pr::Runtime([](pr::Context context) {
        const auto result = context.provide<Tasks>(taskKey, std::make_shared<TaskBook>());
        return result.hasValue() ? pr::completedTask() : pr::failedTask(result.error());
    }, {}, {pr::ServiceOutput::of<Tasks>(taskKey)});
}
} // namespace loom::platform
