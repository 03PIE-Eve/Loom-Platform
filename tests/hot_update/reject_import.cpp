/** @file reject_import.cpp
 * @brief 仅链接进导入失败样本，保留正式工厂的状态协商、预检和业务激活。
 */
#include "../../native/trace_snapshot.hpp"

namespace loom::platform::snapshot {
/** @brief 区分收到有效快照后的导入故障和预检输入错误。 */
PluginRuntimeStatus restore(std::shared_ptr<TraceBuffer>&, const PluginRuntimeStateSchemaV1* schema,
                            PluginRuntimeBytesV1 json) noexcept
{
    try {
        return decode(schema, json) ? PLUGIN_RUNTIME_E_FAILED : PLUGIN_RUNTIME_E_INVALID_ARGUMENT;
    } catch (...) { return PLUGIN_RUNTIME_E_INVALID_ARGUMENT; }
}
} // namespace loom::platform::snapshot
