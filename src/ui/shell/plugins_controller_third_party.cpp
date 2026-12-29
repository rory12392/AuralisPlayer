// 外掛分區的第三方外掛流程（US-25，T-178）：匯入時的分流（官方、介面版本不相容、第三方先看警告）、
// 「檔案已變更」的重新確認，與啟動時自動停用的通知。單檔行數上限，從 plugins_controller.cpp 分出。
#include "shell/plugins_controller.h"

#include <QDir>
#include <QStringList>

#include <utility>

namespace auralis::ui {

void PluginsController::importManifest(const QString& path) {
    if (!m_backend.inspect) {
        finish(m_backend.importPlugin(path));
        return;
    }
    const auto inspected = m_backend.inspect(path);
    if (!inspected) {
        finish(inspected.error());
        return;
    }
    const core::PluginInspection& info = inspected.value();
    if (info.official) {
        // 官方 id 照舊比對官方雜湊（不符時「檔案不符」），不開第三方的警告
        finish(m_backend.importPlugin(path));
    } else if (info.abi != info.appAbi) {
        finish(Error{tr("無法匯入「%1」：介面版本不相容（外掛 %2，程式 %3）。")
                         .arg(info.name)
                         .arg(info.abi)
                         .arg(info.appAbi)});
    } else if (!info.importable) {
        finish(Error{info.reason});
    } else {
        emit thirdPartyConfirmRequested(confirmRequest(QStringLiteral("install"), info, path));
    }
}

void PluginsController::requestReconfirm(const QString& id) {
    for (const auto& status : m_backend.list()) {
        if (status.id != id) {
            continue;
        }
        const QString path =
            QDir::toNativeSeparators(status.folder + QStringLiteral("/plugin.json"));
        const auto inspected = m_backend.inspect(path);
        if (!inspected) {
            finish(inspected.error());
            return;
        }
        if (!inspected.value().importable) {
            // 現在的內容不能確認（例：檔案太大、有連結）：直接寫原因，不讓使用者白確認一次
            finish(Error{inspected.value().reason});
            return;
        }
        emit thirdPartyConfirmRequested(
            confirmRequest(QStringLiteral("reconfirm"), inspected.value(), path));
        return;
    }
}

void PluginsController::confirmThirdParty(const QVariantMap& request) {
    // 使用者看到的那一份：對話框開著的時候外掛被改了，外掛管理會拒絕
    const core::PluginConfirmation confirmed{
        request.value(QStringLiteral("id")).toString(),
        request.value(QStringLiteral("digest")).toString().toLatin1()};
    if (request.value(QStringLiteral("mode")).toString() == QLatin1String("reconfirm")) {
        finish(m_backend.reconfirm(confirmed));
    } else {
        finish(m_backend.importThirdParty(request.value(QStringLiteral("manifest")).toString(),
                                          confirmed));
    }
}

QString PluginsController::autoDisabledText(const QList<core::AutoDisabledPlugin>& plugins) {
    QStringList initFailed;
    QStringList suspected;
    for (const auto& plugin : plugins) {
        (plugin.kind == core::PluginCrashKind::SuspectedCrash ? suspected : initFailed)
            .append(plugin.name.isEmpty() ? plugin.id : plugin.name);
    }
    const QString separator = tr("、");
    QString text;
    if (!initFailed.isEmpty()) {
        text += tr("外掛「%1」上次啟動時沒有完成初始化，已停用。").arg(initFailed.join(separator));
    }
    if (!suspected.isEmpty()) {
        text += tr("程式上次在播放中異常結束，當時使用中的第三方外掛「%1」已先停用。")
                    .arg(suspected.join(separator));
    }
    return text;
}

void PluginsController::announceAutoDisabled(Notifier& notifier,
                                             std::function<void()> openSettings) const {
    const auto plugins =
        m_backend.autoDisabled ? m_backend.autoDisabled() : QList<core::AutoDisabledPlugin>{};
    if (plugins.isEmpty()) {
        return;
    }
    notifier.notify(autoDisabledText(plugins), Notifier::Kind::Error, tr("外掛設定"),
                    std::move(openSettings));
}

} // namespace auralis::ui
