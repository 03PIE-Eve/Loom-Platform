/** @file trace_restore.cpp
 * @brief 仅在实例导入时提交已解码的追踪快照，工厂预检不持有实例状态。
 */
#include "trace_snapshot.hpp"

namespace loom::platform::snapshot {
/** @brief 完整验证后一次替换缓存，不让异常越过 Qt 插件边界。 */
PluginRuntimeStatus restore(std::shared_ptr<TraceBuffer>& buffer, const PluginRuntimeStateSchemaV1* schema,
                            PluginRuntimeBytesV1 json) noexcept
{
    try {
        auto restored = decode(schema, json);
        if (!restored) return PLUGIN_RUNTIME_E_INVALID_ARGUMENT;
        buffer = std::move(restored);
        return PLUGIN_RUNTIME_OK;
    } catch (...) { return PLUGIN_RUNTIME_E_FAILED; }
}
} // namespace loom::platform::snapshot
