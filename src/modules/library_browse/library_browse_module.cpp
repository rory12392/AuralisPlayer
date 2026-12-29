// 音樂庫瀏覽與搜尋模組的進入點：搜尋與篩選的服務（單例 LibrarySearch，T-20）、
// 「所有曲目」與它的播放動作（單例 LibraryPlayback，T-21）、
// 「專輯」（單例 LibraryAlbums，T-22）、「藝人」「資料夾」（單例 LibraryArtists、
// LibraryFolders，T-23）、不在側欄的專輯詳細頁（單例 LibraryAlbum，T-24）。
// 四頁是同一個側欄頁「音樂庫」的分頁（單例 LibraryTabs，T-200），由側欄的四列切換，
// 右邊是數量（單例 LibraryCounts，T-232）。
#include "album_detail_controller.h"
#include "albums_controller.h"
#include "artists_controller.h"
#include "background_settings.h"
#include "folders_controller.h"
#include "library_counts.h"
#include "library_playback.h"
#include "library_search_provider.h"
#include "library_tabs.h"
#include "search_controller.h"
#include "track_columns_setting.h"

#include <auralis/module.h>
#include <auralis/module_settings.h>
#include <auralis/ui_registry.h>

#include <QCoreApplication>
#include <QtQml/qqmlextensionplugin.h>

#include <memory>

// 頁面用的 QML 模組 Auralis.Lib（靜態外掛）
Q_IMPORT_QML_PLUGIN(Auralis_LibPlugin)

namespace auralis::mod::lib {

namespace {

class LibraryBrowseModule final : public IModule {
public:
    ModuleInfo info() const override {
        return {QStringLiteral("LIB"), QStringLiteral("音樂庫瀏覽與搜尋"), QStringLiteral("1")};
    }
    void start(ModuleHost& host) override {
        m_search = std::make_unique<SearchController>(host.library());
        SearchController::setInstance(m_search.get());
        // 曲目清單的欄位與欄寬（T-90，所有曲目與資料夾頁共用，存 LIB/trackColumns）
        m_columns = std::make_unique<TrackColumnsSetting>(&host.settings());
        TrackColumnsSetting::setInstance(m_columns.get());
        m_playback = std::make_unique<LibraryPlayback>(host.playback(), *m_search);
        LibraryPlayback::setInstance(m_playback.get());
        m_albums = std::make_unique<AlbumsController>(host.library(), host.playback(), *m_search,
                                                      &host.settings());
        AlbumsController::setInstance(m_albums.get());
        // 側欄四列的數量：用專輯頁讀好的資料，要在它之後建立
        m_counts = std::make_unique<LibraryCounts>(host.library(), *m_albums);
        LibraryCounts::setInstance(m_counts.get());
        // 專輯詳細頁（T-24）：不在側欄，由專輯頁、藝人頁以 Navigator.open("library/album",
        // {albumId}) 開；用專輯頁讀好的專輯，不另外讀音樂庫
        m_albumDetail = std::make_unique<AlbumDetailController>(*m_albums, host.playback());
        AlbumDetailController::setInstance(m_albumDetail.get());
        host.ui().addPage({QStringLiteral("library/album"),
                           QCoreApplication::translate("LibraryBrowseModule", "專輯詳細"),
                           QUrl(QStringLiteral("qrc:/qt/qml/Auralis/Lib/AlbumPage.qml")), 0});
        // 藝人頁（T-23）：用專輯頁讀好的專輯分組，不另外讀音樂庫
        m_artists = std::make_unique<ArtistsController>(*m_albums, host.playback());
        ArtistsController::setInstance(m_artists.get());
        // 資料夾頁（T-23）
        m_folders =
            std::make_unique<FoldersController>(host.library(), host.playback(), &host.settings());
        FoldersController::setInstance(m_folders.get());
        // 音樂庫頁（T-200，S-21）：側欄只登記一頁 library（「音樂庫」，開頁參數 tab），專輯、藝人、
        // 資料夾、所有曲目（T-22、T-23、T-21）是它的分頁，上次的分頁存 LIB/tab。
        // 側欄上由同 id 的區塊畫小標與四列（T-232），排在播放清單區（10）前面。
        // 舊的頁面 id 保留成同一個檔的別名（Navigator.open、--screenshot 照舊可用，開到對應分頁）
        // 每次切頁都會存，在背景寫檔才不會卡住畫面（T-244）
        m_tabSettings = std::make_unique<BackgroundSettings>(host.settings());
        m_tabs = std::make_unique<LibraryTabs>(m_tabSettings.get());
        LibraryTabs::setInstance(m_tabs.get());
        const QUrl libraryPage(QStringLiteral("qrc:/qt/qml/Auralis/Lib/LibraryPage.qml"));
        const QString libraryTitle = QCoreApplication::translate("LibraryBrowseModule", "音樂庫");
        host.ui().addSidebarPage({QStringLiteral("library"), libraryTitle, libraryPage, 10});
        host.ui().addSidebarSection(
            {QStringLiteral("library"), libraryTitle,
             QUrl(QStringLiteral("qrc:/qt/qml/Auralis/Lib/LibrarySidebarSection.qml")), 5});
        for (const QString& tab : LibraryTabs::tabs()) {
            host.ui().addPage({QStringLiteral("library/") + tab, libraryTitle, libraryPage, 0});
        }
        // 曲目右鍵選單的「前往專輯」「前往藝人」（T-25；排在 OUT 的「計算 ReplayGain」90 前面）
        host.ui().addTrackMenuSection(
            {QStringLiteral("library/goto"), QString(),
             QUrl(QStringLiteral("qrc:/qt/qml/Auralis/Lib/LibraryTrackMenuSection.qml")), 50});
        // 指令面板的搜尋結果（S-23，T-236）
        m_searchProvider = std::make_unique<LibrarySearchProvider>(host.library(), host.playback(),
                                                                   *m_search, host.navigator());
        host.ui().addSearchProvider(m_searchProvider->provider());
    }
    void stop() noexcept override {
        // 程式關閉：丟掉排隊中的查詢、等正在查的那一批結束
        if (m_searchProvider) {
            m_searchProvider->shutdown();
        }
        if (m_folders) {
            m_folders->shutdown();
        }
        if (m_counts) {
            m_counts->shutdown();
        }
        if (m_albums) {
            m_albums->shutdown();
        }
        if (m_search) {
            m_search->shutdown();
        }
        if (m_tabSettings) {
            m_tabSettings->flush();
        }
    }

private:
    /// 留到模組物件解構（QML 的單例參照它，stop() 時介面可能還在）。
    std::unique_ptr<SearchController> m_search;
    std::unique_ptr<TrackColumnsSetting> m_columns;
    std::unique_ptr<BackgroundSettings> m_tabSettings;
    std::unique_ptr<LibraryTabs> m_tabs;
    std::unique_ptr<LibraryPlayback> m_playback;
    std::unique_ptr<AlbumsController> m_albums;
    std::unique_ptr<LibraryCounts> m_counts;
    std::unique_ptr<AlbumDetailController> m_albumDetail;
    std::unique_ptr<ArtistsController> m_artists;
    std::unique_ptr<FoldersController> m_folders;
    std::unique_ptr<LibrarySearchProvider> m_searchProvider;
};

} // namespace
} // namespace auralis::mod::lib

AURALIS_REGISTER_MODULE(LIB, [] {
    return std::unique_ptr<auralis::IModule>(
        std::make_unique<auralis::mod::lib::LibraryBrowseModule>());
})
