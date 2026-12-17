/** @file storage.cpp
 * @brief 独立临时库测试，覆盖授权命名空间、版本冲突回滚和重开。
 */
#include "loom_platform/plugins.hpp"
#include <plugin_runtime/kernel.hpp>
#include <plugin_runtime/testing/fake_scheduler.hpp>
#include <chrono>
#include <iostream>
#include <stdexcept>

using namespace loom::platform;
namespace {
#define CHECK(condition) do { if (!(condition)) throw std::runtime_error(#condition); } while (false)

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
    kernel.mount(kernel.registerRuntime("store", module).value()).value();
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
    auto closing = kernel.close();
    scheduler->runUntilIdle().value();
    CHECK(closing.tryResult()->value().quiescent);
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
        run(path, true);
        run(path, false);
        CHECK(std::filesystem::remove(path));
        CHECK(std::filesystem::remove(dir));
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
