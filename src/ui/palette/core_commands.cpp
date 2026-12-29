#include "palette/core_commands.h"

#include "shell/library_controller.h"
#include "shell/output_controller.h"
#include "shell/settings_catalog.h"
#include "theme/theme_controller.h"
#include "ui/ui_registry_impl.h"

#include <auralis/notifier.h>

#include <QCoreApplication>
#include <QHash>
#include <QPointer>
#include <QVariantMap>

#include <memory>

namespace auralis::ui {

namespace {

QString tr(const char* text) {
    return QCoreApplication::translate("CoreCommands", text);
}

QString field(const QVariant& device, const char* name) {
    return device.toMap().value(QLatin1String(name)).toString();
}

/// 裝置列轉成選項。id 用路徑、裝置名與同名的第幾個，不用列號：選的時候清單可能已經重新列舉過。
QList<UiCommandOption> outputOptions(const OutputController& output) {
    QList<UiCommandOption> options;
    QHash<QString, int> seen;
    const QVariantList devices = output.devices();
    for (const QVariant& device : devices) {
        const QString path = field(device, "path");
        const QString name = field(device, "device");
        const QString note = field(device, "note");
        const QString key = path + QLatin1Char('\n') + name;
        options.append({key + QLatin1Char('\n') + QString::number(seen[key]++), name,
                        note.isEmpty() ? path : path + QStringLiteral(" · ") + note,
                        device.toMap().value(QStringLiteral("selected")).toBool()});
    }
    return options;
}

void selectOutput(OutputController& output, Notifier& notifier, const QString& optionId) {
    const auto options = outputOptions(output);
    for (int row = 0; row < options.size(); ++row) {
        if (options.at(row).id != optionId) {
            continue;
        }
        output.select(row);
        // 選不了（例：被其他程式佔用）時不切換，原因在那一列上；面板已經關了，改用通知說
        const QVariant device = output.devices().value(row);
        if (field(device, "noteTone") == QLatin1String("signal")) {
            notifier.notify(
                tr("沒有切換到「%1」：%2").arg(field(device, "device"), field(device, "note")),
                Notifier::Kind::Error);
        }
        return;
    }
    notifier.notify(tr("這個輸出裝置已經不在"), Notifier::Kind::Error);
}

void addOutputCommand(core::UiRegistryImpl& registry, Notifier& notifier,
                      OutputController& output) {
    UiCommand command;
    command.id = QStringLiteral("output/device");
    command.title = tr("輸出裝置…");
    command.aliases = {tr("切換輸出"), tr("音效裝置"), QStringLiteral("output device"),
                       QStringLiteral("WASAPI"), QStringLiteral("ASIO")};
    command.order = 10;
    // 和上排的輸出按鈕同一個名稱；裝置還沒列舉過也有
    command.value = [&output] {
        return output.deviceName();
    };
    // 先給手上的清單，同時重新列舉（和輸出面板打開時一樣）；列舉完再給一次。
    // 每次要選項只留一個監聽，過期的回覆由面板丟掉
    command.options = [&output, watcher = std::make_shared<QPointer<QObject>>()](
                          const UiCommandOptionsReply& reply) {
        delete watcher->data();
        *watcher = new QObject(&output);
        QObject::connect(&output, &OutputController::devicesChanged, *watcher,
                         [&output, reply] { reply(outputOptions(output)); });
        if (const auto options = outputOptions(output); !options.isEmpty()) {
            reply(options);
        }
        output.refreshDevices();
    };
    command.choose = [&output, &notifier](const QString& optionId) {
        selectOutput(output, notifier, optionId);
    };
    registry.addCommand(std::move(command));
}

void addAppearanceCommands(core::UiRegistryImpl& registry, ThemeController& theme) {
    struct Choice {
        QString mode;
        QString title;
        QStringList aliases;
    };
    const QList<Choice> choices{{QStringLiteral("void"),
                                 tr("外觀：深色"),
                                 {tr("主題"), tr("暗色"), QStringLiteral("dark theme")}},
                                {QStringLiteral("paper"),
                                 tr("外觀：淺色"),
                                 {tr("主題"), tr("亮色"), QStringLiteral("light theme")}},
                                {QStringLiteral("system"),
                                 tr("外觀：跟隨系統"),
                                 {tr("主題"), tr("自動"), QStringLiteral("system theme")}}};
    int order = 30;
    for (const Choice& choice : choices) {
        UiCommand command;
        command.id = QStringLiteral("appearance/") + choice.mode;
        command.title = choice.title;
        command.aliases = choice.aliases;
        command.order = order++;
        command.run = [&theme, mode = choice.mode] {
            theme.setMode(mode);
        };
        command.value = [&theme, mode = choice.mode] {
            return theme.mode() == mode ? tr("目前") : QString();
        };
        registry.addCommand(std::move(command));
    }
}

void addRescanCommand(core::UiRegistryImpl& registry, LibraryController& library) {
    UiCommand command;
    command.id = QStringLiteral("library/rescan");
    command.title = tr("重新掃描音樂庫");
    command.aliases = {tr("更新音樂庫"), QStringLiteral("rescan library")};
    command.order = 40;
    command.run = [&library] {
        library.rescan();
    };
    command.enabled = [&library] {
        return library.hasFolders() && !library.scanning();
    };
    command.value = [&library] {
        return library.scanning()     ? tr("正在掃描")
               : library.hasFolders() ? QString()
                                      : tr("還沒有音樂資料夾");
    };
    registry.addCommand(std::move(command));
}

/// 每個設定分區一個指令；同 id 再登記是取代，所以分區有變動時整批重來。
void addSettingsCommands(core::UiRegistryImpl& registry, Navigator& navigator) {
    int order = 50;
    const QVariantList sections = SettingsCatalog::merged(registry.settingsSections());
    for (const QVariant& section : sections) {
        const QString id = field(section, "id");
        UiCommand command;
        command.id = QStringLiteral("settings/") + id;
        command.title = tr("開啟設定：%1").arg(field(section, "title"));
        command.aliases = {QStringLiteral("settings"), id};
        command.order = order++;
        command.run = [&navigator, id] {
            navigator.open(QStringLiteral("settings"), {{QStringLiteral("section"), id}});
        };
        registry.addCommand(std::move(command));
    }
}

} // namespace

void registerCoreCommands(core::UiRegistryImpl& registry, Navigator& navigator, Notifier& notifier,
                          OutputController& output, LibraryController& library,
                          ThemeController& theme) {
    addOutputCommand(registry, notifier, output);
    addAppearanceCommands(registry, theme);
    addRescanCommand(registry, library);
    addSettingsCommands(registry, navigator);
    // 模組在這之後才啟動、登記設定分區
    QObject::connect(&registry, &core::UiRegistryImpl::changed, &output,
                     [&registry, &navigator] { addSettingsCommands(registry, navigator); });
}

} // namespace auralis::ui
