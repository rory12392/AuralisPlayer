#include "zhuyin_initial.h"

#include <QHash>
#include <QStringView>

#include <array>

#include <windows.h>

namespace auralis::mod::lib {

namespace {

struct Boundary {
    char16_t initial;
    char16_t first;
};

/// 每個注音首字在 zh-TW_pronun 排序裡的第一個字，依排序先後。實際排過 U+4E00–9FFF 找出來的，
/// 沒有字以「ㄝ」「ㄟ」開頭。最後一筆是沒有讀音的字開始的地方。
constexpr std::array kBoundaries = std::to_array<Boundary>({
    {u'ㄅ', u'八'}, {u'ㄆ', u'妑'}, {u'ㄇ', u'媽'}, {u'ㄈ', u'伐'}, {u'ㄉ', u'耷'}, {u'ㄊ', u'他'},
    {u'ㄋ', u'那'}, {u'ㄌ', u'拉'}, {u'ㄍ', u'旮'}, {u'ㄎ', u'咖'}, {u'ㄏ', u'蝦'}, {u'ㄐ', u'几'},
    {u'ㄑ', u'七'}, {u'ㄒ', u'兮'}, {u'ㄓ', u'之'}, {u'ㄔ', u'妛'}, {u'ㄕ', u'尸'}, {u'ㄖ', u'入'},
    {u'ㄗ', u'仔'}, {u'ㄘ', u'呲'}, {u'ㄙ', u'厶'}, {u'ㄚ', u'吖'}, {u'ㄛ', u'喔'}, {u'ㄜ', u'妸'},
    {u'ㄞ', u'哀'}, {u'ㄠ', u'凹'}, {u'ㄡ', u'欧'}, {u'ㄢ', u'安'}, {u'ㄣ', u'恩'}, {u'ㄤ', u'卬'},
    {u'ㄥ', u'鞥'}, {u'ㄦ', u'而'}, {u'ㄧ', u'一'}, {u'ㄨ', u'圬'}, {u'ㄩ', u'扜'}, {0, u'\u9FCC'},
});

/// 系統的注音排序用了少見讀音的常用字：第一個字元是注音首字，後面是讀這個音的字。
constexpr std::array kCommonReadings = std::to_array<QStringView>({
    u"ㄆ杷琶僻炮刨瀑旁徬屏",
    u"ㄇ祕秘",
    u"ㄈ佛拂費份番繁妃肺彷逢否副馮",
    u"ㄊ提條凸馱",
    u"ㄋ鳥",
    u"ㄌ姥",
    u"ㄎ亢扛礦",
    u"ㄏ亨嘿合虹滑鵠壞會混渾紅哈",
    u"ㄐ角價咎攪句韁家賈矜",
    u"ㄑ區豈傾噙其奇期棋齊騎喬淺錢強青請且圈",
    u"ㄒ需蝦嚇行戲許繫俠挾夏偕械校閒溪蹊",
    u"ㄓ湛褶追輾怔枝招",
    u"ㄔ秤澄虫吃車仇臭畜遲查柴嘲唇陳傳純",
    u"ㄕ石適攝屎陝身姍省氏識娠屬沈盛",
    u"ㄖ日嶸",
    u"ㄗ足擇責粽",
    u"ㄘ冊囪參次側漕撮醋從",
    u"ㄙ撕鰓宿孫色頌",
    u"ㄞ隘癌",
    u"ㄡ毆嘔",
    u"ㄤ骯",
    u"ㄦ兒",
    u"ㄧ杳業軋舀揖咬呀頁羊樣柚葉啞夭陰",
    u"ㄨ無渦斡午皖我尾",
    u"ㄩ于余俞御暈於",
});

/// 大千式鍵盤：每兩個字元一組，前面是鍵、後面是注音。
constexpr QStringView kKeys = u"1ㄅQㄆAㄇZㄈ2ㄉWㄊSㄋXㄌEㄍDㄎCㄏRㄐFㄑVㄒ5ㄓTㄔGㄕBㄖYㄗHㄘNㄙUㄧJ"
                              u"ㄨMㄩ8ㄚIㄛKㄜ,ㄝ9ㄞOㄟLㄠ.ㄡ0ㄢPㄣ;ㄤ/ㄥ-ㄦ";

bool isHan(char16_t c) {
    return (c >= 0x3400 && c <= 0x4DBF) || (c >= 0x4E00 && c <= 0x9FFF) ||
           (c >= 0xF900 && c <= 0xFAFF);
}

/// a 在注音排序裡是不是排在 b 前面；系統不支援這個排序時 ok 變 false。
bool sortsBefore(char16_t a, char16_t b, bool& ok) {
    const wchar_t left = a;
    const wchar_t right = b;
    const int order = CompareStringEx(L"zh-TW_pronun", 0, &left, 1, &right, 1, nullptr, nullptr, 0);
    ok = ok && order != 0;
    return order == CSTR_LESS_THAN;
}

char16_t fromSortOrder(char16_t c) {
    char16_t initial = 0;
    bool ok = true;
    for (const Boundary& boundary : kBoundaries) {
        if (sortsBefore(c, boundary.first, ok)) {
            break;
        }
        initial = boundary.initial;
    }
    return ok ? initial : u'\0';
}

char16_t toTraditional(char16_t c) {
    const wchar_t in = c;
    wchar_t out = 0;
    const int written =
        LCMapStringEx(L"zh-TW", LCMAP_TRADITIONAL_CHINESE, &in, 1, &out, 1, nullptr, nullptr, 0);
    return written == 1 ? static_cast<char16_t>(out) : c;
}

char16_t lookUp(char16_t c) {
    const char16_t traditional = toTraditional(c);
    for (const QStringView entry : kCommonReadings) {
        if (entry.sliced(1).contains(QChar(traditional))) {
            return entry.front().unicode();
        }
    }
    const char16_t initial = fromSortOrder(traditional);
    return initial != 0 || traditional == c ? initial : fromSortOrder(c);
}

} // namespace

QChar zhuyinInitial(QChar character) {
    const char16_t c = character.unicode();
    if (!isHan(c)) {
        return {};
    }
    // 跳轉一次要看幾千個首字，重複的很多
    thread_local QHash<char16_t, char16_t> cache;
    const auto found = cache.constFind(c);
    if (found != cache.cend()) {
        return QChar(*found);
    }
    const char16_t initial = lookUp(c);
    cache.insert(c, initial);
    return QChar(initial);
}

QChar zhuyinForKey(char16_t key) {
    for (qsizetype i = 0; i + 1 < kKeys.size(); i += 2) {
        if (kKeys[i].unicode() == key) {
            return kKeys[i + 1];
        }
    }
    return {};
}

} // namespace auralis::mod::lib
