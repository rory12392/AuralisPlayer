#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <functional>

namespace auralis {

/// 指令第二層清單的一項（例：一個輸出裝置）。
struct UiCommandOption {
    /// 選了以後原樣交給 UiCommand::choose。
    QString id;
    QString title;
    /// 補充說明，可以空白。
    QString description;
    /// 是不是目前選的那一個。
    bool current = false;
};

/// 交回第二層選項。只在 UI 執行緒呼叫，可以在 UiCommand::options 裡直接呼叫，也可以之後才呼叫；
/// 指令已經收回（模組停下來）或被取代之後才呼叫時不做事。
using UiCommandOptionsReply = std::function<void(const QList<UiCommandOption>& options)>;

/// 指令面板的一個指令，用 UiRegistry::addCommand 登記。文字由呼叫端用 tr() 翻好。
/// 執行緒：所有函式都由核心在 UI 執行緒呼叫，不能在裡面等（要等的工作丟到工作執行緒，
/// 做完用 queued 呼叫回到 UI 執行緒）。丟出的例外由核心接住、寫日誌，程式照常。
/// 模組停下來時核心收回它登記的指令，之後不再呼叫這些函式，所以可以捕捉模組自己的物件。
struct UiCommand {
    /// 例：output/device。重複的 id 後登記的取代先登記的。
    QString id;
    QString title;
    /// 搜尋用的別名（例：英文名稱），不顯示。
    QStringList aliases;
    /// 小的排前面。
    int order = 0;
    /// 執行。有第二層選項的指令可以不給。
    std::function<void()> run;
    /// 選填：目前的值（例：「深色」）；要顯示時才問，不保存。
    std::function<QString()> value;
    /// 選填：現在能不能用；沒有給時一律能用。要顯示或執行時才問，不保存。
    std::function<bool()> enabled;
    /// 選填：第二層選項。給了就要一起給 choose。
    std::function<void(UiCommandOptionsReply reply)> options;
    /// 使用者選了第二層的一項。
    std::function<void(const QString& optionId)> choose;
};

} // namespace auralis
