#pragma once

#include <auralis/ui_command.h>

#include <QList>
#include <QString>

#include <memory>
#include <vector>

namespace auralis::core {

/// 登記的指令（指令面板用）。呼叫端只用 id 操作，拿不到指令的函式物件，
/// 所以模組的指令收回之後不可能再呼叫到它。只在 UI 執行緒使用。
class CommandRegistry {
public:
    /// 不用問模組就知道的部分。
    struct Info {
        QString id;
        QString title;
        QStringList aliases;
        int order = 0;
        /// 有第二層選項：用 requestOptions 與 choose，不用 run。
        bool hasOptions = false;
    };

    /// owner 是登記的模組代碼，核心自己登記的是空字串。
    void add(const QString& owner, UiCommand command);
    /// 收回這個模組登記的指令；之後才到的第二層選項丟掉。
    void releaseOwner(const QString& owner);

    /// 依 order 排好的全部指令。
    QList<Info> list() const;
    /// 目前的值；每次呼叫都問指令。沒有這個指令、沒有給或丟例外時空字串。
    QString value(const QString& id) const;
    /// 現在能不能用；每次呼叫都問指令。沒有這個指令或丟例外時 false。
    bool isEnabled(const QString& id) const;

    /// 執行；沒有這個指令、現在不能用、沒有 run 或丟例外時回傳 false。
    bool run(const QString& id) const;
    /// 要第二層選項，經 reply 交回（可能馬上，也可能之後）；沒有第二層、不能用或丟例外時回傳
    /// false。
    bool requestOptions(const QString& id, UiCommandOptionsReply reply) const;
    /// 選了第二層的一項。
    bool choose(const QString& id, const QString& optionId) const;

private:
    struct Entry {
        QString owner;
        /// 呼叫時另外持有一份，函式裡重新登記同一個 id 也不會拆掉正在執行的函式。
        std::shared_ptr<const UiCommand> command;
    };
    std::shared_ptr<const UiCommand> find(const QString& id) const;
    std::shared_ptr<const UiCommand> findEnabled(const QString& id) const;

    std::vector<Entry> m_entries;
};

} // namespace auralis::core
