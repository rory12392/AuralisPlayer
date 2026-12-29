// 刪除資料夾但不跟進連結（T-188）：QDir::removeRecursively 會走進 junction，刪到資料夾外的檔案。
#pragma once

#include <QString>

namespace auralis::core {

/// 刪除 base 底下的 path（檔案或資料夾，含底下全部）。base 照一般路徑開（可以經過連結，由呼叫端
/// 保證可信）；從 base 往下每一層都相對於上一層開著的 handle 開，不再經過路徑字串，所以刪到一半
/// 有人把某一層換成連結也走不出去。base 到 path 之間任何一層是重新解析點（符號連結、junction…）
/// 時不刪、回傳 false；path 本身與底下碰到的重新解析點只刪它本身、不往下走。
/// path 不在 base 底下或等於 base 時回傳 false。不存在算成功；有任何一項刪不掉時回傳 false
/// （其餘照刪）；比 base 深超過 256 層的不刪。兩個參數都是一般路徑（不帶 \\?\）。
/// 執行緒：任何執行緒。
bool removeTreeNoFollow(const QString& base, const QString& path);

/// 把 base 底下的 from 改名成 to（同一個磁碟），一樣從 base 逐層相對開、不經過路徑字串：
/// 兩邊到上一層為止任何一層是重新解析點、from 本身是重新解析點、to 已存在時不做，回傳 false。
/// 執行緒：任何執行緒。
bool moveNoFollow(const QString& base, const QString& from, const QString& to);

/// 把 source（一般路徑，只讀）的內容複製成 base 底下的新檔 to（P-150）。to 的上層資料夾不在時一起
/// 建；從 base 往下每一層都相對於上一層開著的 handle 開或建，不經過路徑字串：中間任何一層是
/// 重新解析點、to 已存在（包含連結）時不做、不覆寫。內容超過 maxBytes 時停下來。
/// 只複製內容，不帶屬性、時間與替代資料流。成功時回傳複製的位元組數；失敗時回傳 -1，
/// 寫到一半的檔案會刪掉（建好的空資料夾留給呼叫端清）。base 要已經存在。
/// 執行緒：任何執行緒。
qint64 copyFileNoFollow(const QString& base, const QString& source, const QString& to,
                        qint64 maxBytes);

} // namespace auralis::core
