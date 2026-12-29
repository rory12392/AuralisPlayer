// PlaylistsController 的搜尋提供者（US-37 AC-37-3；指令面板的「播放清單」一組）。
// 和其他部分分開放，讓單一檔案不超過行數上限。
#include "playlists_controller.h"

#include <auralis/notifier.h>
#include <auralis/playback_service.h>

#include <QCoreApplication>
#include <QLocale>
#include <QRegularExpression>

#include <algorithm>

namespace auralis::mod::pl {

namespace {
QString tr(const char* text) {
    return QCoreApplication::translate("PlaylistsController", text);
}
} // namespace

SearchProvider PlaylistsController::searchProvider() {
    SearchProvider provider;
    provider.id = QStringLiteral("playlists");
    // 只比對記憶體裡的清單，不讀資料庫，所以直接在 UI 執行緒回覆
    provider.search = [this](const SearchQuery& query, SearchReply reply) {
        if (!query.expired()) {
            reply(search(query.text, query.limit));
        }
    };
    provider.activate = [this](const QString&, const QString& itemId, SearchAction action) {
        activateFromSearch(itemId.toLongLong(), action);
    };
    return provider;
}

QList<SearchGroup> PlaylistsController::search(const QString& text, int limit) const {
    // 和音樂庫的搜尋相同：空白分開的每個詞都要出現在名稱裡
    static const QRegularExpression spaces(QStringLiteral("\\s+"));
    const QStringList words = normalizeSearchText(text).split(spaces, Qt::SkipEmptyParts);
    if (words.isEmpty()) {
        return {};
    }
    SearchGroup group;
    group.id = QStringLiteral("playlists");
    group.title = tr("播放清單");
    group.order = 30; // 「曲目」「專輯與藝人」之後
    group.total = 0;
    for (const auto& value : m_playlists) {
        const QVariantMap playlist = value.toMap();
        const QString title = playlist.value(QStringLiteral("name")).toString();
        const QString name = normalizeSearchText(title);
        if (!std::all_of(words.begin(), words.end(),
                         [&name](const QString& word) { return name.contains(word); })) {
            continue;
        }
        ++group.total;
        if (group.items.size() < limit) {
            SearchItem item;
            item.id = playlist.value(QStringLiteral("id")).toString();
            item.title = title;
            item.detail = tr("%1 首").arg(
                QLocale().toString(playlist.value(QStringLiteral("count")).toInt()));
            group.items.append(item);
        }
    }
    if (group.items.isEmpty()) {
        return {};
    }
    return {group};
}

void PlaylistsController::activateFromSearch(qint64 id, SearchAction action) {
    const QVariantMap playlist = info(id);
    if (m_playback == nullptr || !playlist.value(QStringLiteral("exists")).toBool()) {
        return; // 結果出現之後被刪掉了
    }
    const auto tracks = playableTracks(id);
    if (!tracks) {
        return;
    }
    if (tracks->isEmpty()) {
        if (playlist.value(QStringLiteral("count")).toInt() == 0) {
            m_notifier.notify(tr("這個播放清單還沒有曲目"));
        } else {
            reportNothingPlayable();
        }
        return;
    }
    switch (action) {
    case SearchAction::Activate:
        playFrom(*tracks, 0);
        break;
    case SearchAction::PlayNext:
        m_playback->enqueueNext(*tracks);
        break;
    case SearchAction::Enqueue:
        m_playback->enqueueLast(*tracks);
        break;
    }
}

} // namespace auralis::mod::pl
