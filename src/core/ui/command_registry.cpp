#include "ui/command_registry.h"

#include "ui/guarded_call.h"

#include <algorithm>
#include <utility>

namespace auralis::core {

namespace {

QString describe(const UiCommand& command) {
    return QStringLiteral("指令 %1").arg(command.id);
}

} // namespace

void CommandRegistry::add(const QString& owner, UiCommand command) {
    std::erase_if(m_entries, [&](const Entry& entry) { return entry.command->id == command.id; });
    m_entries.push_back({owner, std::make_shared<const UiCommand>(std::move(command))});
    std::stable_sort(m_entries.begin(), m_entries.end(), [](const Entry& a, const Entry& b) {
        return a.command->order < b.command->order;
    });
}

void CommandRegistry::releaseOwner(const QString& owner) {
    std::erase_if(m_entries, [&](const Entry& entry) { return entry.owner == owner; });
}

QList<CommandRegistry::Info> CommandRegistry::list() const {
    QList<Info> infos;
    for (const auto& entry : m_entries) {
        const UiCommand& c = *entry.command;
        infos.append({c.id, c.title, c.aliases, c.order, static_cast<bool>(c.options)});
    }
    return infos;
}

QString CommandRegistry::value(const QString& id) const {
    QString text;
    const auto command = find(id);
    if (command && command->value) {
        guardedCall(describe(*command), [&] { text = command->value(); });
    }
    return text;
}

bool CommandRegistry::isEnabled(const QString& id) const {
    return findEnabled(id) != nullptr;
}

bool CommandRegistry::run(const QString& id) const {
    const auto command = findEnabled(id);
    return command && command->run && guardedCall(describe(*command), command->run);
}

bool CommandRegistry::requestOptions(const QString& id, UiCommandOptionsReply reply) const {
    const auto command = findEnabled(id);
    if (!command || !command->options) {
        return false;
    }
    // 指令被收回或取代之後，登記的那一份就不在了，遲到的選項丟掉
    const UiCommandOptionsReply guarded = [alive = std::weak_ptr<const UiCommand>(command),
                                           reply = std::move(reply)](const auto& options) {
        if (!alive.expired()) {
            reply(options);
        }
    };
    return guardedCall(describe(*command), [&] { command->options(guarded); });
}

bool CommandRegistry::choose(const QString& id, const QString& optionId) const {
    const auto command = findEnabled(id);
    return command && command->choose &&
           guardedCall(describe(*command), [&] { command->choose(optionId); });
}

std::shared_ptr<const UiCommand> CommandRegistry::find(const QString& id) const {
    const auto it = std::find_if(m_entries.begin(), m_entries.end(),
                                 [&](const Entry& entry) { return entry.command->id == id; });
    return it == m_entries.end() ? nullptr : it->command;
}

std::shared_ptr<const UiCommand> CommandRegistry::findEnabled(const QString& id) const {
    auto command = find(id);
    if (command && command->enabled) {
        bool enabled = false;
        guardedCall(describe(*command), [&] { enabled = command->enabled(); });
        if (!enabled) {
            return nullptr;
        }
    }
    return command;
}

} // namespace auralis::core
