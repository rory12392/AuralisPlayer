// 外掛 DLL 的 C 進入點（外掛的二進位介面，不含 Qt）：ABI 2 的契約在外掛 SDK 的共用標頭，
// 這裡只定主程式接受的版本與 ABI 1 的進入點名稱（用來分辨並拒載舊外掛）。
#pragma once

#include <auralis_plugin/common.h>

/// 外掛 ABI 版本：等於 SDK 的 AURALIS_SDK_ABI_VERSION。
/// 不符的外掛不使用（狀態「版本不符」），plugin.json 的 abi 也要等於它。
#define AURALIS_PLUGIN_ABI_VERSION AURALIS_SDK_ABI_VERSION

/// ABI 1 外掛匯出的進入點名稱。主程式只用它認出舊外掛並拒載，從不呼叫它。
#define AURALIS_PLUGIN_ENTRY_V1_NAME "auralis_plugin_entry"
