#pragma once

#include <QChar>

namespace auralis::mod::lib {

/// 中文字的注音首字（「夜」→「ㄧ」），封面牆按注音鍵跳轉用（AC-37-6）。
/// 讀音來自 Windows 的注音排序（zh-TW_pronun）：和每個首字的第一個字比先後；簡體字先轉成繁體。
/// 多音字以系統排序的讀音為準，只有少數常用字的系統讀音很少人用（例：「陳」排在ㄓ），另外列表更正。
/// 不是中文字、系統沒有讀音或排序不能用時回傳空的 QChar。結果快取。任何執行緒。
QChar zhuyinInitial(QChar character);

/// 標準（大千式）注音鍵盤上這個鍵的注音符號，key 是沒有按 Shift 的鍵的 ASCII 字元（字母用大寫）；
/// 沒有對應、或對應的是聲調時回傳空的 QChar。任何執行緒。
QChar zhuyinForKey(char16_t key);

} // namespace auralis::mod::lib
