/** @file storage.cpp
 * @brief 独立临时库测试，覆盖授权命名空间、版本冲突回滚和重开。
 */
#include "loom_platform/plugins.hpp"
#include <plugin_runtime/kernel.hpp>
#include <plugin_runtime/testing/fake_scheduler.hpp>
#include <sqlite3.h>
#include <chrono>
#include <iostream>
#include <stdexcept>

using namespace loom::platform;
namespace {
#define CHECK(condition) do { if (!(condition)) throw std::runtime_error(#condition); } while (false)

/** @brief 测试进程只有一个连接。在真实事务首条写语句执行时请求退役，记录连接关闭时点。 */
struct Retirement {
    std::optional<pr::Instance> target;
    std::optional<pr::Task<pr::CleanupReport>> stopped;
    bool waited = false;
    bool closed = false;
    bool failed = false;
} probe;

/** @brief 不从 SQLite 回调抛出异常，也不在回调里执行其他 SQL。 */
int trace(unsigned event, void* context, void* subject, void*) noexcept
{
    if (event == SQLITE_TRACE_CLOSE) {
        probe.closed = true;
    } else if (probe.target && !probe.stopped && !sqlite3_get_autocommit(static_cast<sqlite3*>(context)) &&
               !sqlite3_stmt_readonly(static_cast<sqlite3_stmt*>(subject))) {
        try {
            probe.stopped = probe.target->stop();
            probe.waited = !probe.stopped->isReady();
        } catch (...) {
            probe.failed = true;
        }
    }
    return 0;
}

/** @brief 通过 SQLite 的连接初始化接口订阅本用例的事务和关闭事件，不依赖插件私有连接。 */
int observe(sqlite3* db, char**, const sqlite3_api_routines*)
{
    return sqlite3_trace_v2(db, SQLITE_TRACE_STMT | SQLITE_TRACE_CLOSE, trace, db);
}

/** @brief 每次重建 Kernel 后由装配者重新绑定稳定命名空间，表内不记录内核临时编号。 */
void run(const std::filesystem::path& path, bool initialize)
{
    auto scheduler = std::make_shared<pr::testing::FakeScheduler>();
    pr::Kernel kernel(scheduler);
    std::optional<pr::Context> actorA, actorB, other;
    auto mount = [&](const std::string& name, std::optional<pr::Context>& actor) {
        auto runtime = kernel.registerPlugin(name, [&actor](pr::Context ctx) {
            actor = ctx;
            return pr::completedTask();
        }).value();
        kernel.mount(runtime).value();
        return runtime.id();
    };
    auto a = mount("document", actorA);
    auto b = mount("ledger", actorB);
    mount("unregistered", other);
    auto module = storagePlugin([=](const pr::Context&) {
        return StorageOptions{path, [=](const pr::Context& actor) -> std::optional<std::string> {
            const auto runtime = actor.source().value().runtime;
            if (runtime == a) return "document.local";
            if (runtime == b) return "ledger.local";
            return {};
        }};
    }).runtime();
    auto instance = kernel.mount(kernel.registerRuntime("store", module).value()).value();
    scheduler->runUntilIdle().value();
    const auto store = actorA->consume<Storage>(storageKey).value();
    const std::string binary("a\0b", 3);
    store.withService([&](Storage& storage) {
        if (initialize) {
            CHECK(!storage.read(*actorA, "draft").value());
            storage.commit(*actorA, {{"draft", 0, binary}, {"empty", 0, ""}}).value();
            CHECK(!storage.read(*actorB, "draft").value());
            storage.commit(*actorB, {{"draft", 0, "other"}}).value();
            auto conflict = storage.commit(*actorA, {{"draft", 1, "must-roll-back"}, {"empty", 0, "duplicate"}});
            CHECK(!conflict.hasValue() && conflict.error().code == pr::ErrorCode::ConfigConflict);
            CHECK(!storage.commit(*actorA, {{"draft", 1, ""}, {"draft", 2, ""}}).hasValue());
            CHECK(!storage.commit(*actorA, {{"missing", 1, ""}}).hasValue());
            CHECK(!storage.commit(*other, {{"draft", 0, "untrusted"}}).hasValue());
            CHECK(!storage.read(*other, "draft").hasValue());
            CHECK(storage.read(*actorA, "empty").value()->bytes.empty());
            storage.commit(*actorA, {{"empty", 1, "changed"}}).value();
        }
        auto item = storage.read(*actorA, "draft").value().value();
        CHECK(item.revision == 1 && item.bytes == binary);
        CHECK(storage.read(*actorB, "draft").value()->bytes == "other");
        CHECK(storage.read(*actorA, "empty").value()->revision == 2);
    }).value();
    // 首轮在提交中请求停用，冷启后改为第二个键冲突。两次均须等借用归还。
    probe = {};
    probe.target = instance;
    store.withService([&](Storage& storage) {
        const auto changes = initialize
            ? std::vector<Mutation>{{"boundary", 0, "committed"}, {"marker", 0, "stable"}}
            : std::vector<Mutation>{{"boundary", 1, "rollback"}, {"marker", 0, "duplicate"}};
        auto result = storage.commit(*actorA, changes);
        if (initialize) CHECK(result.hasValue());
        else CHECK(!result.hasValue() && result.error().code == pr::ErrorCode::ConfigConflict);
        CHECK(probe.waited && !probe.failed && !probe.closed && !probe.stopped->isReady());
    }).value();
    scheduler->runUntilIdle().value();
    CHECK(probe.stopped->isReady() && probe.stopped->tryResult()->value().quiescent && probe.closed);
    probe = {};
    kernel.remount(instance).value();
    scheduler->runUntilIdle().value();
    CHECK(!store.withService([](Storage&) {}).hasValue());
    actorA->consume<Storage>(storageKey).value().withService([&](Storage& storage) {
        const auto entry = storage.read(*actorA, "boundary").value().value();
        CHECK(entry.bytes == "committed" && entry.revision == 1);
        CHECK(storage.read(*actorA, "marker").value()->bytes == "stable");
        CHECK(!storage.read(*actorB, "boundary").value());
        CHECK(storage.read(*actorB, "draft").value()->bytes == "other");
    }).value();
    auto closing = kernel.close();
    scheduler->runUntilIdle().value();
    CHECK(closing.tryResult()->value().quiescent);
    CHECK(probe.closed);
    CHECK(!store.withService([](Storage&){}).hasValue());
}
} // namespace

/** @brief 每次创建独占临时子目录，仅在成功时删除本次测试库。 */
int main(int argc, char** argv)
{
    try {
        CHECK(argc == 2);
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto dir = std::filesystem::path(argv[1]) / ("storage-test-" + std::to_string(stamp));
        CHECK(std::filesystem::create_directory(dir));
        const auto path = dir / "db.sqlite";
        const auto extension = reinterpret_cast<void(*)()>(observe);
        CHECK(sqlite3_auto_extension(extension) == SQLITE_OK);
        run(path, true);
        run(path, false);
        CHECK(sqlite3_cancel_auto_extension(extension) == 1);
        CHECK(std::filesystem::remove(path));
        CHECK(std::filesystem::remove(dir));
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
