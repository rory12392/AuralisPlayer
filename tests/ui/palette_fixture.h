#pragma once

#include "palette/palette_controller.h"
#include "palette_probe.h"

#include <catch2/catch_test_macros.hpp>

#include <QTest>

namespace auralis::test {

/// 指令面板的模型接上假的模組（palette_probe.h）。
struct PaletteFixture {
    using Kind = ui::PaletteController::RowKind;

    PaletteProbe probe;
    core::UiRegistryImpl registry;
    core::SearchHub hub{registry};
    ui::PaletteController palette{registry, hub};

    PaletteFixture() {
        probe.registry = &registry;
        probe.install();
    }
    QStringList titles() const {
        QStringList list;
        for (int row = 0; row < palette.rowCount(); ++row) {
            list.append(
                palette.data(palette.index(row), ui::PaletteController::TitleRole).toString());
        }
        return list;
    }
    /// 打字並等到這段文字的結果出現。
    void type(const QString& text) {
        palette.setText(text);
        QTest::qWait(ui::PaletteController::kDebounceMs + 40);
    }
    /// 打字後馬上按 Enter。
    void typeAndEnter(const QString& text) {
        palette.setText(text);
        palette.activate();
    }
    /// 加一個核心的指令，執行時 commandRuns 加一。
    void addCommand(const QString& title) {
        UiCommand command;
        command.id = QStringLiteral("core/x");
        command.title = title;
        command.run = [this] {
            ++commandRuns;
        };
        registry.addCommand(command);
    }
    /// 等到條件成立，逾時回傳 false，用 REQUIRE 接。QTRY_ 系列逾時只會讓函式返回，Catch2
    /// 不知道失敗，不能用。
    template <typename Condition> static bool until(Condition condition, int timeoutMs = 1000) {
        return QTest::qWaitFor(condition, timeoutMs);
    }
    int commandRuns = 0;
    /// 等到面板不再等提供者（寫「找不到」）的上限，另留餘裕。
    static constexpr int kPatienceMs = ui::PaletteController::kGiveUpMs + 3000;
    void moveTo(Kind kind) {
        for (int i = 0; i < 40 && palette.currentKind() != static_cast<int>(kind); ++i) {
            palette.move(1);
        }
        REQUIRE(palette.currentKind() == static_cast<int>(kind));
    }
};

} // namespace auralis::test
