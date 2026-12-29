#pragma once

#include "ui/ui_registry_impl.h"

#include <QString>

#include <utility>

namespace auralis::core {

/// 介面登記的模組入口：全部轉給核心的那一份；上排分頁、指令與搜尋提供者另外記下是哪個模組
/// 登記的（指令與提供者帶著會捕捉模組物件的函式，模組停下來之後不能再呼叫，由核心收回）。
class ModuleUiRegistry final : public UiRegistry {
public:
    ModuleUiRegistry(UiRegistryImpl& impl, QString code) : m_impl(impl), m_code(std::move(code)) {}

    void addSidebarPage(const UiContribution& page) override { m_impl.addSidebarPage(page); }
    void addPage(const UiContribution& page) override { m_impl.addPage(page); }
    void addTopTab(const UiContribution& tab) override { m_impl.addTopTabFor(m_code, tab); }
    void addSidebarSection(const UiContribution& section) override {
        m_impl.addSidebarSection(section);
    }
    void addPanel(const UiContribution& panel) override { m_impl.addPanel(panel); }
    void addFullscreenPage(const UiContribution& page) override { m_impl.addFullscreenPage(page); }
    void addSettingsSection(const UiContribution& section) override {
        m_impl.addSettingsSection(section);
    }
    void addOutputPanelSection(const UiContribution& section) override {
        m_impl.addOutputPanelSection(section);
    }
    void addTrackMenuSection(const UiContribution& section) override {
        m_impl.addTrackMenuSection(section);
    }
    void addToolbarItem(const UiContribution& item) override { m_impl.addToolbarItem(item); }
    void addNowPlayingSection(const UiContribution& section) override {
        m_impl.addNowPlayingSection(section);
    }
    void addFileOpenHandler(const QStringList& extensions, FileOpenHandler handler) override {
        m_impl.addFileOpenHandler(extensions, std::move(handler));
    }
    void addCommand(UiCommand command) override {
        m_impl.addCommandFor(m_code, std::move(command));
    }
    void addSearchProvider(SearchProvider provider) override {
        m_impl.addSearchProviderFor(m_code, std::move(provider));
    }

private:
    UiRegistryImpl& m_impl;
    QString m_code;
};

} // namespace auralis::core
