/** @file trace_snapshot.hpp
 * @brief 进程内状态只包含有界的追踪元数据，编号以十进制文本表示以保留 64 位精度。
 */
#pragma once
#include <loom_platform/plugins.hpp>
#include <plugin_runtime_abi/state.h>
#include <QJsonArray>
#include <QJsonDocument>
#include <cstring>

namespace loom::platform::snapshot {
inline constexpr char schemaId[] = "loom.platform.observability.events";
inline constexpr std::uint32_t version = 1;

/** @brief 激活前按完整快照替换实例缓存，失败时保留原缓存。 */
PluginRuntimeStatus restore(std::shared_ptr<TraceBuffer>& buffer, const PluginRuntimeStateSchemaV1* schema,
                            PluginRuntimeBytesV1 json) noexcept;

/** @brief 按记录的先后顺序保存纯值。V1 使用固定的五列，避免把业务对象带过 DLL 边界。 */
inline QByteArray encode(const Traces& traces)
{
    QJsonArray values;
    for (const auto& record : traces.recent()) {
        values.append(QJsonArray{QString::number(record.operation.value()), QString::number(record.actor.instance.value()),
                                 QString::number(record.actor.epoch), QString::fromStdString(record.capability),
                                 static_cast<int>(record.stage)});
    }
    return QJsonDocument(values).toJson(QJsonDocument::Compact);
}

/** @brief 拒绝无效编号、符号、前导零和上溢。 */
inline bool identity(const QJsonValue& field, std::uint64_t& value)
{
    const auto digits = field.toString();
    bool ok = false;
    value = digits.toULongLong(&ok);
    return ok && value && digits == QString::number(value);
}

/** @brief 只接受原模式和合法事件，所有行通过后才交给业务实例。 */
inline std::shared_ptr<TraceBuffer> decode(const PluginRuntimeStateSchemaV1* schema, PluginRuntimeBytesV1 bytes)
{
    if (!schema || schema->struct_size != sizeof(*schema) || schema->version != version || schema->reserved ||
        schema->id_size != sizeof(schemaId) - 1 || std::memcmp(schema->id, schemaId, sizeof(schemaId) - 1) != 0 ||
        !bytes.data || !bytes.size || bytes.size > PLUGIN_RUNTIME_STATE_MAX_JSON_BYTES)
        return {};
    const auto input = QByteArray::fromRawData(reinterpret_cast<const char*>(bytes.data), static_cast<int>(bytes.size));
    const auto document = QJsonDocument::fromJson(input);
    if (!document.isArray() || document.array().size() > static_cast<int>(TraceBuffer::capacity)) return {};
    auto restored = std::make_shared<TraceBuffer>();
    for (const auto& entry : document.array()) {
        const auto row = entry.toArray();
        std::uint64_t operation, actor, epoch;
        if (row.size() != 5 || !identity(row.at(0), operation) || !identity(row.at(1), actor) ||
            !identity(row.at(2), epoch)) return {};
        const auto name = row.at(3).toString().toStdString();
        const int stage = row.at(4).toInt(-1);
        if (name.empty() || name.size() > 64 ||
            name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.") != std::string::npos ||
            stage < 0 || stage > static_cast<int>(Stage::Stale)) return {};
        restored->append({pr::OperationId(operation), {pr::InstanceId(actor), epoch}, name, static_cast<Stage>(stage)});
    }
    return restored;
}

/** @brief 不保留宿主缓冲区地址，容量不足时不写入任何字节。 */
inline PluginRuntimeStatus write(PluginRuntimeStateBufferV1* output, const QByteArray& bytes)
{
    if (!output || output->struct_size != sizeof(*output) || !output->data || output->reserved)
        return PLUGIN_RUNTIME_E_INVALID_ARGUMENT;
    output->size = 0;
    const auto length = static_cast<std::uint64_t>(bytes.size());
    if (length > output->capacity || length > PLUGIN_RUNTIME_STATE_MAX_JSON_BYTES) return PLUGIN_RUNTIME_E_LIMIT;
    std::memcpy(output->data, bytes.constData(), static_cast<std::size_t>(length));
    output->size = length;
    return PLUGIN_RUNTIME_OK;
}
} // namespace loom::platform::snapshot
