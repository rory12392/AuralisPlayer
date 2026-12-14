// 輸出監看的讀者按模組收回（M-10 審查待辦 1）：模組 start() 登記讀者後丟例外、stop() 漏取消、
// 多呼叫 removeReader() 時，核心收回的只有這個模組自己的讀者，計數不會卡住也不會扣到別人的。
#include "core/audio/monitor_probe.h"
#include "modules/module_manager.h"

#include <catch2/catch_test_macros.hpp>

#include <stdexcept>

using auralis::core::CoreServices;
using auralis::core::ModuleManager;
using auralis::core::ModuleRegistration;
using auralis::core::OutputMonitorImpl;
using auralis::test::OutputMonitorProbe;

namespace {

/// start() 先登記 adds 個讀者、再取消 removes 次；throws 時接著丟例外。stop() 什麼都不做。
class ReaderModule final : public auralis::IModule {
public:
    ReaderModule(int adds, int removes, bool throws)
        : m_adds(adds), m_removes(removes), m_throws(throws) {}
    auralis::ModuleInfo info() const override { return {QStringLiteral("READER"), {}, {}}; }
    void start(auralis::ModuleHost& host) override {
        for (int i = 0; i < m_adds; ++i) {
            host.outputMonitor().addReader();
        }
        for (int i = 0; i < m_removes; ++i) {
            host.outputMonitor().removeReader();
        }
        if (m_throws) {
            throw std::runtime_error("start 失敗");
        }
    }
    void stop() noexcept override {}

private:
    int m_adds;
    int m_removes;
    bool m_throws;
};

/// 模組工廠是函式指標（不能帶狀態），所以參數放在樣板引數裡。
template <int Adds, int Removes, bool Throws> ModuleRegistration reader(const char* code) {
    return {QString::fromLatin1(code), []() -> std::unique_ptr<auralis::IModule> {
                return std::make_unique<ReaderModule>(Adds, Removes, Throws);
            }};
}

int readers(CoreServices& services) {
    return OutputMonitorProbe::readers(
        static_cast<OutputMonitorImpl&>(services.playback.outputMonitor()));
}

QString settingsPath() {
    return QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/fix-m10-monitor-settings.ini");
}

} // namespace

TEST_CASE("AC-23-3：start() 登記讀者後丟例外、stop() 漏取消的模組，核心收回它的讀者，計數歸零") {
    CoreServices services;
    ModuleManager manager(services, settingsPath(),
                          {reader<2, 0, true>("THROW"), reader<1, 0, false>("LEAK")});
    manager.startAll();
    CHECK(readers(services) == 1); // 丟例外的那個已收回，只剩 LEAK 的
    manager.stopAll();
    CHECK(readers(services) == 0); // 沒讀者 → 不複製
}

TEST_CASE("AC-23-3：模組多呼叫 removeReader() 不會扣掉別的模組的讀者") {
    CoreServices services;
    ModuleManager manager(services, settingsPath(),
                          {reader<1, 0, false>("LEAK"), reader<0, 3, false>("EXTRA")});
    manager.startAll();
    CHECK(readers(services) == 1);
    manager.stopAll();
    CHECK(readers(services) == 0);
}
