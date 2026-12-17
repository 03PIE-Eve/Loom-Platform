/** @file checks.hpp
 * @brief 只通过已发布的服务、真实对话框与落盘结果判定导出成败。
 */
#pragma once
#include "scenario.hpp"
#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QDialog>
#include <QDialogButtonBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTest>
#include <stdexcept>

namespace plugin_runtime::sample {
#define VERIFY(x) do { if (!(x)) throw std::runtime_error(std::string(#x) + " at " + std::to_string(__LINE__)); } while (false)

/** @brief 给异步操作明确的等待上限，超时由当前验收步骤报告。 */
template<class F> void until(F ready)
{
    QElapsedTimer elapsed;
    elapsed.start();
    while (!ready()) {
        VERIFY(elapsed.elapsed() < 8000);
        QTest::qWait(5);
    }
}

/** @brief 等待真实回执，拒绝路径也必须结算。 */
template<class T> auto settle(const Task<T>& task, bool success = true)
{
    until([&] { return task.isReady(); });
    auto result = task.tryResult();
    if (success && !result->hasValue())
        throw std::runtime_error(result->error().phase + " " + result->error().message);
    VERIFY(result->hasValue() == success);
    return result;
}

/** @brief 点击真实的工作台确认窗口，拒绝时不得得到可用编号。 */
inline OperationId ask(const ServiceRef<Client>& client, const Fields& fields, bool allow = true)
{
    auto grant = std::make_shared<OperationId>();
    auto pending = client.invoke([&](Client& entry) { return entry.request(fields, grant); });
    until([&] { return QApplication::activeModalWidget() || pending.isReady(); });
    auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
    VERIFY(dialog && !grant->valid());
    auto* buttons = dialog->findChild<QDialogButtonBox*>();
    auto* details = dialog->findChild<QPlainTextEdit*>();
    VERIFY(buttons && buttons->button(QDialogButtonBox::Cancel)->isDefault() && details && details->isReadOnly());
    const auto text = details->toPlainText();
    VERIFY(text.contains(exportId) && text.contains("file.write"));
    VERIFY(text.contains(QString::fromStdString(std::get<std::string>(fields.at("path")))));
    buttons->button(allow ? QDialogButtonBox::Yes : QDialogButtonBox::Cancel)->click();
    settle(pending, allow);
    VERIFY(grant->valid() == allow);
    return *grant;
}

/** @brief 关联同一操作的接单、真实进度、终态及最终文件。中途动作可撤下桌面或取消。 */
inline std::string runExport(ServiceRegistry services, const ServiceRef<Client>& client, QFile& file,
                          const Fields& fields, OperationId grant, JobState expected,
                          const std::function<void()>& during = {})
{
    auto out = std::make_shared<Receipt>();
    auto pending = client.invoke([&](Client& entry) { return entry.submit(fields, grant, out); });
    const auto gate = services.find<Gate>(gateKey).value();
    until([&] { return out->operation.valid() || pending.isReady(); });
    const auto id = out->operation;
    ContextIdentity subject{};
    std::string contents;
    const bool cancel = expected == JobState::Cancelled;
    auto finish = [&] {
        gate.withService([](Gate& control) { std::exchange(control.finish, {})(); }).value();
    };
    try {
        VERIFY(id.valid() && !pending.isReady() && !file.exists());
        client.withService([&](Client& entry) {
            subject = entry.subject;
            const auto job = entry.inspect(id);
            VERIFY(job.id == id && job.state == JobState::Running && job.percent == 50);
            if (cancel) VERIFY(entry.cancel(id) && entry.inspect(id).state == JobState::Cancelling);
        }).value();
        if (during) during();
    } catch (...) {
        if (!pending.isReady()) finish();
        throw;
    }
    finish();
    const auto result = settle(pending, !cancel);
    client.withService([&](Client& entry) {
        const auto job = entry.inspect(id);
        VERIFY(job.state == expected && !entry.cancel(id));
        if (!cancel) VERIFY(job.percent == 100);
    }).value();
    if (cancel) {
        VERIFY(result->error().code == ErrorCode::OperationCancelled && !file.exists() && out->result.empty());
    } else {
        VERIFY(out->result == fields && file.open(QIODevice::ReadOnly));
        contents = file.readAll().toStdString();
        VERIFY(contents == "unsaved draft");
        file.close();
    }
    const auto traces = services.find<Traces>(traceKey);
    if (traces.hasValue()) traces.value().withService([&](Traces& trace) {
        std::vector<Stage> stages;
        for (const auto& record : trace.recent()) {
            if (record.operation != id) continue;
            VERIFY(record.actor.instance == subject.instance && record.actor.epoch == subject.epoch);
            VERIFY(record.capability == exportId);
            stages.push_back(record.stage);
        }
        VERIFY(stages.size() == 2 && stages.front() == Stage::Started);
        VERIFY(stages.back() == (cancel ? Stage::Cancelled : Stage::Completed));
    }).value();
    return contents;
}

/** @brief 拒绝、重放和旧代授权不能到达文件写入。 */
inline void denied(const ServiceRef<Client>& client, const Fields& fields, OperationId grant, const QFile& file)
{
    auto out = std::make_shared<Receipt>();
    const auto result = settle(client.invoke([&](Client& entry) { return entry.submit(fields, grant, out); }), false);
    VERIFY(result->error().phase == "platform.permission" && !file.exists() && out->result.empty());
}
} // namespace plugin_runtime::sample
