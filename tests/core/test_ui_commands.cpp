// 指令登記（US-37 AC-37-3）：UiRegistry::addCommand 與核心的 CommandRegistry。
#include "ui/ui_registry_impl.h"

#include <catch2/catch_test_macros.hpp>

#include <stdexcept>

using auralis::UiCommand;
using auralis::UiCommandOption;
using auralis::UiCommandOptionsReply;
using auralis::core::UiRegistryImpl;

namespace {

QStringList g_messages;

void collectMessage(QtMsgType, const QMessageLogContext&, const QString& message) {
    g_messages.append(message);
}

/// 測試期間收下 Qt 的日誌訊息（都在主執行緒）。
struct LogCapture {
    QtMessageHandler previous;
    LogCapture() {
        g_messages.clear();
        previous = qInstallMessageHandler(collectMessage);
    }
    ~LogCapture() { qInstallMessageHandler(previous); }
    LogCapture(const LogCapture&) = delete;
    LogCapture& operator=(const LogCapture&) = delete;
    bool contains(const QString& text) const {
        return g_messages.join(QLatin1Char('\n')).contains(text);
    }
};

UiCommand command(const QString& id, int order = 0) {
    UiCommand result;
    result.id = id;
    result.title = id;
    result.order = order;
    return result;
}

const QString kId = QStringLiteral("test/command");

} // namespace

TEST_CASE("AC-37-3：指令依 order 排序，同一個 id 後登記的取代先登記的") {
    UiRegistryImpl registry;
    int first = 0;
    int second = 0;
    auto b = command(QStringLiteral("b"), 20);
    b.run = [&] {
        ++first;
    };
    registry.addCommand(b);
    auto a = command(QStringLiteral("a"), 10);
    a.aliases = {QStringLiteral("alias")};
    registry.addCommand(a);

    auto list = registry.commands().list();
    REQUIRE(list.size() == 2);
    CHECK(list[0].id == QStringLiteral("a"));
    CHECK(list[0].aliases == QStringList{QStringLiteral("alias")});
    CHECK_FALSE(list[0].hasOptions);
    CHECK(list[1].id == QStringLiteral("b"));

    b.order = 5;
    b.run = [&] {
        ++second;
    };
    registry.addCommand(b);
    list = registry.commands().list();
    REQUIRE(list.size() == 2);
    CHECK(list[0].id == QStringLiteral("b"));
    CHECK(registry.commands().run(QStringLiteral("b")));
    CHECK(first == 0);
    CHECK(second == 1);
    // 沒有登記的、沒有 run 的不做事
    CHECK_FALSE(registry.commands().run(QStringLiteral("沒有這個")));
    CHECK_FALSE(registry.commands().run(QStringLiteral("a")));
}

TEST_CASE("AC-37-3：指令的值與能不能用在讀取時才問，不能用時不執行") {
    UiRegistryImpl registry;
    int valueAsked = 0;
    int enabledAsked = 0;
    int runs = 0;
    bool enabled = false;
    QString value = QStringLiteral("深色");
    auto theme = command(kId);
    theme.run = [&] {
        ++runs;
    };
    theme.value = [&] {
        ++valueAsked;
        return value;
    };
    theme.enabled = [&] {
        ++enabledAsked;
        return enabled;
    };
    theme.options = [](UiCommandOptionsReply reply) {
        reply({});
    };
    theme.choose = [&](const QString&) {
        ++runs;
    };
    registry.addCommand(theme);
    const auto& commands = registry.commands();
    CHECK(commands.list().size() == 1);
    CHECK(valueAsked == 0);
    CHECK(enabledAsked == 0);

    CHECK(commands.value(kId) == QStringLiteral("深色"));
    value = QStringLiteral("淺色");
    CHECK(commands.value(kId) == QStringLiteral("淺色"));
    CHECK(valueAsked == 2);

    CHECK_FALSE(commands.isEnabled(kId));
    CHECK_FALSE(commands.run(kId));
    CHECK_FALSE(commands.requestOptions(kId, [&](const auto&) { ++runs; }));
    CHECK_FALSE(commands.choose(kId, QStringLiteral("x")));
    CHECK(runs == 0);
    enabled = true;
    CHECK(commands.isEnabled(kId));
    CHECK(commands.run(kId));
    CHECK(runs == 1);

    // 沒有給值與能不能用：值空白、一律能用
    registry.addCommand(command(QStringLiteral("plain")));
    CHECK(commands.value(QStringLiteral("plain")).isEmpty());
    CHECK(commands.isEnabled(QStringLiteral("plain")));
    CHECK_FALSE(commands.isEnabled(QStringLiteral("沒有這個")));
}

TEST_CASE("AC-37-3：第二層選項可以馬上交回，也可以之後才交回，選了以後呼叫選擇函式") {
    UiRegistryImpl registry;
    const QList<UiCommandOption> devices{
        {QStringLiteral("dac"), QStringLiteral("DAC"), QStringLiteral("WASAPI 獨占"), true},
        {QStringLiteral("hdmi"), QStringLiteral("HDMI"), {}, false}};
    UiCommandOptionsReply pending;
    bool later = false;
    QString chosen;
    auto output = command(kId);
    output.options = [&](UiCommandOptionsReply reply) {
        if (later) {
            pending = std::move(reply);
        } else {
            reply(devices);
        }
    };
    output.choose = [&](const QString& id) {
        chosen = id;
    };
    registry.addCommand(output);
    const auto& commands = registry.commands();
    CHECK(commands.list().constFirst().hasOptions);

    QList<UiCommandOption> received;
    const auto receive = [&](const QList<UiCommandOption>& options) {
        received = options;
    };
    REQUIRE(commands.requestOptions(kId, receive));
    REQUIRE(received.size() == 2);
    CHECK(received[0].id == QStringLiteral("dac"));
    CHECK(received[0].description == QStringLiteral("WASAPI 獨占"));
    CHECK(received[0].current);
    CHECK_FALSE(received[1].current);

    received.clear();
    later = true;
    REQUIRE(commands.requestOptions(kId, receive));
    CHECK(received.isEmpty());
    REQUIRE(pending);
    pending(devices);
    CHECK(received.size() == 2);

    CHECK(commands.choose(kId, QStringLiteral("hdmi")));
    CHECK(chosen == QStringLiteral("hdmi"));

    // 指令被取代之後才到的選項丟掉
    received.clear();
    registry.addCommand(command(kId));
    pending(devices);
    CHECK(received.isEmpty());
    CHECK_FALSE(commands.requestOptions(kId, receive));
}

TEST_CASE("AC-37-3：指令丟例外時程式照常並寫日誌") {
    UiRegistryImpl registry;
    auto bad = command(kId);
    bad.run = [] {
        throw std::runtime_error("run 壞了");
    };
    bad.value = []() -> QString {
        throw std::runtime_error("value 壞了");
    };
    bad.options = [](UiCommandOptionsReply) {
        throw std::runtime_error("options 壞了");
    };
    bad.choose = [](const QString&) {
        throw 42;
    };
    registry.addCommand(bad);
    auto broken = command(QStringLiteral("broken"));
    broken.enabled = []() -> bool {
        throw std::runtime_error("enabled 壞了");
    };
    registry.addCommand(broken);
    const auto& commands = registry.commands();

    const LogCapture log;
    CHECK_FALSE(commands.run(kId));
    CHECK(log.contains(QStringLiteral("run 壞了")));
    CHECK(log.contains(kId));
    CHECK(commands.value(kId).isEmpty());
    CHECK(log.contains(QStringLiteral("value 壞了")));
    CHECK_FALSE(commands.requestOptions(kId, [](const auto&) {}));
    CHECK(log.contains(QStringLiteral("options 壞了")));
    CHECK_FALSE(commands.choose(kId, QStringLiteral("x")));
    CHECK(log.contains(QStringLiteral("不明的例外")));
    CHECK_FALSE(commands.isEnabled(QStringLiteral("broken")));
    CHECK(log.contains(QStringLiteral("enabled 壞了")));
}

TEST_CASE("AC-37-3：指令執行中重新登記自己（例：換標題）不會拆掉正在執行的函式") {
    UiRegistryImpl registry;
    auto self = command(kId);
    const auto marker = std::make_shared<int>(7);
    int seen = 0;
    self.run = [&registry, &seen, marker] {
        registry.addCommand(command(kId));
        seen = *marker;
    };
    registry.addCommand(self);
    self = {};
    CHECK(registry.commands().run(kId));
    CHECK(seen == 7);
}
