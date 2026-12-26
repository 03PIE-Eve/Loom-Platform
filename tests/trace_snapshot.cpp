/** @file trace_snapshot.cpp
 * @brief 验收追踪上限、编号精度、异常模式和宿主缓冲区边界。
 */
#include "../native/trace_snapshot.hpp"
#include <iostream>
#include <stdexcept>

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)
using namespace loom::platform;

namespace {
/** @brief 借用的数据只在同步解码期间有效。 */
PluginRuntimeBytesV1 bytes(const QByteArray& input)
{
    return {reinterpret_cast<const std::uint8_t*>(input.constData()), static_cast<std::uint64_t>(input.size())};
}

/** @brief 将超出双精度整数范围的事件连续写过容量，再逐条核对原始标识和顺序。 */
void validate()
{
    PluginRuntimeStateSchemaV1 schema{};
    schema.struct_size = sizeof(schema);
    schema.version = snapshot::version;
    schema.id_size = sizeof(snapshot::schemaId) - 1;
    std::memcpy(schema.id, snapshot::schemaId, schema.id_size);
    TraceBuffer buffer;
    CHECK(snapshot::encode(buffer) == "[]");
    const auto high = UINT64_MAX;
    for (std::size_t i = 0; i <= TraceBuffer::capacity; ++i)
        buffer.append({pr::OperationId(high - i), {pr::InstanceId(high), high}, "operation.check",
                       static_cast<Stage>(i % 6)});
    const auto encoded = snapshot::encode(buffer);
    auto copy = snapshot::decode(&schema, bytes(encoded));
    CHECK(copy && snapshot::encode(*copy) == encoded);
    const auto previous = copy;
    CHECK(snapshot::restore(copy, &schema, bytes("invalid")) == PLUGIN_RUNTIME_E_INVALID_ARGUMENT);
    CHECK(copy == previous && snapshot::encode(*copy) == encoded);
    CHECK(snapshot::restore(copy, &schema, bytes(encoded)) == PLUGIN_RUNTIME_OK);
    CHECK(copy != previous && snapshot::encode(*copy) == encoded);
    const auto records = copy->recent();
    CHECK(records.size() == TraceBuffer::capacity);
    for (std::size_t i = 0; i < records.size(); ++i) {
        CHECK(records[i].operation.value() == high - 1 - i);
        CHECK(records[i].actor.instance.value() == high && records[i].actor.epoch == high);
        CHECK(records[i].capability == "operation.check" && records[i].stage == static_cast<Stage>((i + 1) % 6));
    }

    auto oversized = QJsonDocument::fromJson(encoded).array();
    oversized.append(oversized.first());
    CHECK(!snapshot::decode(&schema, bytes(QJsonDocument(oversized).toJson())));
    for (const auto* invalid : {"", "null", "{}", "[{}]", R"([["0","1","1","task",1]])",
                                R"([["18446744073709551616","1","1","task",1]])",
                                R"([["1",1,"1","task",1]])", R"([["1","1","-1","task",1]])",
                                R"([["1","1","1","bad/name",2]])", R"([["1","1","1","task",0.5]])",
                                R"([["1","1","1","task",6]])", R"([["1","1","1","task",0,"payload"]])"})
        CHECK(!snapshot::decode(&schema, bytes(invalid)));
    ++schema.version;
    CHECK(!snapshot::decode(&schema, bytes(encoded)));
    schema.version = snapshot::version;
    ++schema.id[0];
    CHECK(!snapshot::decode(&schema, bytes(encoded)));
    std::uint8_t dest[3] = {1, 2, 3};
    PluginRuntimeStateBufferV1 out{sizeof(PluginRuntimeStateBufferV1), 0, dest, 2, 0};
    CHECK(snapshot::write(&out, encoded) == PLUGIN_RUNTIME_E_LIMIT && !out.size && dest[0] == 1);
    CHECK(snapshot::write(&out, "[]") == PLUGIN_RUNTIME_OK && out.size == 2 && dest[2] == 3);
}
} // namespace

/** @brief 任何断言失败均返回非零退出码。 */
int main()
{
    try { validate(); return 0; }
    catch (const std::exception& error) { std::cerr << error.what() << std::endl; return 1; }
}
