#pragma once

#include <auralis/plugins.h>

#include <QMap>

namespace auralis::core {

/// 已載入的外掛（外掛管理在模組啟動前填好，之後不變）。
class PluginRegistryImpl final : public PluginRegistry {
public:
    QList<LoadedPlugin> loaded(PluginType type) const override {
        QList<LoadedPlugin> result;
        for (const LoadedPlugin& plugin : m_plugins) {
            if (plugin.type == type) {
                result.append(plugin);
            }
        }
        return result;
    }

    PluginState status(const QString& id) const override {
        return m_states.value(id, PluginState::NotInstalled);
    }

    /// 外掛管理呼叫（依 id 順序加入）。
    void add(LoadedPlugin plugin) { m_plugins.append(std::move(plugin)); }
    /// 外掛管理在載入完每個外掛後呼叫（T-177）。
    void setStatus(const QString& id, PluginState state) { m_states.insert(id, state); }

private:
    QList<LoadedPlugin> m_plugins;
    QMap<QString, PluginState> m_states;
};

} // namespace auralis::core
