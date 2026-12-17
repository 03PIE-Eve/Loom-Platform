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
#include <windows.h>
#include <dbghelp.h>
#pragma comment(lib, "Dbghelp.lib")

/** @brief 只报告验收子进程意外退出的本机调用位置，不写内存转储。 */
static LONG WINAPI reportFailure(EXCEPTION_POINTERS* fault)
{
    const auto process = GetCurrentProcess();
    std::cerr << "Unexpected native exception\n";
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(process, nullptr, TRUE);
    void* frames[48]{fault->ExceptionRecord->ExceptionAddress};
    const auto count = CaptureStackBackTrace(0, 47, frames + 1, nullptr);
    for (int i = 0; i <= count; ++i) {
        const auto pc = reinterpret_cast<DWORD64>(frames[i]);
        SYMBOL_INFO_PACKAGE name{};
        name.si.SizeOfStruct = sizeof(SYMBOL_INFO);
        name.si.MaxNameLen = MAX_SYM_NAME;
        IMAGEHLP_LINE64 line{};
        line.SizeOfStruct = sizeof(line);
        DWORD offset = 0;
        if (SymFromAddr(process, pc, nullptr, &name.si)) std::cerr << name.si.Name;
        else std::cerr << "frame " << i;
        if (SymGetLineFromAddr64(process, pc, &offset, &line)) std::cerr << " at " << line.FileName << " " << line.LineNumber;
        std::cerr << '\n';
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

namespace plugin_runtime::workbench {
namespace {
using namespace sample;
constexpr auto editorId = "org.loom.test.document";

/** @brief 自动化插件保存真实导出内容。重挂与冷启动只读，菜单插件不能读取同名记录。 */
void persistence(ServiceRegistry services, std::optional<std::string> bytes = {})
{
    services.find<Client>(scriptKey).value().withService([&](Client& script) {
        if (bytes) {
            script.commit({{"draft", 0, *bytes}, {"export", 0, "done"}}).value();
            const auto conflict = script.commit({{"draft", 1, "lost"}, {"export", 0, "duplicate"}});
            VERIFY(!conflict.hasValue() && conflict.error().code == ErrorCode::ConfigConflict);
        }
        const auto draft = script.read("draft").value();
        VERIFY(draft.bytes == "unsaved draft" && draft.revision == 1 && script.read("export").value().bytes == "done");
    }).value();
    services.find<Client>(menuKey).value().withService([](Client& menu) { VERIFY(!menu.read("draft")); }).value();
}

/** @brief 复用安装预览中核实的模块身份与摘要，所有启停都经过管理器和宿主协调。 */
void exercise(Workbench& host)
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
    VERIFY(!previous.withService([](Endpoint&) {}).hasValue());
    control.withService([](Capabilities& caps) { VERIFY(caps.list().empty()); }).value();
    toggle("sample_export", true);
    denied(script, fields, prior, file);
    const auto stale = ask(script, fields);
    for (const auto name : {"observability", "storage", "task", "capability", "permission"})
        toggle("loom_platform_" + QString::fromLatin1(name), false);
    VERIFY(!control.withService([](Capabilities&) {}).hasValue() && !services.find<Tasks>(taskKey).hasValue());
    VERIFY(!services.find<Storage>(storageKey).hasValue() && !services.find<Consent>(consentKey).hasValue());
    document.withService([](Document& doc) { VERIFY(doc.draft == "unsaved draft"); doc.draft += " edited"; }).value();
    for (const auto name : {"permission", "capability", "task", "storage"})
        toggle("loom_platform_" + QString::fromLatin1(name), true);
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
        until([] { return qobject_cast<QMessageBox*>(QApplication::activeModalWidget()); });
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
    VERIFY(services.find<Traces>(traceKey).hasValue() && services.find<Client>(menuKey).hasValue());
    const auto after = host.lifecycle()->inspect(editorId).value().instances.at(0);
    VERIFY(original.instance == after.instance && original.epoch == after.epoch);
    document.withService([](Document& doc) { VERIFY(doc.draft == "changed during export"); }).value();
}
} // namespace

/** @brief 首进程完成导出和退役验证，第二进程只读核对同一工作区。 */
void exerciseLiveUpdate(Workbench& host, bool reopened)
{
    SetUnhandledExceptionFilter(reportFailure);
    std::cerr << "Checking staged workspace\n";
    if (reopened) persistence(host.kernel->services());
    else exercise(host);
}
} // namespace plugin_runtime::workbench
