/** @file consent.cpp
 * @brief 在工作台线程异步审阅精确参数。任一方退役时拒绝尚未确认的请求。
 */
#include "origin.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <QDialog>
#include <QDialogButtonBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>
#include <QTimer>

namespace loom::platform {
namespace {
/** @brief 转义换行及控制字符，无法无损解码的字节串以十六进制显示。 */
QString quoted(const std::string& text)
{
    const auto bytes = QByteArray::fromStdString(text);
    const auto value = QString::fromUtf8(bytes);
    if (value.toUtf8() != bytes) return "hex " + QString::fromLatin1(bytes.toHex());
    const auto json = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
    return QString::fromUtf8(json.mid(1, json.size() - 2));
}

/** @brief 保留整数与浮点的类型差异，不把 64 位整数转为浮点。 */
QString display(const Scalar& value)
{
    if (const auto* s = std::get_if<std::string>(&value)) return quoted(*s);
    if (const auto* i = std::get_if<std::int64_t>(&value)) return QString::number(static_cast<qlonglong>(*i));
    if (const auto* n = std::get_if<double>(&value)) return "number " + QString::number(*n, 'g', 17);
    return std::get<bool>(value) ? "true" : "false";
}

/** @brief 显示宿主查验的插件来源和本次作用范围，拒绝是默认选项。 */
void review(const pr::Context& owner, const pr::Context& actor, const Proposal& request, ConsentReply reply)
{
    const auto source = identity(owner.consume<Lookup>(originKey).value(), actor);
    if (!source) return reply(false);
    const auto& d = request.capability.descriptor;
    const auto effect = d.effect == EffectKind::Read ? "Read" : d.effect == EffectKind::Write ? "Write" : "External";
    QStringList lines{QString::fromStdString(*source),
        QStringLiteral("Instance %1   Epoch %2").arg(request.actor.instance.value()).arg(request.actor.epoch),
        QStringLiteral("%1   %2   %3.%4.%5").arg(effect, QString::fromStdString(d.id))
            .arg(d.version[0]).arg(d.version[1]).arg(d.version[2]), quoted(d.description)};
    for (const auto& permission : d.permissions) lines << "Permission  " + QString::fromStdString(permission);
    for (const auto& field : request.input) lines << QString::fromStdString(field.first) + " = " + display(field.second);

    auto dialog = std::make_unique<QDialog>();
    dialog->setWindowTitle(QStringLiteral("Allow this action once?"));
    auto* layout = new QVBoxLayout(dialog.get());
    auto* details = new QPlainTextEdit(lines.join('\n'), dialog.get());
    details->setReadOnly(true);
    layout->addWidget(details);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Yes | QDialogButtonBox::Cancel, dialog.get());
    buttons->button(QDialogButtonBox::Yes)->setAutoDefault(false);
    buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, dialog.get(), &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog.get(), &QDialog::reject);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setAttribute(Qt::WA_QuitOnClose, false);
    // 宿主要等在途调用排空后才执行清理回调。确认期间直接观察两端的业务门禁，避免相互等待。
    auto* watch = new QTimer(dialog.get());
    QObject::connect(watch, &QTimer::timeout, dialog.get(), [box = dialog.get(), owner, actor] {
        if (!owner.identity().hasValue() || !actor.identity().hasValue()) box->reject();
    });
    watch->start(100);
    auto accepted = std::make_shared<bool>(false);
    QObject::connect(dialog.get(), &QDialog::accepted, [accepted] { *accepted = true; });
    QObject::connect(dialog.get(), &QObject::destroyed, [accepted, reply = std::move(reply)] { reply(*accepted); });
    dialog.release()->open();
}
} // namespace

/** @brief 仅权限插件持有确认界面，申请者没有批准回调。 */
Plugin nativePlugin()
{
    auto plugin = permissionPlugin(review);
    plugin.dependencies.push_back(pr::ServiceRequirement::of<Lookup>(originKey));
    return plugin;
}
} // namespace loom::platform
