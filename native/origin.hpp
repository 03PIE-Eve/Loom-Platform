/** @file origin.hpp
 * @brief 权限与存储只接受当前工作区已安装包的实际身份。
 */
#pragma once
#include <loom_platform/plugins.hpp>
#include <plugin_runtime/module/origin.hpp>

namespace loom::platform {
using Lookup = pr::module::OriginLookup;
inline const pr::ServiceKey originKey{pr::module::workspaceOriginService};

/** @brief 模块和插件标识均不含斜线。此值只用于显示和数据库分区，不作文件路径。 */
inline std::optional<std::string> identity(const pr::ServiceRef<Lookup>& lookup, const pr::Context& actor)
{
    std::optional<std::string> name;
    const auto result = lookup.withService([&](const Lookup& resolve) {
        if (auto origin = resolve(actor)) name = origin->moduleId + "/" + origin->pluginId;
    });
    return result.hasValue() ? name : std::nullopt;
}
} // namespace loom::platform
