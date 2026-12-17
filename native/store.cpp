/** @file store.cpp
 * @brief 由当前用户的工作台数据目录和工作区来源确定数据库与业务命名空间。
 */
#include "origin.hpp"
#include <QDir>
#include <QStandardPaths>

namespace loom::platform {
/** @brief 在实例激活时创建专用目录，具体读写时再核对调用代。 */
Plugin nativePlugin()
{
    auto plugin = storagePlugin([](const pr::Context& owner) -> StorageOptions {
        const auto root = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        const auto folder = QStringLiteral("org.loom.platform.storage");
        if (root.isEmpty() || !QDir(root).mkpath(folder)) return {};
        const auto db = QDir(root).filePath(folder + "/records.sqlite");
        const auto ref = owner.consume<Lookup>(originKey).value();
        return {std::filesystem::u8path(db.toStdString()), [ref](const pr::Context& actor) {
            return identity(ref, actor);
        }};
    });
    plugin.dependencies.push_back(pr::ServiceRequirement::of<Lookup>(originKey));
    return plugin;
}
} // namespace loom::platform
