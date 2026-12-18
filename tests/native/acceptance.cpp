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
#include <iostream>

namespace plugin_runtime::workbench {
namespace {
using namespace sample;
constexpr auto editorId = "org.loom.test.document";

/** @brief 每个包停用后同时核对发现结果和旧引用，不能等全部停用后才检查。 */
template<class T> void retired(const ServiceRegistry& services, const ServiceKey& key, const ServiceRef<T>& previous)
{
    const auto lookup = services.find<T>(key);
    VERIFY(!lookup.hasValue() && lookup.error().code == ErrorCode::DependencyMissing);
    const auto call = previous.withService([](T&) {});
    VERIFY(!call.hasValue() && (call.error().code == ErrorCode::StaleContext ||
                               call.error().code == ErrorCode::ServiceRetiring));
}

/** @brief 宿主操作完成后，等待独立发布子实例和两个入口都对外可用。 */
void awaitExport(ServiceRegistry services)
{
    until([&] {
        auto directory = services.find<Capabilities>(capabilityKey);
        if (!directory.hasValue() || !services.find<Client>(menuKey).hasValue() ||
            !services.find<Client>(scriptKey).hasValue()) return false;
        bool ready = false;
        directory.value().withService([&](Capabilities& caps) {
            const auto list = caps.list();
            ready = list.size() == 1 && list.front().descriptor.id == exportId;
        }).value();
        return ready;
    });
}

/** @brief 观测插件重挂或冷启动后不保留上一代的请求记录。 */
void freshTraces(const ServiceRegistry& services)
{
    services.find<Traces>(traceKey).value().withService([](Traces& traces) {
        VERIFY(traces.recent().empty());
    }).value();
}

/** @brief 核对自动化插件的事务和命名空间，返回实际读回的草稿供冷启动导出。 */
std::string persistence(ServiceRegistry services, std::optional<std::string> bytes = {})
{
    std::string saved;
    services.find<Client>(scriptKey).value().withService([&](Client& script) {
        if (bytes) {
            script.commit({{"draft", 0, *bytes}, {"export", 0, "done"}}).value();
            const auto conflict = script.commit({{"draft", 1, "lost"}, {"export", 0, "duplicate"}});
            VERIFY(!conflict.hasValue() && conflict.error().code == ErrorCode::ConfigConflict);
        }
        const auto draft = script.read("draft").value();
        VERIFY(draft.bytes == "unsaved draft" && draft.revision == 1 && script.read("export").value().bytes == "done");
        saved = draft.bytes;
    }).value();
    services.find<Client>(menuKey).value().withService([](Client& menu) { VERIFY(!menu.read("draft")); }).value();
    return saved;
}

/** @brief 复用安装预览中核实的模块身份与摘要，所有启停都经过管理器和宿主协调。 */
void exercise(Workbench& host, QFile& file, const Fields& fields)
{
    auto services = host.kernel->services();
    std::map<QString, ui::ExtensionPreview> packages;
    auto install = [&](const QString& name) {
        std::cerr << "Installing " << name.toStdString() << '\n';
        auto controls = host.extensionControls();
        VERIFY(controls && controls->preview && controls->installReviewed);
        auto path = QDir(QCoreApplication::applicationDirPath()).filePath(name + ".pluginpkg");
        auto reviewed = settle(controls->preview(path))->value();
        settle(controls->installReviewed(reviewed));
        packages.emplace(name, std::move(reviewed));
    };
    auto installService = [&](const char* name) {
        const auto archive = "loom_platform_" + QString::fromLatin1(name);
        install(archive);
        const auto& review = packages.at(archive);
        const auto id = "org.loom.platform." + QString::fromLatin1(name);
        VERIFY(review.item.id == id && review.item.pluginId == id && review.item.kind == ui::ExtensionKind::Service);
        VERIFY(review.sha256.size() == 64);
        std::cout << "M3-06 platform service=" << name << " sha256=" << review.sha256.toStdString() << '\n';
    };
    auto toggle = [&](const QString& name, bool enable) {
        std::cerr << (enable ? "Enabling " : "Disabling ") << name.toStdString() << '\n';
        const auto& reviewed = packages.at(name);
        settle(host.extensionControls()->apply(enable ? ui::ExtensionAction::Enable : ui::ExtensionAction::Disable,
                                               reviewed.item.id, {}, reviewed.sha256));
    };
    install("sample_document");
    const auto document = services.find<Document>(documentKey).value();
    const auto original = host.lifecycle()->inspect(editorId).value().instances.at(0);
    document.withService([](Document& doc) { doc.draft = "unsaved draft"; }).value();
    VERIFY(!services.find<Capabilities>(capabilityKey).hasValue());
    installService("permission");
    const auto permission = services.find<Permission>(permissionKey).value();
    const auto consent = services.find<Consent>(consentKey).value();
    installService("capability");
    const auto control = services.find<Capabilities>(capabilityKey).value();
    installService("task");
    const auto tasks = services.find<Tasks>(taskKey).value();
    installService("storage");
    const auto storage = services.find<Storage>(storageKey).value();
    installService("observability");
    const auto traces = services.find<Traces>(traceKey).value();
    for (const auto name : {"sample_export", "sample_menu", "sample_script"}) install(name);
    awaitExport(services);
    auto script = services.find<Client>(scriptKey).value();
    auto menu = services.find<Client>(menuKey).value();

    std::cerr << "Checking denial and withdrawal\n";
    denied(script, fields, ask(script, fields, false), file);
    const auto revoked = ask(script, fields);
    menu.withService([&](Client& entry) { VERIFY(!entry.withdraw(revoked)); }).value();
    script.withService([&](Client& entry) { VERIFY(entry.withdraw(revoked)); }).value();
    denied(script, fields, revoked, file);
    std::cerr << "Checking command identity and single use\n";
    const auto grant = ask(menu, fields);
    denied(script, fields, grant, file);
    runExport(services, menu, file, fields, grant, JobState::Completed);
    VERIFY(file.remove());
    denied(menu, fields, grant, file);
    std::cerr << "Checking automation and cancellation\n";
    runExport(services, script, file, fields, ask(script, fields), JobState::Cancelled);
    const auto bytes = runExport(services, script, file, fields, ask(script, fields), JobState::Completed);
    std::cerr << "Checking atomic export storage\n";
    persistence(services, bytes);
    VERIFY(file.remove());

    const auto previous = services.find<Endpoint>({"sample.export"}).value();
    const auto prior = ask(script, fields);
    toggle("sample_export", false);
    retired(services, {"sample.export"}, previous);
    control.withService([](Capabilities& caps) { VERIFY(caps.list().empty()); }).value();
    toggle("sample_export", true);
    awaitExport(services);
    denied(script, fields, prior, file);
    const auto stale = ask(script, fields);
    toggle("loom_platform_observability", false);
    retired(services, traceKey, traces);
    toggle("loom_platform_storage", false);
    retired(services, storageKey, storage);
    toggle("loom_platform_task", false);
    retired(services, taskKey, tasks);
    toggle("loom_platform_capability", false);
    retired(services, capabilityKey, control);
    toggle("loom_platform_permission", false);
    retired(services, consentKey, consent);
    retired(services, permissionKey, permission);
    document.withService([](Document& doc) { VERIFY(doc.draft == "unsaved draft"); doc.draft += " edited"; }).value();
    for (const auto name : {"permission", "capability", "task", "storage"})
        toggle("loom_platform_" + QString::fromLatin1(name), true);
    awaitExport(services);
    script = services.find<Client>(scriptKey).value();
    denied(script, fields, stale, file);
    persistence(services);
    VERIFY(!services.find<Traces>(traceKey).hasValue());
    document.withService([](Document& doc) { VERIFY(doc.draft == "unsaved draft edited"); doc.draft = "unsaved draft"; }).value();
    runExport(services, script, file, fields, ask(script, fields), JobState::Completed, [&] {
        std::cerr << "Detaching management and desktop during export\n";
        settle(host.stopWorkspaceExtensions());
        // 菜单申请正在等待用户时退出桌面。确认不能反过来阻止本次退役。
        auto unused = std::make_shared<OperationId>();
        auto prompt = services.find<Client>(menuKey).value().invoke([&](Client& entry) {
            return entry.request(fields, unused);
        });
        until([] { return qobject_cast<QDialog*>(QApplication::activeModalWidget()); });
        settle(host.stopDesktop());
        settle(prompt, false);
        VERIFY(!unused->valid() && !QApplication::activeModalWidget());
        VERIFY(host.desktopDetached() && !host.extensionControls() && !services.find<Client>(menuKey).hasValue());
        document.withService([](Document& doc) { doc.draft = "changed during export"; }).value();
    });
    std::cerr << "Resuming desktop and management\n";
    settle(host.resumeDesktop([] {}));
    settle(host.resumeWorkspaceExtensions());
    toggle("loom_platform_observability", true);
    awaitExport(services);
    freshTraces(services);
    const auto after = host.lifecycle()->inspect(editorId).value().instances.at(0);
    VERIFY(original.instance == after.instance && original.epoch == after.epoch);
    document.withService([](Document& doc) { VERIFY(doc.draft == "changed during export"); }).value();
}
} // namespace

/** @brief 首进程完成退役验证，第二进程读取持久数据并重新授权一次真实导出。 */
void exerciseLiveUpdate(Workbench& host, bool reopened)
{
    std::cerr << "Checking staged workspace\n";
    QTemporaryDir folder;
    VERIFY(folder.isValid());
    QFile file(folder.filePath("draft.txt"));
    const Fields fields{{"path", file.fileName().toStdString()}};
    if (!reopened) {
        exercise(host, file, fields);
    } else {
        auto services = host.kernel->services();
        awaitExport(services);
        const auto saved = persistence(services);
        freshTraces(services);
        services.find<Document>(documentKey).value().withService([&](Document& doc) {
            doc.draft = QString::fromStdString(saved);
        }).value();
        const auto script = services.find<Client>(scriptKey).value();
        runExport(services, script, file, fields, ask(script, fields), JobState::Completed);
    }
    std::cout << "M3-06 platform phase=" << (reopened ? "reopened" : "live")
              << " pid=" << QCoreApplication::applicationPid() << '\n';
}
} // namespace plugin_runtime::workbench
