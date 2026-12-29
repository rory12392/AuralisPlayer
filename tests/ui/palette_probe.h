#pragma once

#include "ui/ui_registry_impl.h"

#include <auralis/library_query.h>

#include <QCoreApplication>
#include <QInputMethodEvent>
#include <QObject>
#include <QStringList>

#include <functional>
#include <utility>
#include <vector>

namespace auralis::test {

/// 指令面板的測試（tst_command_palette、test_palette_controller）用的假模組「PAL」：一個搜尋提供者
/// （曲目與專輯兩組，有「顯示全部結果」）、幾個指令。做過的事記在 log。
/// hold 為 true 時回覆先留著，release() 才交回，用來驗遲到的結果與選項。
class PaletteProbe : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool hold MEMBER hold)

public:
    bool hold = false;
    core::UiRegistryImpl* registry = nullptr;

    /// 以模組 PAL 的名義登記；remove() 照模組停下來時收回。
    Q_INVOKABLE void install() {
        SearchProvider provider;
        provider.id = QStringLiteral("library");
        provider.search = [this](const SearchQuery& query, SearchReply reply) {
            m_log.append(QStringLiteral("search ") + query.text);
            deliver([reply = std::move(reply), groups = groupsFor(query)] { reply(groups); });
        };
        provider.activate = [this](const QString& group, const QString& item, SearchAction action) {
            const char* names[] = {"play", "next", "queue"};
            m_log.append(QStringLiteral("%1 %2/%3")
                             .arg(QLatin1String(names[static_cast<int>(action)]), group, item));
        };
        provider.showAll = [this](const QString& text) {
            m_log.append(QStringLiteral("all ") + text);
        };
        registry->addSearchProviderFor(QStringLiteral("PAL"), std::move(provider));

        UiCommand run;
        run.id = QStringLiteral("test/run");
        run.title = QStringLiteral("測試指令");
        run.aliases = {QStringLiteral("Alpha")};
        run.order = 1;
        run.value = [] {
            return QStringLiteral("開啟");
        };
        run.run = [this] {
            m_log.append(QStringLiteral("run"));
        };
        registry->addCommandFor(QStringLiteral("PAL"), std::move(run));

        UiCommand options;
        options.id = QStringLiteral("test/options");
        options.title = QStringLiteral("測試清單…");
        options.order = 2;
        options.options = [this](UiCommandOptionsReply reply) {
            deliver([reply = std::move(reply)] {
                reply({{QStringLiteral("a"), QStringLiteral("甲"), QStringLiteral("第一個"), false},
                       {QStringLiteral("b"), QStringLiteral("乙"), {}, true}});
            });
        };
        options.choose = [this](const QString& id) {
            m_log.append(QStringLiteral("choose ") + id);
        };
        registry->addCommandFor(QStringLiteral("PAL"), std::move(options));

        UiCommand disabled;
        disabled.id = QStringLiteral("test/disabled");
        disabled.title = QStringLiteral("測試停用");
        disabled.order = 3;
        disabled.run = [this] {
            m_log.append(QStringLiteral("disabled"));
        };
        disabled.enabled = [] {
            return false;
        };
        registry->addCommandFor(QStringLiteral("PAL"), std::move(disabled));
    }
    Q_INVOKABLE void remove() { registry->releaseOwner(QStringLiteral("PAL")); }

    /// 交回第 index 個留著的回覆（之後的索引會往前移）。
    Q_INVOKABLE void release(int index = 0) {
        const auto reply = m_held.at(static_cast<std::size_t>(index));
        m_held.erase(m_held.begin() + index);
        reply();
    }
    /// 依留著的順序全部交回。
    void releaseAll() {
        while (heldCount() > 0) {
            release();
        }
    }
    Q_INVOKABLE int heldCount() const { return static_cast<int>(m_held.size()); }
    /// 模擬輸入法：組字中的字、選好的字（和 Windows 輸入法送來的事件相同種類）。
    Q_INVOKABLE void compose(QObject* field, const QString& preedit) {
        QInputMethodEvent event(preedit, {});
        QCoreApplication::sendEvent(field, &event);
    }
    Q_INVOKABLE void commit(QObject* field, const QString& text) {
        QInputMethodEvent event;
        event.setCommitString(text);
        QCoreApplication::sendEvent(field, &event);
    }
    /// 取出並清空紀錄。
    Q_INVOKABLE QString takeLog() { return std::exchange(m_log, {}).join(QStringLiteral("; ")); }
    Q_INVOKABLE void reset() {
        hold = false;
        m_held.clear();
        m_log.clear();
    }

private:
    void deliver(std::function<void()> reply) {
        if (hold) {
            m_held.push_back(std::move(reply));
        } else {
            reply();
        }
    }
    /// 曲目 1…30、專輯 1…2 裡名稱含這段文字的；曲目超過上限時不知道總數，和 LIB 一樣。
    static QList<SearchGroup> groupsFor(const SearchQuery& query) {
        const auto collect = [&](const QString& prefix, int count, SearchGroup group) {
            int found = 0;
            for (int i = 1; i <= count; ++i) {
                const QString title = prefix + QString::number(i);
                if (!normalizeSearchText(title).contains(normalizeSearchText(query.text))) {
                    continue;
                }
                if (++found <= query.limit) {
                    group.items.append({QString::number(i),
                                        title,
                                        QStringLiteral("藝人"),
                                        QStringLiteral("FLAC 44.1 / 16　3:00"),
                                        {}});
                }
            }
            if (group.total != -1 || found <= query.limit) {
                group.total = found;
            }
            return group;
        };
        return {collect(QStringLiteral("曲目 "), 30,
                        {QStringLiteral("tracks"), QStringLiteral("曲目"), 10, -1, {}}),
                collect(QStringLiteral("專輯 "), 2,
                        {QStringLiteral("albums"), QStringLiteral("專輯與藝人"), 20, 0, {}})};
    }

    QStringList m_log;
    std::vector<std::function<void()>> m_held;
};

} // namespace auralis::test
