#pragma once

#include "album_list.h"

namespace auralis::mod::lib {

/// 封面牆按一個鍵跳到首字符合的專輯（AC-37-6）：從 from 的下一張往後找，到底從頭接，
/// 最後才輪到 from 自己；from 是 -1 時從第一張找起。沒有符合的回傳 -1。
/// key 是按鍵的 ASCII 字元（字母大小寫都可以）：同時代表英文字母或數字，以及大千式鍵盤的注音首字
/// （A＝以 A 開頭，或首字注音「ㄇ」）。比對專輯名，byArtist 時比顯示藝人；
/// 不分大小寫、全形半形與重音，忽略開頭的標點與空白。任何執行緒。
int nextAlbumStartingWith(const QList<AlbumEntry>& albums, int from, char16_t key, bool byArtist);

} // namespace auralis::mod::lib
