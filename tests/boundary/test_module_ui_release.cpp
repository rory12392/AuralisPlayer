// 模組停下來時收回它登記的上排分頁、指令與搜尋提供者（US-37）：它們帶著會捕捉模組物件的函式，
// start() 中途丟例外或 stop() 之後再呼叫就會碰到已拆掉的物件。
// 模組拆掉後不真的去碰它（未定義行為），改成每次呼叫都看 alive 旗標，拆掉後被呼叫就記一次。
#include "modules/module_manager.h"

#include <catch2/catch_test_macros.hpp>

#include <QSettings>
#include <QTemporaryDir>

#include <stdexcept>

using namespace auralis;
using auralis::core::CoreServices;
using auralis::core::ModuleManager;
using auralis::core::ModuleRegistration;

namespace {

struct Probe {
    bool alive = false;
    int calls = 0;
    int usedAfterGone = 0;
    UiCommandOptionsReply lateOptions;
    SearchReply lateSearch;
    void touch() {
        ++calls;
        if (!alive) {
            ++usedAfterGone;
        }
    }
};

Probe& probe() {
    static Probe value;
    return value;
}

const QString kTab = QStringLiteral("test/tab");
const QString kCommand = QStringLiteral("test/command");
const QString kProvider = QStringLiteral("test");

/// 登記分頁、指令與搜尋提供者各一個；Throws 時登記完丟例外。
template <bool Throws> class UiModule final : public IModule {
public:
    UiModule() { probe().alive = true; }
    ~UiModule() override { probe().alive = false; }
    ModuleInfo info() const override { return {QStringLiteral("UIMOD"), {}, {}}; }
    void start(ModuleHost& host) override {
        host.ui().addTopTab({kTab, kTab, QUrl(QStringLiteral("qrc:/test/tab.qml")), 10});
        host.ui().addPage({QStringLiteral("test/page"), {}, QUrl(QStringLiteral("qrc:/p.qml")), 0});
        UiCommand command;
        command.id = kCommand;
        command.run = [] {
            probe().touch();
        };
        command.value = [] {
            probe().touch();
            return QStringLiteral("值");
        };
        command.enabled = [] {
            probe().touch();
            return true;
        };
        command.options = [](UiCommandOptionsReply reply) {
            probe().touch();
            probe().lateOptions = std::move(reply);
        };
        command.choose = [](const QString&) {
            probe().touch();
        };
        host.ui().addCommand(command);
        SearchProvider provider;
        provider.id = kProvider;
        provider.search = [](const SearchQuery&, SearchReply reply) {
            probe().touch();
            reply({{QStringLiteral("group"), {}, 0, -1, {}}});
            probe().lateSearch = std::move(reply);
        };
        provider.activate = [](const QString&, const QString&, SearchAction) {
            probe().touch();
        };
        provider.showAll = [](const QString&) {
            probe().touch();
        };
        host.ui().addSearchProvider(provider);
        if constexpr (Throws) {
            throw std::runtime_error("登記後失敗");
        }
    }
    void stop() noexcept override {}
};

template <bool Throws> ModuleRegistration uiModule() {
    return {QStringLiteral("UIMOD"), []() -> std::unique_ptr<IModule> {
                return std::make_unique<UiModule<Throws>>();
            }};
}

/// 核心自己登記的，任何模組停下來都不受影響。
void addCoreEntries(CoreServices& services) {
    services.ui.addTopTab({QStringLiteral("core/tab"), {}, QUrl(QStringLiteral("qrc:/c.qml")), 0});
    UiCommand command;
    command.id = QStringLiteral("core/command");
    command.run = [] {
    };
    services.ui.addCommand(command);
    SearchProvider provider;
    provider.id = QStringLiteral("core");
    provider.search = [](const SearchQuery&, SearchReply) {
    };
    services.ui.addSearchProvider(provider);
}

/// 只剩核心登記的，而且模組的函式怎麼叫都叫不到。
void checkOnlyCoreLeft(CoreServices& services) {
    const auto tabs = services.ui.topTabs();
    REQUIRE(tabs.size() == 1);
    CHECK(tabs[0].toMap().value(QStringLiteral("id")) == QStringLiteral("core/tab"));
    CHECK_FALSE(services.navigator.open(kTab));
    const auto& commands = services.ui.commands();
    REQUIRE(commands.list().size() == 1);
    CHECK(commands.run(QStringLiteral("core/command")));
    REQUIRE(services.ui.searchProviders().size() == 1);
    CHECK(services.ui.searchProvider(QStringLiteral("core")) != nullptr);

    const int before = probe().calls;
    CHECK_FALSE(commands.run(kCommand));
    CHECK(commands.value(kCommand).isEmpty());
    CHECK_FALSE(commands.isEnabled(kCommand));
    CHECK_FALSE(commands.requestOptions(kCommand, [](const auto&) {}));
    CHECK_FALSE(commands.choose(kCommand, QStringLiteral("x")));
    services.searchHub.search(QStringLiteral("a"), 5);
    CHECK(services.searchHub.groups().isEmpty());
    CHECK_FALSE(services.searchHub.activate(kProvider, QStringLiteral("group"),
                                            QStringLiteral("item"), SearchAction::Activate));
    CHECK_FALSE(services.searchHub.showAll(kProvider));
    CHECK(probe().calls == before);
    CHECK(probe().usedAfterGone == 0);
}

/// 每個測試自己的設定檔。
struct Settings {
    QTemporaryDir dir{QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/ui-release-XXXXXX")};
    QString path() const { return dir.filePath(QStringLiteral("settings.ini")); }
};

} // namespace

TEST_CASE("AC-37-3：start() 登記後丟例外的模組，指令、搜尋提供者與上排分頁都收回") {
    probe() = {};
    const Settings settings;
    REQUIRE(settings.dir.isValid());
    CoreServices services;
    addCoreEntries(services);
    ModuleManager manager(services, settings.path(), {uiModule<true>()});
    manager.startAll();
    REQUIRE(manager.statuses().front().state == core::ModuleStatus::State::Failed);
    CHECK_FALSE(probe().alive);
    checkOnlyCoreLeft(services);
}

TEST_CASE("AC-37-3：stopAll() 之後指令、搜尋提供者與上排分頁都收回，遲到的回覆丟掉") {
    probe() = {};
    const Settings settings;
    REQUIRE(settings.dir.isValid());
    CoreServices services;
    addCoreEntries(services);
    ModuleManager manager(services, settings.path(), {uiModule<false>()});
    manager.startAll();
    REQUIRE(manager.statuses().front().state == core::ModuleStatus::State::Started);

    // 執行中時全部叫得到
    CHECK(services.ui.topTabs().size() == 2);
    REQUIRE(services.navigator.open(kTab));
    CHECK(services.navigator.currentTopTab() == kTab);
    const auto& commands = services.ui.commands();
    CHECK(commands.run(kCommand));
    CHECK(commands.value(kCommand) == QStringLiteral("值"));
    int options = 0;
    REQUIRE(commands.requestOptions(kCommand, [&](const auto&) { ++options; }));
    services.searchHub.search(QStringLiteral("a"), 5);
    REQUIRE(services.searchHub.groups().size() == 1);

    manager.stopAll();
    CHECK_FALSE(probe().alive);
    // 已經拿到的結果執行不了，所以一起拿掉
    CHECK(services.searchHub.groups().isEmpty());
    REQUIRE(probe().lateOptions);
    REQUIRE(probe().lateSearch);
    probe().lateOptions({{QStringLiteral("late"), {}, {}, false}});
    probe().lateSearch({{QStringLiteral("late"), {}, 0, -1, {}}});
    CHECK(options == 0);
    CHECK(services.searchHub.groups().isEmpty());
    CHECK(services.navigator.currentTopTab().isEmpty());
    // 其他種類照舊不收回
    CHECK(services.ui.pageIds().contains(QStringLiteral("test/page")));
    checkOnlyCoreLeft(services);
}

TEST_CASE("AC-37-1：停用的模組沒有上排分頁、指令與搜尋提供者") {
    probe() = {};
    const Settings settings;
    REQUIRE(settings.dir.isValid());
    {
        QSettings ini(settings.path(), QSettings::IniFormat);
        ini.setValue(QStringLiteral("modules/UIMOD/enabled"), false);
    }
    CoreServices services;
    addCoreEntries(services);
    ModuleManager manager(services, settings.path(), {uiModule<false>()});
    manager.startAll();
    REQUIRE(manager.statuses().front().state == core::ModuleStatus::State::Disabled);
    checkOnlyCoreLeft(services);
    CHECK(probe().calls == 0);
}
