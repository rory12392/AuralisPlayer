// 指令面板的模型（AC-37-3，T-240）：分組與筆數、指令比對、去抖與舊結果、
// 改字後馬上按 Enter（T-246）、選取跟著哪一筆、第二層選項與遲到的回覆、模組收回。
// 用假的模組（palette_probe.h）；畫面與鍵盤在 tst_command_palette。
#include "palette_fixture.h"

#include <catch2/generators/catch_generators.hpp>

#include <QSignalSpy>

using namespace auralis;
using Fixture = auralis::test::PaletteFixture;
using auralis::ui::PaletteController;
using Kind = PaletteController::RowKind;
using Action = PaletteController::Action;

TEST_CASE("AC-37-3：打開時沒有文字，顯示常用指令；停用的不能選、不能執行") {
    Fixture f;
    f.palette.open();
    CHECK(f.palette.opened());
    CHECK(f.titles() == QStringList{QStringLiteral("常用指令"), QStringLiteral("測試指令"),
                                    QStringLiteral("測試清單…"), QStringLiteral("測試停用")});
    CHECK(f.palette.countText().isEmpty());
    CHECK(f.palette.data(f.palette.index(1), PaletteController::DetailRole).toString() ==
          QStringLiteral("開啟"));
    CHECK_FALSE(f.palette.data(f.palette.index(3), PaletteController::UsableRole).toBool());
    CHECK(f.palette.currentIndex() == 1);
    f.palette.move(-1); // 到頭不動
    CHECK(f.palette.currentIndex() == 1);
    f.palette.move(1);
    f.palette.move(1); // 停用的跳過，後面沒有可以選的
    CHECK(f.palette.currentIndex() == 2);
    f.palette.activateRow(3);
    f.palette.activateRow(0);
    CHECK(f.palette.opened());
    CHECK(f.probe.takeLog().isEmpty());
}

TEST_CASE("AC-37-3：結果分組、每組最多 5 筆、「顯示全部結果」、不知道總數時寫「至少」") {
    Fixture f;
    f.palette.open(QStringLiteral("曲"));
    // 帶字打開不用等去抖
    CHECK(f.titles() == QStringList{QStringLiteral("曲目"), QStringLiteral("曲目 1"),
                                    QStringLiteral("曲目 2"), QStringLiteral("曲目 3"),
                                    QStringLiteral("曲目 4"), QStringLiteral("曲目 5"),
                                    QStringLiteral("在所有曲目顯示全部結果")});
    CHECK(f.palette.countText() == QStringLiteral("至少 5 筆"));
    CHECK(f.palette.currentTitle() == QStringLiteral("曲目 1"));

    f.type(QStringLiteral("目 30"));
    CHECK(f.palette.countText() == QStringLiteral("1 筆"));
    // 指令用標題與別名比對，不分大小寫與全形半形
    f.type(QStringLiteral("ａＬPHA"));
    CHECK(f.titles() == QStringList{QStringLiteral("指令"), QStringLiteral("測試指令")});
    f.type(QStringLiteral("清單 測試"));
    CHECK(f.titles() == QStringList{QStringLiteral("指令"), QStringLiteral("測試清單…")});

    f.type(QStringLiteral(" zz "));
    CHECK(f.palette.rowCount() == 0);
    CHECK(f.palette.currentIndex() == -1);
    CHECK(f.palette.emptyText() == QStringLiteral("找不到「zz」"));
    CHECK(f.palette.countText() == QStringLiteral("0 筆"));
    f.palette.activate();
    CHECK(f.palette.opened());
    // 清空：馬上回到常用指令
    f.palette.setText({});
    CHECK(f.titles().value(0) == QStringLiteral("常用指令"));
    CHECK(f.palette.emptyText().isEmpty());
}

TEST_CASE("AC-37-3：三種動作交給提供者，做完關閉；指令只有 Enter 有作用") {
    Fixture f;
    const auto run = [&](Action action) {
        f.palette.open(QStringLiteral("曲目 7"));
        f.palette.activate(static_cast<int>(action));
        CHECK_FALSE(f.palette.opened());
        CHECK(f.palette.rowCount() == 0);
        QString log = f.probe.takeLog();
        return log.remove(QStringLiteral("search 曲目 7; "));
    };
    CHECK(run(Action::Activate) == QStringLiteral("play tracks/7"));
    CHECK(run(Action::PlayNext) == QStringLiteral("next tracks/7"));
    CHECK(run(Action::Enqueue) == QStringLiteral("queue tracks/7"));

    f.palette.open();
    f.palette.activate(static_cast<int>(Action::PlayNext));
    f.palette.activate(static_cast<int>(Action::Enqueue));
    CHECK(f.palette.opened());
    CHECK(f.probe.takeLog().isEmpty());
    f.palette.activate();
    CHECK_FALSE(f.palette.opened());
    CHECK(f.probe.takeLog() == QStringLiteral("run"));
}

TEST_CASE("AC-37-3：快速打字只查最後的文字，新結果到之前留著舊的") {
    Fixture f;
    f.palette.open(QStringLiteral("曲目 1"));
    REQUIRE(f.palette.currentTitle() == QStringLiteral("曲目 1"));
    f.probe.takeLog();
    f.probe.hold = true;
    QSignalSpy resets(&f.palette, &QAbstractItemModel::modelReset);
    f.palette.setText(QStringLiteral("曲目"));
    f.palette.setText(QStringLiteral("曲"));
    f.palette.setText(QStringLiteral("曲目 2"));
    QTRY_COMPARE_WITH_TIMEOUT(f.probe.heldCount(), 1, 1000);
    CHECK(f.probe.takeLog() == QStringLiteral("search 曲目 2"));
    // 還沒回覆：畫面沒變，也沒有清空過
    CHECK(resets.count() == 0);
    CHECK(f.palette.currentTitle() == QStringLiteral("曲目 1"));

    SECTION("關掉之後才到的回覆丟掉") {
        f.palette.close();
        f.probe.release();
        CHECK_FALSE(f.palette.opened());
        CHECK(f.palette.rowCount() == 0);
    }
    SECTION("先送的查詢後到，不會蓋掉新的") {
        f.type(QStringLiteral("曲目 3"));
        REQUIRE(f.probe.heldCount() == 2);
        f.probe.release(1);
        CHECK(f.palette.currentTitle() == QStringLiteral("曲目 3"));
        f.probe.release(0);
        CHECK(f.palette.currentTitle() == QStringLiteral("曲目 3"));
    }
    SECTION("提供者很慢：不先寫找不到，指令先出現") {
        f.type(QStringLiteral("zz"));
        QTest::qWait(PaletteController::kCollectMs + 40);
        CHECK(f.palette.rowCount() == 0);
        CHECK(f.palette.emptyText().isEmpty());
        f.type(QStringLiteral("測試"));
        QTRY_COMPARE_WITH_TIMEOUT(f.palette.currentTitle(), QStringLiteral("測試指令"), 1000);
    }
}

TEST_CASE("AC-37-3：改字後馬上按 Enter，等新的結果出現才執行，而且只執行一次") {
    Fixture f;
    f.palette.open(QStringLiteral("曲目 1"));
    f.probe.takeLog();
    QSignalSpy resets(&f.palette, &QAbstractItemModel::modelReset);
    f.palette.setText(QStringLiteral("曲目 2"));

    SECTION("去抖期間：馬上送出查詢，回覆之後執行") {
        f.probe.hold = true;
        f.palette.activate();
        CHECK(f.probe.takeLog() == QStringLiteral("search 曲目 2"));
        CHECK(resets.count() == 0); // 舊的列留著，沒有清空過
        f.probe.release();
        CHECK(f.probe.takeLog() == QStringLiteral("play tracks/2"));
        CHECK_FALSE(f.palette.opened());
        QTest::qWait(PaletteController::kCollectMs + PaletteController::kDebounceMs);
        CHECK(f.probe.takeLog().isEmpty());
    }
    SECTION("等回覆期間：Shift+Enter、Ctrl+Enter 也一樣，按兩次以最後一次為準") {
        f.probe.hold = true;
        REQUIRE(f.until([&] { return f.probe.heldCount() == 1; }));
        f.probe.takeLog();
        f.palette.activate(static_cast<int>(Action::Enqueue));
        f.palette.activate(static_cast<int>(Action::PlayNext));
        CHECK(f.probe.takeLog().isEmpty());
        CHECK(f.palette.opened());
        f.probe.release();
        CHECK(f.probe.takeLog() == QStringLiteral("next tracks/2"));
        CHECK_FALSE(f.palette.opened());
    }
    SECTION("改字之前移動過的不算；提供者馬上回覆時同一下就執行") {
        f.type(QStringLiteral("曲目"));
        f.palette.move(2);
        REQUIRE(f.palette.currentTitle() == QStringLiteral("曲目 3"));
        f.probe.takeLog();
        f.typeAndEnter(QStringLiteral("曲目 4"));
        CHECK(f.probe.takeLog() == QStringLiteral("search 曲目 4; play tracks/4"));
    }
}

TEST_CASE("AC-37-3：等待中的 Enter 在改字、Esc、關閉、進出第二層時取消") {
    Fixture f;
    f.palette.open(QStringLiteral("測試"));
    f.probe.hold = true;
    f.typeAndEnter(QStringLiteral("測試清單"));
    REQUIRE(f.probe.heldCount() == 1);
    f.probe.takeLog();

    SECTION("改字") {
        f.type(QStringLiteral("曲目 3"));
        REQUIRE(f.probe.heldCount() == 2);
        f.probe.releaseAll();
        CHECK(f.palette.currentTitle() == QStringLiteral("曲目 3"));
        CHECK(f.palette.opened());
        CHECK(f.probe.takeLog() == QStringLiteral("search 曲目 3"));
    }
    SECTION("Esc、關閉") {
        GENERATE(true, false) ? f.palette.back() : f.palette.close();
        CHECK_FALSE(f.palette.opened());
        f.probe.release();
        f.probe.hold = false; // 再打開也不會執行
        f.palette.open(QStringLiteral("曲目 3"));
        CHECK(f.palette.opened());
        CHECK(f.probe.takeLog() == QStringLiteral("search 曲目 3"));
    }
    SECTION("進出第二層") {
        f.palette.activateRow(2);
        REQUIRE(f.palette.levelTitle() == QStringLiteral("測試清單…"));
        f.palette.back();
        f.probe.releaseAll();
        CHECK(f.palette.text() == QStringLiteral("測試清單"));
        CHECK(f.palette.currentTitle() == QStringLiteral("測試清單…"));
        CHECK(f.palette.levelTitle().isEmpty());
        CHECK(f.palette.opened());
    }
}

TEST_CASE("AC-37-3：等待中的 Enter 等全部提供者回覆或到上限才執行；沒有可用的列時不做事") {
    Fixture f;
    const QString command = QStringLiteral("曲目 3 的指令");
    f.addCommand(command); // 開面板時就抄下指令清單，要先加
    f.palette.open(QStringLiteral("曲目 1"));
    f.probe.takeLog();
    f.probe.hold = true;
    SECTION("沒有結果") {
        f.typeAndEnter(QStringLiteral("zz"));
        f.probe.release();
        CHECK(f.palette.emptyText() == QStringLiteral("找不到「zz」"));
        f.probe.hold = false;
        f.type(QStringLiteral("曲目 2"));
        CHECK(f.palette.opened());
        CHECK(f.probe.takeLog() == QStringLiteral("search zz; search 曲目 2"));
    }
    SECTION("先顯示空的、還沒寫找不到：這時按的也等") {
        f.palette.setText(QStringLiteral("曲目 2"));
        REQUIRE(f.until([&] { return f.palette.rowCount() == 0; }));
        f.palette.activate();
        f.probe.takeLog();
        f.probe.release();
        CHECK(f.probe.takeLog() == QStringLiteral("play tracks/2"));
        CHECK_FALSE(f.palette.opened());
    }
    SECTION("寫了找不到之後才到的結果：只顯示，不執行") {
        f.typeAndEnter(QStringLiteral("曲目 2"));
        REQUIRE(f.until([&] { return !f.palette.emptyText().isEmpty(); }, f.kPatienceMs));
        f.probe.release();
        CHECK(f.palette.currentTitle() == QStringLiteral("曲目 2"));
        CHECK(f.palette.opened()); // 執行了就會關閉
    }
    SECTION("指令先出現：曲目到了執行曲目，一直不回覆時到上限執行指令") {
        const bool replies = GENERATE(true, false);
        f.typeAndEnter(QStringLiteral("曲目 3"));
        REQUIRE(f.until([&] { return f.palette.currentTitle() == command; }));
        f.probe.takeLog();
        if (replies) {
            f.probe.release();
        }
        REQUIRE(f.until([&] { return !f.palette.opened(); }, f.kPatienceMs));
        CHECK(f.probe.takeLog() == (replies ? QStringLiteral("play tracks/3") : QString()));
        CHECK(f.commandRuns == (replies ? 0 : 1));
    }
    SECTION("指令出現之後才按的 Enter 馬上執行看得到的那一列") {
        f.palette.setText(QStringLiteral("曲目 3"));
        REQUIRE(f.until([&] { return f.palette.currentTitle() == command; }));
        f.palette.activate();
        CHECK(f.commandRuns == 1);
    }
}

TEST_CASE("AC-37-3：改字之後用方向鍵或滑鼠選了一列，Enter 馬上執行那一列") {
    Fixture f;
    f.palette.open(QStringLiteral("曲目"));
    f.probe.hold = true;
    f.palette.setText(QStringLiteral("曲目 2"));
    f.probe.takeLog();
    SECTION("方向鍵") {
        f.palette.move(2); // 小標在第 0 列，第 3 列是曲目 3
        f.palette.activate();
        CHECK(f.probe.takeLog() == QStringLiteral("play tracks/3"));
    }
    SECTION("滑鼠") {
        f.palette.activateRow(4);
        CHECK(f.probe.takeLog() == QStringLiteral("play tracks/4"));
    }
    SECTION("先按 Enter 再選：等待中的作廢，再按一次才執行") {
        f.palette.activate();
        GENERATE(true, false) ? f.palette.move(2) : f.palette.moveToFirst();
        f.probe.release();
        CHECK(f.probe.takeLog() == QStringLiteral("search 曲目 2")); // 回覆到了也不執行
        f.palette.activate();
        CHECK(f.probe.takeLog() == QStringLiteral("play tracks/2")); // 選的不在新結果裡，回第一筆
    }
    CHECK_FALSE(f.palette.opened());
}

TEST_CASE("AC-37-3：結果更新時的選取：沒移動過停在第一筆，移動過跟著同一筆，不見了回第一筆") {
    Fixture f;
    f.palette.open(QStringLiteral("曲目 1"));
    f.type(QStringLiteral("曲目 2"));
    CHECK(f.palette.currentTitle() == QStringLiteral("曲目 2"));
    f.palette.move(1);
    f.palette.move(1);
    REQUIRE(f.palette.currentTitle() == QStringLiteral("曲目 21"));
    f.type(QStringLiteral("曲目 21"));
    CHECK(f.palette.currentTitle() == QStringLiteral("曲目 21"));
    f.type(QStringLiteral("曲目 2"));
    CHECK(f.palette.currentTitle() == QStringLiteral("曲目 21"));
    f.type(QStringLiteral("曲目 3"));
    CHECK(f.palette.currentTitle() == QStringLiteral("曲目 3"));
    // 回到第一筆之後就當作沒移動過
    f.type(QStringLiteral("曲目"));
    CHECK(f.palette.currentTitle() == QStringLiteral("曲目 1"));
}

TEST_CASE("AC-37-3：「顯示全部結果」帶目前的文字，去抖還沒到也一樣") {
    Fixture f;
    f.palette.open(QStringLiteral("曲"));
    f.palette.moveToShowAll();
    CHECK(f.palette.currentKind() == static_cast<int>(Kind::ShowAll));
    f.palette.moveToFirst();
    CHECK(f.palette.currentTitle() == QStringLiteral("曲目 1"));
    f.palette.moveToShowAll();
    f.palette.setText(QStringLiteral("曲目"));
    f.palette.activate();
    CHECK_FALSE(f.palette.opened());
    CHECK(f.probe.takeLog().endsWith(QStringLiteral("all 曲目")));
}

TEST_CASE("AC-37-3：第二層選項：進去、篩選、選、回上一層還原文字與選取") {
    Fixture f;
    f.palette.open(QStringLiteral("測試"));
    f.palette.move(1);
    REQUIRE(f.palette.currentTitle() == QStringLiteral("測試清單…"));
    f.palette.activate();
    CHECK(f.palette.opened());
    CHECK(f.palette.levelTitle() == QStringLiteral("測試清單…"));
    CHECK(f.palette.text().isEmpty());
    CHECK(f.titles() == QStringList{QStringLiteral("甲"), QStringLiteral("乙")});
    CHECK(f.palette.data(f.palette.index(1), PaletteController::MarkedRole).toBool());
    f.palette.setText(QStringLiteral("第一"));
    CHECK(f.titles() == QStringList{QStringLiteral("甲")});
    f.palette.setText(QStringLiteral("丙"));
    CHECK(f.palette.emptyText() == QStringLiteral("找不到「丙」"));

    f.palette.back();
    CHECK(f.palette.opened());
    CHECK(f.palette.levelTitle().isEmpty());
    CHECK(f.palette.text() == QStringLiteral("測試"));
    CHECK(f.palette.currentTitle() == QStringLiteral("測試清單…"));
    f.palette.activate();
    f.palette.move(1);
    f.probe.takeLog();
    f.palette.activate();
    CHECK(f.probe.takeLog() == QStringLiteral("choose b"));
    CHECK_FALSE(f.palette.opened());
    // 下次打開是第一層
    f.palette.open();
    CHECK(f.palette.levelTitle().isEmpty());
    f.palette.back();
    CHECK_FALSE(f.palette.opened());
}

TEST_CASE("AC-37-3：遲到的第二層選項丟掉") {
    Fixture f;
    f.probe.hold = true;
    f.palette.open();
    f.palette.move(1);
    f.palette.activate();
    REQUIRE(f.probe.heldCount() == 1);
    CHECK(f.palette.emptyText() == QStringLiteral("正在讀取…"));
    SECTION("回上一層之後") {
        f.palette.back();
        f.probe.release();
        CHECK(f.titles().value(0) == QStringLiteral("常用指令"));
    }
    SECTION("關閉之後") {
        f.palette.close();
        f.probe.release();
        CHECK(f.palette.rowCount() == 0);
        f.palette.open();
        CHECK(f.titles().value(0) == QStringLiteral("常用指令"));
    }
    SECTION("又進去一次：只收這一次的") {
        f.palette.back();
        f.palette.activate();
        REQUIRE(f.probe.heldCount() == 2);
        f.probe.release(0);
        CHECK(f.palette.emptyText() == QStringLiteral("正在讀取…"));
        f.probe.release(0);
        CHECK(f.titles() == QStringList{QStringLiteral("甲"), QStringLiteral("乙")});
    }
}

TEST_CASE("AC-37-3：模組停用（收回）後它的結果與指令都不見，其他的照常") {
    Fixture f;
    f.addCommand(QStringLiteral("曲風"));
    f.palette.open(QStringLiteral("曲"));
    CHECK(f.titles().contains(QStringLiteral("曲目 1")));
    f.probe.remove();
    CHECK(f.titles() == QStringList{QStringLiteral("指令"), QStringLiteral("曲風")});
    f.palette.close();
    f.palette.open();
    CHECK(f.titles() == QStringList{QStringLiteral("常用指令"), QStringLiteral("曲風")});
    // 沒有任何提供者時查詢馬上有結果
    f.type(QStringLiteral("zz"));
    CHECK(f.palette.emptyText() == QStringLiteral("找不到「zz」"));
}
