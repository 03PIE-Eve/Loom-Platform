/** @file publication.hpp
 * @brief 业务发布适配器只依赖契约和公开 Core。
 */
#pragma once
#include <loom_platform/contracts.hpp>

namespace loom::platform {
/** @brief 创建独立发布实例，显式消费业务服务与目录，保护普通业务的生命周期。 */
pr::Runtime publicationPlugin(pr::ServiceKey endpoint, CapabilityDescriptor descriptor);
} // namespace loom::platform
