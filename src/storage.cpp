/** @file storage.cpp
 * @brief 通过 SQLite 短事务和乐观修订验证提供小型持久记录。拒绝非授权命名空间。
 */
#include "loom_platform/plugins.hpp"
#include "internal.hpp"
#include <sqlite3.h>
#include <limits>
#include <set>

namespace loom::platform {
namespace {
using Connection = std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)>;
using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
using Read = pr::Result<std::optional<Value>>;
using Write = pr::Result<void>;
using Owners = std::map<pr::RuntimeId, std::string>;

/** @brief 统一存储错误，向调用者隐藏本机文件路径。 */
pr::ErrorInfo ioError()
{
    return pr::makeError(pr::ErrorCode::ConfigIo, "storage unavailable");
}

/** @brief 绑定命名空间与键，键值使用参数传递以支持二进制内容。 */
Statement prepare(sqlite3* database, const char* sql, const std::string& space, const std::string& key)
{
    sqlite3_stmt* raw = nullptr;
    const int code = sqlite3_prepare_v2(database, sql, -1, &raw, nullptr);
    Statement statement(raw, sqlite3_finalize);
    if (code != SQLITE_OK || sqlite3_bind_text(raw, 1, space.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK ||
        sqlite3_bind_text(raw, 2, key.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK) statement.reset();
    return statement;
}

/** @brief 逻辑键不允许内含零字节，以保证绑定和唯一性校验一致。 */
bool validKey(const std::string& key)
{
    return !key.empty() && key.size() <= 256 && key.find('\0') == std::string::npos;
}

/** @brief 持有本次服务激活唯一的数据库连接。 */
class Store final : public Storage {
public:
    /** @brief 只接受已经成功迁入专用表结构的连接。 */
    Store(Connection connection, Owners owners) : db_(std::move(connection)), owners_(std::move(owners)) {}

    /** @brief 按调用者的真实运行定义限定读取范围。 */
    Read read(const pr::Context& owner, const std::string& key) const override
    {
        auto space = scope(owner);
        if (!space || !validKey(key)) return Read::failure(detail::error("storage.read", "invalid namespace or key"));
        auto statement = prepare(db_.get(), "SELECT rev, payload FROM entries WHERE ns=?1 AND name=?2", *space, key);
        if (!statement) return Read::failure(ioError());
        auto* row = statement.get();
        const int code = sqlite3_step(row);
        if (code == SQLITE_DONE) return Read::success(std::nullopt);
        if (code != SQLITE_ROW || sqlite3_column_type(row, 0) != SQLITE_INTEGER ||
            sqlite3_column_int64(row, 0) <= 0 || sqlite3_column_type(row, 1) != SQLITE_BLOB)
            return Read::failure(ioError());
        const auto* data = static_cast<const char*>(sqlite3_column_blob(row, 1));
        const auto size = sqlite3_column_bytes(row, 1);
        if (size > 1024 * 1024 || (size && !data)) return Read::failure(ioError());
        return Read::success(Value{static_cast<std::uint64_t>(sqlite3_column_int64(row, 0)),
                                  std::string(data ? data : "", static_cast<std::size_t>(size))});
    }

    /** @brief 批次限制为 64 个键、合计 1 MiB，不在事务中调用插件代码。 */
    Write commit(const pr::Context& owner, const std::vector<Mutation>& changes) override
    {
        auto space = scope(owner);
        if (!space || changes.empty() || changes.size() > 64)
            return Write::failure(detail::error("storage.write", "invalid namespace or batch"));
        std::set<std::string> keys;
        std::size_t room = 1024 * 1024;
        for (const auto& change : changes) {
            if (!validKey(change.key) || !keys.insert(change.key).second ||
                change.expected >= static_cast<std::uint64_t>(std::numeric_limits<sqlite3_int64>::max()) ||
                change.bytes.size() > room)
                return Write::failure(detail::error("storage.write", "invalid mutation"));
            room -= change.bytes.size();
        }
        auto* db = db_.get();
        if (sqlite3_exec(db, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) != SQLITE_OK)
            return Write::failure(ioError());
        auto revert = [](sqlite3* connection) { sqlite3_exec(connection, "ROLLBACK", nullptr, nullptr, nullptr); };
        std::unique_ptr<sqlite3, decltype(revert)> rollback(db, revert);
        for (const auto& change : changes) {
            auto stmt = prepare(db, change.expected
                ? "UPDATE entries SET payload=?3, rev=rev+1 WHERE ns=?1 AND name=?2 AND rev=?4"
                : "INSERT INTO entries(ns,name,rev,payload) VALUES(?1,?2,1,?3) ON CONFLICT(ns,name) DO NOTHING",
                *space, change.key);
            if (!stmt || sqlite3_bind_blob(stmt.get(), 3, change.bytes.c_str(),
                                           static_cast<int>(change.bytes.size()), SQLITE_TRANSIENT) != SQLITE_OK ||
                (change.expected && sqlite3_bind_int64(stmt.get(), 4, static_cast<sqlite3_int64>(change.expected))
                                   != SQLITE_OK) ||
                sqlite3_step(stmt.get()) != SQLITE_DONE) return Write::failure(ioError());
            if (sqlite3_changes(db) != 1)
                return Write::failure(pr::makeError(pr::ErrorCode::ConfigConflict, "revision mismatch"));
        }
        if (sqlite3_exec(db, "COMMIT", nullptr, nullptr, nullptr) != SQLITE_OK)
            return Write::failure(ioError());
        (void)rollback.release();
        return Write::success();
    }

private:
    /** @brief 路径与命名空间都由可信装配端注入，不接受请求参数覆盖。 */
    const std::string* scope(const pr::Context& actor) const
    {
        auto source = actor.source();
        if (!source.hasValue() || source.value().replacement) return nullptr;
        auto found = owners_.find(source.value().runtime);
        return found == owners_.end() ? nullptr : &found->second;
    }
    Connection db_;
    Owners owners_;
};
} // namespace

pr::Runtime storagePlugin(std::filesystem::path database, Owners namespaces)
{
    return pr::Runtime([database = std::move(database), namespaces = std::move(namespaces)](pr::Context ctx) {
        if (!database.is_absolute()) return pr::failedTask(detail::error("storage.path", "absolute path required"));
        std::set<std::string> unique;
        for (const auto& entry : namespaces) {
            if (!entry.first.valid() || !validKey(entry.second) || !unique.insert(entry.second).second)
                return pr::failedTask(detail::error("storage.owners", "invalid or shared namespace"));
        }
        sqlite3* raw = nullptr;
        const int code = sqlite3_open_v2(database.u8string().c_str(), &raw,
                                         SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
        Connection db(raw, sqlite3_close_v2);
        if (code != SQLITE_OK || sqlite3_exec(raw,
            "CREATE TABLE IF NOT EXISTS entries(ns TEXT NOT NULL, name TEXT NOT NULL, "
            "rev INTEGER NOT NULL CHECK(rev>0), payload BLOB NOT NULL, PRIMARY KEY(ns,name)) WITHOUT ROWID",
            nullptr, nullptr, nullptr) != SQLITE_OK) return pr::failedTask(ioError());
        auto result = ctx.provide<Storage>(storageKey, std::make_shared<Store>(std::move(db), namespaces));
        return result.hasValue() ? pr::completedTask() : pr::failedTask(result.error());
    }, {}, {pr::ServiceOutput::of<Storage>(storageKey)});
}
} // namespace loom::platform
