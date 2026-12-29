#include "library_tabs.h"

#include <auralis/module_settings.h>

#include <QJSEngine>

namespace auralis::mod::lib {

namespace {
LibraryTabs* g_instance = nullptr;
const QString kTabKey = QStringLiteral("tab");
const QString kLibraryPage = QStringLiteral("library");
const QString kAliasPrefix = QStringLiteral("library/");
} // namespace

LibraryTabs::LibraryTabs(ModuleSettings* settings, QObject* parent)
    : QObject(parent), m_settings(settings), m_tab(tabs().constFirst()) {
    if (m_settings) {
        const QString saved = m_settings->value(kTabKey).toString();
        if (tabs().contains(saved)) {
            m_tab = saved;
        }
    }
}

void LibraryTabs::setTab(const QString& tab) {
    if (tab == m_tab || !tabs().contains(tab)) {
        return;
    }
    m_tab = tab;
    if (m_settings) {
        m_settings->setValue(kTabKey, m_tab);
    }
    emit tabChanged();
}

int LibraryTabs::index() const {
    return static_cast<int>(tabs().indexOf(m_tab));
}

QStringList LibraryTabs::tabs() {
    // 側欄由上到下的順序（S-21）；也是 LIB/tab 的值
    static const QStringList all{QStringLiteral("albums"), QStringLiteral("artists"),
                                 QStringLiteral("folders"), QStringLiteral("tracks")};
    return all;
}

QString LibraryTabs::nextTab(int step) const {
    const auto count = tabs().size();
    const auto next = ((index() + step) % count + count) % count;
    return tabs().at(next);
}

QString LibraryTabs::tabForPage(const QString& pageId, const QVariantMap& params) const {
    if (pageId == kLibraryPage) {
        const QString tab = params.value(kTabKey).toString();
        return tabs().contains(tab) ? tab : QString();
    }
    if (pageId.startsWith(kAliasPrefix)) {
        const QString tab = pageId.mid(kAliasPrefix.size());
        return tabs().contains(tab) ? tab : QString();
    }
    return {};
}

bool LibraryTabs::isLibraryPage(const QString& pageId) const {
    return pageId == kLibraryPage || !tabForPage(pageId, {}).isEmpty();
}

QString LibraryTabs::follow(const QString& pageId, const QVariantMap& params) {
    const auto isAt = [&](const Visit& visit) {
        return visit.pageId == pageId && visit.params == params;
    };
    if (m_visits.isEmpty() || !isAt(m_visits.constLast())) {
        if (!m_visits.isEmpty()) {
            m_visits.last().tab = m_tab;
        }
        QString tab;
        const auto previous = m_visits.size() - 2;
        if (previous >= 0 && isAt(m_visits.at(previous))) {
            // 返回上一頁（或又開了上一頁，結果相同）
            tab = m_visits.at(previous).tab;
            m_visits.removeLast();
        } else {
            tab = tabForPage(pageId, params);
            m_visits.append({pageId, params, {}});
        }
        if (isLibraryPage(pageId)) {
            setTab(tab); // 空字串（沒指定）時照上次的分頁
        }
    }
    return isLibraryPage(pageId) ? m_tab : QString();
}

qreal LibraryTabs::takeAlbumsScroll() {
    const qreal value = m_albumsScroll;
    m_albumsScroll = -1;
    return value;
}

bool LibraryTabs::takeArtistRequest(const QVariant& request) {
    if (!request.isValid()) {
        return true;
    }
    if (request == m_artistRequest) {
        return false;
    }
    m_artistRequest = request;
    return true;
}

void LibraryTabs::setInstance(LibraryTabs* instance) {
    g_instance = instance;
}

LibraryTabs* LibraryTabs::create(QQmlEngine*, QJSEngine*) {
    Q_ASSERT_X(g_instance, "LibraryTabs", "模組要在載入頁面前呼叫 setInstance");
    QJSEngine::setObjectOwnership(g_instance, QJSEngine::CppOwnership);
    return g_instance;
}

} // namespace auralis::mod::lib
