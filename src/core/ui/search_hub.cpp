#include "ui/search_hub.h"

#include "ui/guarded_call.h"

#include <QPointer>

#include <algorithm>
#include <utility>

namespace auralis::core {

namespace {

QString describe(const SearchProvider& provider) {
    return QStringLiteral("搜尋提供者 %1").arg(provider.id);
}

} // namespace

SearchHub::SearchHub(UiRegistryImpl& registry, QObject* parent)
    : QObject(parent), m_registry(registry) {
    // 收回或取代的提供者：它的結果執行不了，一起拿掉
    connect(&m_registry, &UiRegistryImpl::searchProvidersChanged, this, [this] {
        dropSlots([this](const Slot& slot) {
            const auto provider = slot.provider.lock();
            return !provider || m_registry.searchProvider(slot.providerId) != provider;
        });
    });
}

SearchHub::~SearchHub() {
    ++*m_generation;
}

void SearchHub::search(const QString& text, int limit) {
    cancel();
    m_text = text;
    const quint64 generation = *m_generation;
    const SearchQuery query{text, limit, [current = m_generation, generation] {
                                return current->load() != generation;
                            }};
    const auto providers = m_registry.searchProviders();
    for (const auto& provider : providers) {
        m_slots.push_back({provider, provider->id, {}});
    }
    for (const auto& provider : providers) {
        const SearchReply reply = [hub = QPointer<SearchHub>(this), generation,
                                   weak = std::weak_ptr<const SearchProvider>(provider)](
                                      const QList<SearchGroup>& groups) {
            const auto alive = weak.lock();
            if (hub && alive) {
                hub->accept(generation, alive, groups);
            }
        };
        if (!guardedCall(describe(*provider), [&] { provider->search(query, reply); })) {
            // 失敗的提供者這次不算，之後才到的回覆也丟掉
            if (!query.expired()) {
                dropSlots([&](const Slot& slot) { return slot.provider.lock() == provider; });
            }
        }
    }
}

void SearchHub::cancel() {
    ++*m_generation;
    m_text.clear();
    dropSlots([](const Slot&) { return true; });
}

QList<SearchHub::Group> SearchHub::groups() const {
    QList<Group> merged;
    for (const auto& slot : m_slots) {
        for (const auto& group : slot.groups) {
            merged.append({slot.providerId, group});
        }
    }
    std::stable_sort(merged.begin(), merged.end(),
                     [](const Group& a, const Group& b) { return a.group.order < b.group.order; });
    return merged;
}

bool SearchHub::activate(const QString& providerId, const QString& groupId, const QString& itemId,
                         SearchAction action) {
    const auto provider = m_registry.searchProvider(providerId);
    return provider && provider->activate &&
           guardedCall(describe(*provider), [&] { provider->activate(groupId, itemId, action); });
}

bool SearchHub::canShowAll(const QString& providerId) const {
    const auto provider = m_registry.searchProvider(providerId);
    return provider && provider->showAll;
}

bool SearchHub::showAll(const QString& providerId) {
    const auto provider = m_registry.searchProvider(providerId);
    // 先複製：提供者開頁時面板可能關閉而清掉 m_text
    const QString text = m_text;
    return provider && provider->showAll &&
           guardedCall(describe(*provider), [&] { provider->showAll(text); });
}

void SearchHub::accept(quint64 generation, const std::shared_ptr<const SearchProvider>& provider,
                       const QList<SearchGroup>& groups) {
    if (generation != *m_generation) {
        return;
    }
    const auto it = std::find_if(m_slots.begin(), m_slots.end(), [&](const Slot& slot) {
        return slot.provider.lock() == provider;
    });
    if (it == m_slots.end()) {
        return;
    }
    it->groups = groups;
    emit resultsChanged();
}

template <typename Predicate> void SearchHub::dropSlots(Predicate predicate) {
    bool hadGroups = false;
    std::erase_if(m_slots, [&](const Slot& slot) {
        const bool drop = predicate(slot);
        hadGroups = hadGroups || (drop && !slot.groups.isEmpty());
        return drop;
    });
    if (hadGroups) {
        emit resultsChanged();
    }
}

} // namespace auralis::core
