#include "album_jump.h"

#include "zhuyin_initial.h"

namespace auralis::mod::lib {

namespace {

/// 比對用的首字：跳過開頭的標點與空白，拆掉全形與重音（「Ａ」「á」→「A」）。沒有時是空的 QChar。
QChar leadingCharacter(const QString& text) {
    for (const QChar c : text) {
        if (c.isSurrogate()) {
            return {}; // 罕用字沒有注音可以比
        }
        if (c.isLetterOrNumber()) {
            return c.unicode() < 0x80
                       ? c.toUpper()
                       : QString(c).normalized(QString::NormalizationForm_KD).front().toUpper();
        }
    }
    return {};
}

} // namespace

int nextAlbumStartingWith(const QList<AlbumEntry>& albums, int from, char16_t key, bool byArtist) {
    const QChar letter = QChar(key).toUpper();
    const QChar zhuyin = zhuyinForKey(letter.unicode());
    const int count = static_cast<int>(albums.size());
    for (int step = 1; step <= count; ++step) {
        const int row = (qMax(from, -1) + step) % count;
        const AlbumEntry& album = albums.at(row);
        const QChar first = leadingCharacter(byArtist ? album.artist : album.info.title);
        if (first.isNull()) {
            continue;
        }
        if (first == letter ||
            (!zhuyin.isNull() && (first == zhuyin || zhuyinInitial(first) == zhuyin))) {
            return row;
        }
    }
    return -1;
}

} // namespace auralis::mod::lib
