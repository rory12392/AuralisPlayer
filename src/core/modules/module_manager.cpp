#include "modules/module_manager.h"

#include "library/module_database_impl.h"
#include "modules/module_ui_registry.h"
#include "settings/module_settings_impl.h"

#include <QLoggingCategory>
#include <QSettings>

#include <auralis/output_monitor.h>

#include <atomic>
#include <exception>

Q_LOGGING_CATEGORY(lcModules, "auralis.modules")

namespace auralis::core {

namespace {

/// 視窗模式的模組入口：轉給核心的那一份，並記下是哪個模組登記的（它 stop() 後由核心收回）。
class ModuleWindowMode final : public WindowMode {
public:
    ModuleWindowMode(WindowModeImpl& impl, QString code) : m_impl(impl), m_code(std::move(code)) {
        connect(&impl, &WindowMode::availableChanged, this, &WindowMode::availableChanged);
        connect(&impl, &WindowMode::modeChanged, this, &WindowMode::modeChanged);
    }

    void setAlternateWindow(const QUrl& source) override {
        m_impl.setAlternateWindowFor(m_code, source);
    }
    bool hasAlternateWindow() const override { return m_impl.hasAlternateWindow(); }
    bool isAlternate() const override { return m_impl.isAlternate(); }
    bool showAlternate() override { return m_impl.showAlternate(); }
    bool showMain() override { return m_impl.showMain(); }

private:
    WindowModeImpl& m_impl;
    QString m_code;
};

/// 輸出監看的模組入口：轉給核心的那一份，並記下這個模組登記了幾個讀者（它 stop() 後或 start()
/// 失敗時由核心收回，漏取消不會讓「沒有讀者不複製」失效；多取消也扣不到別的模組）。
class ModuleOutputMonitor final : public OutputMonitor {
public:
    explicit ModuleOutputMonitor(OutputMonitor& impl) : m_impl(impl) {}

    void addReader() noexcept override {
        m_readers.fetch_add(1, std::memory_order_relaxed);
        m_impl.addReader();
    }
    void removeReader() noexcept override {
        int readers = m_readers.load(std::memory_order_relaxed);
        while (readers > 0 &&
               !m_readers.compare_exchange_weak(readers, readers - 1, std::memory_order_relaxed)) {
        }
        if (readers > 0) {
            m_impl.removeReader();
        }
    }
    OutputMonitorBlock read(qint64 frames, std::vector<float>& samples) override {
        return m_impl.read(frames, samples);
    }

    /// 收回這個模組還沒取消的讀者。
    void releaseAll() noexcept {
        for (int readers = m_readers.exchange(0, std::memory_order_relaxed); readers > 0;
             --readers) {
            m_impl.removeReader();
        }
    }

private:
    OutputMonitor& m_impl;
    std::atomic<int> m_readers{0};
};

/// 每個模組一份入口；database()、settings() 只屬於這個模組。
class ModuleHostImpl final : public ModuleHost {
public:
    ModuleHostImpl(CoreServices& services, QString code, const QString& settingsPath)
        : m_services(services), m_code(std::move(code)), m_database(m_code, services.databasePath),
          m_settings(settingsPath, m_code), m_ui(services.ui, m_code),
          m_windowMode(services.windowMode, m_code),
          m_outputMonitor(services.playback.outputMonitor()) {}

    QString moduleCode() const override { return m_code; }
    JobRunner& jobs() override { return m_services.jobs; }
    LibraryQuery& library() override { return m_services.library; }
    ModuleDatabase& database() override { return m_database; }
    ModuleSettings& settings() override { return m_settings; }
    PlaybackService& playback() override { return m_services.playback; }
    OutputRegistry& outputs() override { return m_services.outputs; }
    SourceRegistry& sources() override { return m_services.sources; }
    ProcessorChain& processors() override { return m_services.processors; }
    CoverService& covers() override { return m_services.covers; }
    UiRegistry& ui() override { return m_ui; }
    Navigator& navigator() override { return m_services.navigator; }
    Dialogs& dialogs() override { return m_services.dialogs; }
    Notifier& notifier() override { return m_services.notifier; }
    PlatformWindow& platformWindow() override { return m_services.platformWindow; }
    PluginRegistry& plugins() override { return m_services.plugins; }
    OutputMonitor& outputMonitor() override { return m_outputMonitor; }
    WindowMode& windowMode() override { return m_windowMode; }

    /// 模組 stop() 後或 start() 失敗時：收回它還沒取消的輸出監看讀者。
    void releaseReaders() noexcept { m_outputMonitor.releaseAll(); }

private:
    CoreServices& m_services;
    QString m_code;
    ModuleDatabaseImpl m_database;
    ModuleSettingsImpl m_settings;
    ModuleUiRegistry m_ui;
    ModuleWindowMode m_windowMode;
    ModuleOutputMonitor m_outputMonitor;
};

QString describe(const std::exception_ptr& error) {
    try {
        std::rethrow_exception(error);
    } catch (const std::exception& e) {
        return QString::fromUtf8(e.what());
    } catch (...) {
        return QStringLiteral("未知的例外");
    }
}

} // namespace

struct ModuleManager::Entry {
    std::unique_ptr<ModuleHostImpl> host;
    std::unique_ptr<IModule> module;
};

ModuleManager::ModuleManager(CoreServices& services, QString settingsPath,
                             std::vector<ModuleRegistration> modules)
    : m_services(services), m_settingsPath(std::move(settingsPath)),
      m_registrations(std::move(modules)) {}

ModuleManager::~ModuleManager() {
    stopAll();
}

void ModuleManager::startAll() {
    const QSettings settings(m_settingsPath, QSettings::IniFormat);
    for (const auto& registration : m_registrations) {
        ModuleStatus status;
        status.code = registration.code;

        const QString key = QStringLiteral("modules/%1/enabled").arg(registration.code);
        if (!settings.value(key, true).toBool()) {
            status.state = ModuleStatus::State::Disabled;
            qCInfo(lcModules).noquote() << "模組已停用：" << registration.code;
            m_statuses.push_back(std::move(status));
            continue;
        }

        // 錯誤邊界：建立、讀資訊、start() 任何一步丟出例外，都只讓這個模組失敗
        auto entry = std::make_unique<Entry>();
        try {
            entry->module = registration.factory();
            const ModuleInfo info = entry->module->info();
            status.name = info.name;
            status.version = info.version;
            entry->host =
                std::make_unique<ModuleHostImpl>(m_services, registration.code, m_settingsPath);
            entry->module->start(*entry->host);
            status.state = ModuleStatus::State::Started;
            m_started.push_back(std::move(entry));
            qCInfo(lcModules).noquote() << "模組已啟動：" << registration.code;
        } catch (...) {
            // 登記到一半的指令、搜尋提供者與上排分頁收回：它們的函式會碰到馬上要拆掉的模組
            m_services.ui.releaseOwner(registration.code);
            // start() 中途失敗前登記的替代視窗不能留著（核心保證主視窗回得來）
            m_services.windowMode.releaseOwner(registration.code);
            // 登記到一半的輸出監看讀者也收回（否則之後每段都複製）
            if (entry->host) {
                entry->host->releaseReaders();
            }
            status.state = ModuleStatus::State::Failed;
            status.error = describe(std::current_exception());
            qCCritical(lcModules).noquote()
                << "模組啟動失敗：" << registration.code << status.error;
        }
        m_statuses.push_back(std::move(status));
    }
    if (m_services.modulesStarted) {
        m_services.modulesStarted();
    }
}

void ModuleManager::stopAll() noexcept {
    // 解碼、開檔與預讀的執行緒會呼叫模組註冊的處理器與音源：先讓播放完全停下來才能拆模組
    m_services.playback.shutdown();
    while (!m_started.empty()) {
        // 指令、搜尋提供者與上排分頁在 stop() 之前收回：stop() 會拆掉它們用到的物件
        m_services.ui.releaseOwner(m_started.back()->host->moduleCode());
        m_started.back()->module->stop();
        // 停用的模組登記的替代視窗收回；正在替代視窗時切回主視窗並通知
        m_services.windowMode.releaseOwner(m_started.back()->host->moduleCode());
        // stop() 漏取消的輸出監看讀者收回
        m_started.back()->host->releaseReaders();
        m_started.pop_back();
    }
}

QString toString(ModuleStatus::State state) {
    switch (state) {
    case ModuleStatus::State::Started:
        return QStringLiteral("started");
    case ModuleStatus::State::Disabled:
        return QStringLiteral("disabled");
    case ModuleStatus::State::Failed:
        return QStringLiteral("failed");
    }
    return {};
}

} // namespace auralis::core
