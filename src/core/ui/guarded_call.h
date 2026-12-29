#pragma once

#include <QString>

#include <functional>

namespace auralis::core {

/// 呼叫模組給的函式：丟出例外時寫日誌（what 說明是哪一個）並回傳 false。
bool guardedCall(const QString& what, const std::function<void()>& call);

} // namespace auralis::core
