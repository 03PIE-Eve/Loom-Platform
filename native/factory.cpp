/** @file factory.cpp
 * @brief 每个 DLL 绑定一个服务定义，协商只读声明，实例资源由本代上下文持有。
 */
#include <loom_platform/plugins.hpp>
#include <plugin_runtime/module/qt_plugin.hpp>

namespace loom::platform {
/** @brief 由需要宿主依赖的插件在自己的装配单元实现。 */
Plugin nativePlugin();

/** @brief 每次创建独立业务对象，激活错误原样交给宿主。 */
class ServiceInstance final : public QObject, public pr::module::IQtInstanceV1 {
    Q_OBJECT
    Q_INTERFACES(plugin_runtime::module::IQtInstanceV1)
public:
    /** @brief 在真实实例上运行与便携测试相同的激活入口。 */
    pr::Task<void> activate(pr::Context ctx) override { return LOOM_ENTRY().activate(std::move(ctx)); }
};

/** @brief 工厂只识别本包身份，不缓存数据库、账本或调用者。 */
class ServiceFactory final : public QObject, public pr::module::IQtPluginV1, public pr::module::IQtServicePluginV1 {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "org.pluginruntime.IQtPluginV1/1.0" FILE "plugin_runtime_plugin_metadata.json")
    Q_INTERFACES(plugin_runtime::module::IQtPluginV1 plugin_runtime::module::IQtServicePluginV1)
public:
    /** @brief 使用 SDK 生成的唯一插件标识。 */
    QStringList pluginIds() const override { return {QStringLiteral(PLUGIN_RUNTIME_QT_UI_PLUGIN_ID)}; }
    /** @brief 创建实例前告知宿主全部类型化依赖和输出。 */
    pr::module::QtServices services(const QString& id) const override
    {
        if (!pluginIds().contains(id)) return {};
        auto plugin = LOOM_ENTRY();
        return {std::move(plugin.dependencies), std::move(plugin.outputs)};
    }
    /** @brief 所有权移交宿主，根对象不保留实例。 */
    QObject* create(const QString& id) override { return pluginIds().contains(id) ? new ServiceInstance : nullptr; }
};
} // namespace loom::platform

#include "factory.moc"
