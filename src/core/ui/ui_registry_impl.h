#pragma once

#include "ui/command_registry.h"

#include <auralis/navigator.h>
#include <auralis/ui_registry.h>

#include <QObject>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include <map>
#include <memory>
#include <vector>

namespace auralis::core {

/// UiRegistry 的實作。QML 讀屬性（每一項是 {id, title, source, order} 的 map，依 order 排序），
/// 所以模組在主視窗建立之後才登記也會立刻出現。只在 UI 執行緒使用。
class UiRegistryImpl final : public QObject, public UiRegistry {
    Q_OBJECT
    Q_PROPERTY(QVariantList sidebarPages READ sidebarPages NOTIFY changed)
    Q_PROPERTY(QVariantList topTabs READ topTabs NOTIFY changed)
    Q_PROPERTY(QVariantList sidebarSections READ sidebarSections NOTIFY changed)
    Q_PROPERTY(QVariantList panels READ panels NOTIFY changed)
    Q_PROPERTY(QVariantList settingsSections READ settingsSections NOTIFY changed)
    Q_PROPERTY(QVariantList outputPanelSections READ outputPanelSections NOTIFY changed)
    Q_PROPERTY(QVariantList trackMenuSections READ trackMenuSections NOTIFY changed)
    Q_PROPERTY(QVariantList toolbarItems READ toolbarItems NOTIFY changed)
    Q_PROPERTY(QVariantList nowPlayingSections READ nowPlayingSections NOTIFY changed)
    Q_PROPERTY(QStringList pageIds READ pageIds NOTIFY changed)

public:
    enum class Kind {
        SidebarPage,
        Page,
        TopTab,
        SidebarSection,
        Panel,
        FullscreenPage,
        SettingsSection,
        OutputPanelSection,
        TrackMenuSection,
        ToolbarItem,
        NowPlayingSection,
    };

    explicit UiRegistryImpl(QObject* parent = nullptr);

    void addSidebarPage(const UiContribution& page) override;
    void addPage(const UiContribution& page) override;
    void addTopTab(const UiContribution& tab) override;
    void addSidebarSection(const UiContribution& section) override;
    void addPanel(const UiContribution& panel) override;
    void addFullscreenPage(const UiContribution& page) override;
    void addSettingsSection(const UiContribution& section) override;
    void addOutputPanelSection(const UiContribution& section) override;
    void addTrackMenuSection(const UiContribution& section) override;
    void addToolbarItem(const UiContribution& item) override;
    void addNowPlayingSection(const UiContribution& section) override;
    void addFileOpenHandler(const QStringList& extensions, FileOpenHandler handler) override;
    void addCommand(UiCommand command) override;
    void addSearchProvider(SearchProvider provider) override;

    /// 模組入口用：記下是哪個模組（代碼）登記的，由 releaseOwner 收回。
    void addTopTabFor(const QString& owner, const UiContribution& tab);
    void addCommandFor(const QString& owner, UiCommand command);
    void addSearchProviderFor(const QString& owner, SearchProvider provider);
    /// 模組停下來時收回它登記的上排分頁、指令與搜尋提供者；核心自己登記的不受影響。
    void releaseOwner(const QString& owner);

    /// 指令面板用的指令（執行、目前的值、第二層選項）。
    const CommandRegistry& commands() const { return m_commands; }
    /// 依登記順序；只有搜尋的分派器用，不要保存。
    std::vector<std::shared_ptr<const SearchProvider>> searchProviders() const;
    std::shared_ptr<const SearchProvider> searchProvider(const QString& id) const;

    /// 這個路徑的副檔名有登記時回傳它的處理函式（只看字串，不查檔案系統），沒有時 nullptr。
    /// 同一次登記的副檔名回傳同一個物件，呼叫端用它把同一批的路徑合併成一次呼叫。
    std::shared_ptr<const FileOpenHandler> fileOpenHandler(const QString& path) const;

    QVariantList sidebarPages() const { return list(Kind::SidebarPage); }
    QVariantList topTabs() const { return list(Kind::TopTab); }
    QVariantList sidebarSections() const { return list(Kind::SidebarSection); }
    QVariantList panels() const { return list(Kind::Panel); }
    QVariantList settingsSections() const { return list(Kind::SettingsSection); }
    QVariantList outputPanelSections() const { return list(Kind::OutputPanelSection); }
    QVariantList trackMenuSections() const { return list(Kind::TrackMenuSection); }
    QVariantList toolbarItems() const { return list(Kind::ToolbarItem); }
    QVariantList nowPlayingSections() const { return list(Kind::NowPlayingSection); }

    /// 可以用 Navigator 開的頁面（側欄頁、上排分頁、其他頁、全螢幕頁）；找不到時回傳空的 QUrl。
    QUrl pageSource(const QString& pageId) const;
    bool isFullscreenPage(const QString& pageId) const;
    bool isTopTab(const QString& pageId) const;
    /// 主視窗的全螢幕頁：order 最小的全螢幕頁，沒有時空字串。
    QString fullscreenPageId() const;
    bool hasPanel(const QString& panelId) const;
    QStringList pageIds() const;

signals:
    void changed();
    /// 搜尋提供者登記、被取代或收回。
    void searchProvidersChanged();

private:
    struct Entry {
        Kind kind;
        UiContribution contribution;
        /// 登記的模組代碼；只有會收回的種類（上排分頁）才記。
        QString owner;
    };
    struct ProviderEntry {
        QString owner;
        std::shared_ptr<const SearchProvider> provider;
    };
    void add(Kind kind, const UiContribution& contribution, const QString& owner = {});
    QVariantList list(Kind kind) const;
    const Entry* findPage(const QString& pageId) const;

    std::vector<Entry> m_entries;
    /// 小寫副檔名 → 處理函式
    std::map<QString, std::shared_ptr<const FileOpenHandler>> m_fileOpenHandlers;
    CommandRegistry m_commands;
    std::vector<ProviderEntry> m_searchProviders;
};

/// Navigator 的實作：目前頁、參數與返回的歷史。QML 依 currentSource 載入頁面。
class NavigatorImpl final : public QObject, public Navigator {
    Q_OBJECT
    Q_PROPERTY(QString currentPage READ currentPage NOTIFY currentChanged)
    Q_PROPERTY(QUrl currentSource READ currentSource NOTIFY currentChanged)
    Q_PROPERTY(QVariantMap params READ params NOTIFY currentChanged)
    Q_PROPERTY(bool fullscreen READ fullscreen NOTIFY currentChanged)
    Q_PROPERTY(bool canGoBack READ canGoBack NOTIFY currentChanged)
    Q_PROPERTY(QString fullscreenPage READ fullscreenPage NOTIFY currentChanged)
    Q_PROPERTY(QString currentTopTab READ currentTopTab NOTIFY currentChanged)

public:
    explicit NavigatorImpl(UiRegistryImpl& registry, QObject* parent = nullptr);

    Q_INVOKABLE bool open(const QString& pageId, const QVariantMap& params = {}) override;
    Q_INVOKABLE bool back() override;
    QString currentPage() const override { return m_current.pageId; }

    QUrl currentSource() const;
    QVariantMap params() const { return m_current.params; }
    bool fullscreen() const;
    bool canGoBack() const { return !m_history.empty(); }
    QString fullscreenPage() const { return m_registry.fullscreenPageId(); }
    /// 目前頁是上排分頁時是它的 id；其他頁（含全螢幕頁）是空字串，代表「音樂」。
    QString currentTopTab() const;

    /// 開主視窗的全螢幕頁；沒有登記時回傳 false。已經在全螢幕時不再記一筆歷史。
    Q_INVOKABLE bool enterFullscreen();
    /// 在全螢幕時回到原頁（沒有上一頁時開第一個側欄頁）；不在全螢幕時回傳 false、不做事。
    Q_INVOKABLE bool leaveFullscreen();
    /// F11：不在全螢幕時進入、在全螢幕時離開。
    Q_INVOKABLE bool toggleFullscreen();
    /// 右側面板切到這個頁籤（主視窗殼收到 panelRequested 後展開面板並切換）；
    /// 沒有登記這個面板時回傳 false、不做事。
    Q_INVOKABLE bool showPanel(const QString& panelId);

signals:
    void currentChanged();
    void panelRequested(const QString& panelId);

private:
    struct Location {
        QString pageId;
        QVariantMap params;
    };
    UiRegistryImpl& m_registry;
    Location m_current;
    std::vector<Location> m_history;
};

} // namespace auralis::core
