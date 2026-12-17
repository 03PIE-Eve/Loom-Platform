/** @file client.cpp
 * @brief 桌面命令和自动化各自编成独立插件，使用契约包调用同一导出能力。
 */
#include "scenario.hpp"
#include "fixture.hpp"
#ifdef LOOM_MENU
#include <plugin_runtime/ui/commands.hpp>
#endif

namespace plugin_runtime::sample {
namespace {
#ifdef LOOM_MENU
const auto& key = menuKey;
const ServiceKey commands{"ui.commands"};

/** @brief 通过真实的工作台命令派发本次选择。桌面离开后不保留界面回调。 */
void registerCommand(const Context& actor, Client& client)
{
    auto selection = std::make_shared<std::function<Task<void>()>>();
    actor.consume<ui::CommandService>(commands).value().withService([&](ui::CommandService& service) {
        auto command = service.add(actor, {exportId, "Export draft", [selection] {
            return std::exchange(*selection, {})();
        }, [selection] { return bool(*selection); }}).value();
        client.submit = [send = std::move(client.submit), command, selection]
                        (Fields fields, OperationId grant, std::shared_ptr<Receipt> out) {
            *selection = [=] { return send(fields, grant, out); };
            return command.execute();
        };
    }).value();
}
#else
const auto& key = scriptKey;
#endif
} // namespace

/** @brief 桌面入口额外依赖命令服务，自动化可以在没有桌面时独立运行。 */
module::QtServices services()
{
    module::QtServices contract{{ServiceRequirement::of<Capabilities>(capabilityKey),
                                 ServiceRequirement::of<Consent>(consentKey), ServiceRequirement::of<Tasks>(taskKey),
                                 ServiceRequirement::of<Storage>(storageKey)},
                                {ServiceOutput::of<Client>(key)}};
#ifdef LOOM_MENU
    contract.dependencies.push_back(ServiceRequirement::of<ui::CommandService>(commands));
#endif
    return contract;
}

/** @brief 绑定本代的目录、确认和任务引用。 */
Task<void> activate(Context actor)
{
    auto api = actor.consume<Capabilities>(capabilityKey).value();
    auto consent = actor.consume<Consent>(consentKey).value();
    auto tasks = actor.consume<Tasks>(taskKey).value();
    auto client = std::make_shared<Client>();
    client->subject = actor.identity().value();
    const auto store = actor.consume<Storage>(storageKey).value();
    client->read = [=](const std::string& name) {
        std::optional<Value> row;
        store.withService([&](Storage& db) { row = db.read(actor, name).value(); }).value();
        return row;
    };
    client->commit = [=](const std::vector<Mutation>& changes) {
        std::optional<Result<void>> result;
        store.withService([&](Storage& db) { result.emplace(db.commit(actor, changes)); }).value();
        return result.value();
    };
    client->request = [=](Fields input, std::shared_ptr<OperationId> grant) {
        std::optional<Proposal> preview;
        api.withService([&](Capabilities& caps) { preview = caps.prepare(actor, exportId, input).value(); }).value();
        return consent.invoke([&](Consent& c) { return c.request(actor, *preview, grant); });
    };
    client->withdraw = [=](OperationId id) {
        bool result = false;
        consent.withService([&](Consent& c) { result = c.withdraw(actor, id); }).value();
        return result;
    };
    client->submit = [=](Fields input, OperationId id, std::shared_ptr<Receipt> out) {
        return api.invoke([&](Capabilities& caps) { return caps.call(actor, exportId, input, id, out); });
    };
    client->inspect = [=](OperationId id) {
        std::optional<JobSnapshot> job;
        tasks.withService([&](Tasks& t) { job = t.inspect(actor, id); }).value();
        return job.value();
    };
    client->cancel = [=](OperationId id) {
        bool result = false;
        tasks.withService([&](Tasks& t) { result = t.cancel(actor, id); }).value();
        return result;
    };
#ifdef LOOM_MENU
    registerCommand(actor, *client);
#endif
    actor.provide(key, client).value();
    return completedTask();
}
} // namespace plugin_runtime::sample
