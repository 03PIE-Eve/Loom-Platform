/** @file acceptance.cpp
 * @brief 复用工作台双进程验收入口，真实安装九个包并验证冷启动后的存储归属。
 */
#include "checks.hpp"
#include "document.hpp"
#include "live_update.hpp"
#include "workbench.hpp"
#include "workspace_extension_contract.hpp"
#include <QDir>
#include <QTemporaryDir>

namespace plugin_runtime::workbench {
namespace {
using namespace sample;
constexpr auto editorId = "org.loom.test.document";
constexpr auto scriptId = "org.loom.test.script";

/** @brief 按宿主已确认的运行代取得业务上下文，仅供验收端核对持久化隔离。 */
Context active(Workbench& host, const QString& id)
{
    const auto snapshot = host.lifecycle()->inspect(id).value();
    VERIFY(snapshot.running == host::Running::Active && snapshot.instances.size() == 1);
    return settle(host.kernel->findInstance(snapshot.instances.front().instance).value().whenActiveAfter())->value();
}

/** @brief 首次写入真实业务数据。服务重挂和第二进程只读核验，不能补写。 */
void persistence(Workbench& host, bool seed)
{
    const auto owner = active(host, scriptId), other = active(host, editorId);
    host.kernel->services().find<Storage>(storageKey).value().withService([&](Storage& db) {
        if (seed) {
            db.commit(owner, {{"draft", 0, "unsaved draft"}, {"export", 0, "done"}}).value();
            const auto conflict = db.commit(owner, {{"draft", 1, "lost"}, {"export", 0, "duplicate"}});
            VERIFY(!conflict.hasValue() && conflict.error().code == ErrorCode::ConfigConflict);
        }
        const auto draft = db.read(owner, "draft").value().value();
        VERIFY(draft.bytes == "unsaved draft" && draft.revision == 1 && !db.read(other, "draft").value());
        VERIFY(db.read(owner, "export").value()->bytes == "done");
    }).value();
}

/** @brief 复用安装预览中核实的模块身份与摘要，所有启停都经过管理器和宿主协调。 */
void exercise(Workbench& host)
{
    auto services = host.kernel->services();
    std::map<QString, ui::ExtensionPreview> packages;
    auto install = [&](const QString& name) {
        auto controls = host.extensionControls();
        auto path = QDir(QCoreApplication::applicationDirPath()).filePath(name + ".pluginpkg");
        auto reviewed = settle(controls->preview(path))->value();
        settle(controls->installReviewed(reviewed));
        packages.emplace(name, std::move(reviewed));
    };
    auto toggle = [&](const QString& name, bool enable) {
        const auto& reviewed = packages.at("loom_platform_" + name);
        settle(host.extensionControls()->apply(enable ? ui::ExtensionAction::Enable : ui::ExtensionAction::Disable,
                                               reviewed.item.id, {}, reviewed.sha256));
    };
    install("sample_document");
    const auto document = services.find<Document>(documentKey).value();
    const auto original = active(host, editorId).identity().value();
    document.withService([](Document& doc) { doc.draft = "unsaved draft"; }).value();
    VERIFY(!services.find<Capabilities>(capabilityKey).hasValue());
    for (const auto name : {"permission", "capability", "task", "storage", "observability"})
        install("loom_platform_" + QString::fromLatin1(name));
    for (const auto name : {"sample_export", "sample_menu", "sample_script"}) install(name);
    auto script = services.find<Client>(scriptKey).value();
    auto menu = services.find<Client>(menuKey).value();
    const auto control = services.find<Capabilities>(capabilityKey).value();
    control.withService([](Capabilities& caps) {
        auto list = caps.list();
        VERIFY(list.size() == 1 && list.front().descriptor.id == exportId);
    }).value();

    QTemporaryDir folder;
    VERIFY(folder.isValid());
    QFile file(folder.filePath("draft.txt"));
    Fields fields{{"path", file.fileName().toStdString()}};
    denied(script, fields, ask(script, fields, false), file);
    const auto revoked = ask(script, fields);
    menu.withService([&](Client& entry) { VERIFY(!entry.withdraw(revoked)); }).value();
    script.withService([&](Client& entry) { VERIFY(entry.withdraw(revoked)); }).value();
    denied(script, fields, revoked, file);
    const auto grant = ask(menu, fields);
    denied(script, fields, grant, file);
    runExport(services, menu, file, fields, grant, JobState::Completed);
    VERIFY(file.remove());
    denied(menu, fields, grant, file);
    runExport(services, script, file, fields, ask(script, fields), JobState::Cancelled);
    persistence(host, true);
    const auto stale = ask(script, fields);
    for (const auto name : {"observability", "storage", "task", "capability", "permission"}) toggle(name, false);
    VERIFY(!control.withService([](Capabilities&) {}).hasValue() && !services.find<Tasks>(taskKey).hasValue());
    VERIFY(!services.find<Storage>(storageKey).hasValue() && !services.find<Consent>(consentKey).hasValue());
    document.withService([](Document& doc) { VERIFY(doc.draft == "unsaved draft"); doc.draft += " edited"; }).value();
    for (const auto name : {"permission", "capability", "task", "storage"}) toggle(name, true);
    script = services.find<Client>(scriptKey).value();
    denied(script, fields, stale, file);
    persistence(host, false);
    VERIFY(!services.find<Traces>(traceKey).hasValue());
    document.withService([](Document& doc) { VERIFY(doc.draft == "unsaved draft edited"); doc.draft = "unsaved draft"; }).value();
    runExport(services, script, file, fields, ask(script, fields), JobState::Completed, [&] {
        settle(host.stopWorkspaceExtensions());
        // 菜单申请正在等待用户时退出桌面。确认不能反过来阻止本次退役。
        auto unused = std::make_shared<OperationId>();
        auto prompt = services.find<Client>(menuKey).value().invoke([&](Client& entry) {
            return entry.request(fields, unused);
        });
        until([] { return qobject_cast<QMessageBox*>(QApplication::activeModalWidget()); });
        settle(host.stopDesktop());
        settle(prompt, false);
        VERIFY(!unused->valid() && !QApplication::activeModalWidget());
        VERIFY(host.desktopDetached() && !host.extensionControls() && !services.find<Client>(menuKey).hasValue());
        document.withService([](Document& doc) { doc.draft = "changed during export"; }).value();
    });
    settle(host.resumeDesktop([] {}));
    settle(host.resumeWorkspaceExtensions());
    toggle("observability", true);
    VERIFY(services.find<Traces>(traceKey).hasValue() && services.find<Client>(menuKey).hasValue());
    const auto after = active(host, editorId).identity().value();
    VERIFY(original.instance == after.instance && original.epoch == after.epoch);
    document.withService([](Document& doc) { VERIFY(doc.draft == "changed during export"); }).value();
}
} // namespace

/** @brief 首进程完成导出和退役验证，第二进程只读核对同一工作区。 */
void exerciseLiveUpdate(Workbench& host, bool reopened)
{
    if (reopened) persistence(host, false);
    else exercise(host);
}
} // namespace plugin_runtime::workbench
