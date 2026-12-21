/** @file trace_factory.cpp
 * @brief 在契约 9 的既有 Qt 状态接口上交接追踪记录。每个实例独占本代缓存。
 */
#include "trace_snapshot.hpp"
#include <plugin_runtime/module/qt_plugin.hpp>
#include <plugin_runtime/module/qt_state_plugin.hpp>

namespace loom::platform {
/** @brief 状态恢复早于激活，订阅只随新上下文建立。 */
class TraceInstance final : public QObject, public pr::module::IQtInstanceV1, public pr::module::IQtStateInstanceV1 {
    Q_OBJECT
    Q_INTERFACES(plugin_runtime::module::IQtInstanceV1 plugin_runtime::module::IQtStateInstanceV1)
public:
    /** @brief 与直接挂载共用同一个发布入口。 */
    pr::Task<void> activate(pr::Context context) override
    {
        return tracePlugin(buffer_).activate(std::move(context));
    }
    /** @brief 只在冻结后导出，不处理事件和异步请求。 */
    PluginRuntimeStatus captureState(PluginRuntimeStateBufferV1* output) noexcept override
    {
        try { return snapshot::write(output, snapshot::encode(*buffer_)); }
        catch (...) { return PLUGIN_RUNTIME_E_FAILED; }
    }
    /** @brief 无效输入不会覆盖此前已校验的缓存。 */
    PluginRuntimeStatus restoreState(const PluginRuntimeStateSchemaV1* schema, PluginRuntimeBytesV1 json) noexcept override
    {
        try {
            auto restored = snapshot::decode(schema, json);
            if (!restored) return PLUGIN_RUNTIME_E_INVALID_ARGUMENT;
            buffer_ = std::move(restored);
            return PLUGIN_RUNTIME_OK;
        } catch (...) { return PLUGIN_RUNTIME_E_FAILED; }
    }
private:
    std::shared_ptr<TraceBuffer> buffer_ = std::make_shared<TraceBuffer>();
};

/** @brief 状态协商只接受本包 ID 和本版本声明，工厂不持有业务数据或观察者。 */
class TraceFactory final : public QObject, public pr::module::IQtPluginV1,
                           public pr::module::IQtServicePluginV1, public pr::module::IQtStatePluginV1 {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "org.pluginruntime.IQtPluginV1/1.0" FILE "plugin_runtime_plugin_metadata.json")
    Q_INTERFACES(plugin_runtime::module::IQtPluginV1 plugin_runtime::module::IQtServicePluginV1
                 plugin_runtime::module::IQtStatePluginV1)
public:
    /** @brief 只公布 SDK 声明的标识。 */
    QStringList pluginIds() const override { return {QStringLiteral(PLUGIN_RUNTIME_QT_UI_PLUGIN_ID)}; }
    /** @brief 目录为可选观察来源，无目录时仍可读取追踪。 */
    pr::module::QtServices services(const QString& id) const override
    {
        if (!pluginIds().contains(id)) return {};
        auto plugin = tracePlugin();
        return {std::move(plugin.dependencies), std::move(plugin.outputs)};
    }
    /** @brief 每个实例由加载器独占。 */
    QObject* create(const QString& id) override { return pluginIds().contains(id) ? new TraceInstance : nullptr; }
    /** @brief 使用固定长度的纯值模式，不修改宿主填写的结构头。 */
    PluginRuntimeStatus describeState(PluginRuntimeBytesV1 plugin, PluginRuntimeStateSchemaV1* output) noexcept override
    {
        if (!known(plugin)) return PLUGIN_RUNTIME_E_UNSUPPORTED;
        if (!output || output->struct_size != sizeof(*output)) return PLUGIN_RUNTIME_E_INVALID_ARGUMENT;
        output->version = snapshot::version;
        output->id_size = sizeof(snapshot::schemaId) - 1;
        std::memcpy(output->id, snapshot::schemaId, output->id_size);
        return PLUGIN_RUNTIME_OK;
    }
    /** @brief 审阅时先完整解析再写回规范值，失败时保留原代。 */
    PluginRuntimeStatus validateState(PluginRuntimeBytesV1 plugin, const PluginRuntimeStateSchemaV1* schema,
                                      PluginRuntimeBytesV1 json, PluginRuntimeStateBufferV1* output) noexcept override
    {
        if (!known(plugin)) return PLUGIN_RUNTIME_E_UNSUPPORTED;
        try {
            const auto events = snapshot::decode(schema, json);
            if (!events) return PLUGIN_RUNTIME_E_INVALID_ARGUMENT;
            return snapshot::write(output, snapshot::encode(*events));
        } catch (...) { return PLUGIN_RUNTIME_E_FAILED; }
    }

private:
    /** @brief 输入按实际字节比较，无需终止符。 */
    static bool known(PluginRuntimeBytesV1 id) noexcept
    {
        constexpr char expected[] = PLUGIN_RUNTIME_QT_UI_PLUGIN_ID;
        return id.data && id.size == sizeof(expected) - 1 && !std::memcmp(id.data, expected, sizeof(expected) - 1);
    }
};
} // namespace loom::platform

#include "trace_factory.moc"
