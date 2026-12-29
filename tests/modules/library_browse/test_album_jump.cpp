// 封面牆按一個鍵跳到首字符合的專輯（T-236，AC-37-6）：注音首字的轉換、往後找並循環、
// 比對欄位、沒有符合與空音樂庫，以及幾千張專輯時的耗時。
#include "album_jump.h"
#include "albums_model.h"
#include "lib_memory_library.h"
#include "zhuyin_initial.h"

#include <catch2/catch_test_macros.hpp>

#include <QElapsedTimer>
#include <QThread>

#include <cstdio>
#include <memory>

using namespace auralis;
using namespace auralis::test;
using namespace auralis::mod::lib;

namespace {

/// 每個字的注音首字接成一個字串；沒有的是「-」。
QString initials(const QString& text) {
    QString result;
    for (const QChar c : text) {
        const QChar initial = zhuyinInitial(c);
        result += initial.isNull() ? QChar(u'-') : initial;
    }
    return result;
}

QList<AlbumEntry> albumsOf(const QStringList& titles, const QStringList& artists = {}) {
    QList<AlbumEntry> albums;
    for (qsizetype i = 0; i < titles.size(); ++i) {
        AlbumEntry entry;
        entry.info = memAlbum(i + 1, titles.at(i), {});
        entry.artist = artists.value(i);
        albums.append(entry);
    }
    return albums;
}

} // namespace

TEST_CASE("AC-37-6：中文字轉成注音首字") {
    // 每個聲母與介音、韻母
    CHECK(initials(QStringLiteral("北平明風大天南林歌開花今秋小中春山人走草三")) ==
          QStringLiteral("ㄅㄆㄇㄈㄉㄊㄋㄌㄍㄎㄏㄐㄑㄒㄓㄔㄕㄖㄗㄘㄙ"));
    CHECK(initials(QStringLiteral("阿喔惡愛奧歐安恩昂而夜五月")) ==
          QStringLiteral("ㄚㄛㄜㄞㄠㄡㄢㄣㄤㄦㄧㄨㄩ"));
    // 每一段的第一個字與前一個字
    CHECK(initials(QStringLiteral("八部妑曝媽穆伐鰒耷働他憅那瘧拉")) ==
          QStringLiteral("ㄅㄅㄆㄆㄇㄇㄈㄈㄉㄉㄊㄊㄋㄋㄌ"));
}

TEST_CASE("AC-37-6：系統讀音少見的常用字照平常的讀音") {
    CHECK(initials(QStringLiteral("陳孫夏葉沈吃日紅青無我")) ==
          QStringLiteral("ㄔㄙㄒㄧㄕㄔㄖㄏㄑㄨㄨ"));
}

TEST_CASE("AC-37-6：簡體字先轉繁體；不是中文字的沒有注音首字") {
    CHECK(initials(QStringLiteral("张陈东乐发")) == QStringLiteral("ㄓㄔㄉㄌㄈ"));
    CHECK(initials(QStringLiteral("aZ1あア。ㄅ")) == QStringLiteral("-------"));
    CHECK(zhuyinInitial(QChar()).isNull());
}

TEST_CASE("AC-37-6：大千式鍵盤的按鍵對到注音，聲調鍵沒有") {
    CHECK(zhuyinForKey(u'1') == QChar(u'ㄅ'));
    CHECK(zhuyinForKey(u'A') == QChar(u'ㄇ'));
    CHECK(zhuyinForKey(u'-') == QChar(u'ㄦ'));
    CHECK(zhuyinForKey(u'/') == QChar(u'ㄥ'));
    for (const char16_t tone : {u'3', u'4', u'6', u'7'}) {
        CHECK(zhuyinForKey(tone).isNull());
    }
}

TEST_CASE("AC-37-6：從目前這張往後找第一張符合的，找到底從頭接，重複按跳下一張") {
    const auto albums = albumsOf({"Abbey Road", QStringLiteral("夜航"), QStringLiteral("米"),
                                  "blue", QStringLiteral("月光"), "1989", QStringLiteral("別")});
    // A：以 A 開頭，或首字注音ㄇ
    CHECK(nextAlbumStartingWith(albums, -1, u'A', false) == 0);
    CHECK(nextAlbumStartingWith(albums, 0, u'A', false) == 2);
    CHECK(nextAlbumStartingWith(albums, 2, u'A', false) == 0);
    CHECK(nextAlbumStartingWith(albums, 4, u'a', false) == 0); // 不分大小寫
    // 1：以 1 開頭，或ㄅ
    CHECK(nextAlbumStartingWith(albums, 0, u'1', false) == 5);
    CHECK(nextAlbumStartingWith(albums, 5, u'1', false) == 6);
    CHECK(nextAlbumStartingWith(albums, 6, u'1', false) == 5);
    // 只有一張符合：留在自己
    CHECK(nextAlbumStartingWith(albums, 3, u'B', false) == 3);
    // 沒有符合的、空音樂庫
    CHECK(nextAlbumStartingWith(albums, 3, u'Q', false) == -1);
    CHECK(nextAlbumStartingWith({}, -1, u'A', false) == -1);
}

TEST_CASE("AC-37-6：忽略開頭標點與全形、重音；依藝人排序時比藝人") {
    const auto albums = albumsOf({QStringLiteral("「夜」"), QStringLiteral("Ｂｌｕｅ"),
                                  QStringLiteral("  …Élan"), QStringLiteral("？！"), QString()},
                                 {"Zed", QStringLiteral("周杰倫"), "Abe", "Bob", "Kim"});
    CHECK(nextAlbumStartingWith(albums, -1, u'U', false) == 0);
    CHECK(nextAlbumStartingWith(albums, -1, u'B', false) == 1);
    CHECK(nextAlbumStartingWith(albums, -1, u'E', false) == 2);
    CHECK(nextAlbumStartingWith(albums, -1, u'B', true) == 3);
    CHECK(nextAlbumStartingWith(albums, -1, u'5', true) == 1);
    CHECK(nextAlbumStartingWith(albums, -1, u'5', false) == -1);
}

TEST_CASE("AC-37-6：4,000 張專輯時按一下在 100 毫秒內找到（第一次、快取都空的）") {
    QStringList titles;
    for (int i = 0; i < 4000; ++i) {
        // 每張的首字都不同，快取幫不上忙；不會有ㄅ
        const QChar first(static_cast<char16_t>(0x4E00 + i * 5));
        const bool skip = zhuyinInitial(first) == QChar(u'ㄅ');
        titles.append((skip ? QStringLiteral("中") : QString(first)) + QString::number(i));
    }
    AlbumsModel model;
    model.update(albumsOf(titles));
    double worst = 0;
    int found = 0;
    // 每條執行緒有自己的快取：換一條執行緒量第一次
    std::unique_ptr<QThread> fresh(QThread::create([&] {
        QElapsedTimer timer;
        timer.start();
        found = model.nextStartingWith(0, Qt::Key_1, false);
        worst = static_cast<double>(timer.nsecsElapsed()) / 1e6;
    }));
    fresh->start();
    fresh->wait();
    std::printf("4,000 張、沒有符合（找完整份）：第一次 %.1f ms\n", worst);
    CHECK(found == -1);
    CHECK(worst < 100.0);
}
