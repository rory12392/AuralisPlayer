#pragma once

#include "audio/playback_engine_status.h"

#include <auralis/playback_snapshot.h>

namespace auralis::core {

/// 依引擎的狀態填快照的訊號路徑（六段）、作用中的處理器、位元完美與原因；其他欄位不動。
/// 只讀 status，不碰引擎。
void fillSignalPath(PlaybackSnapshot& snapshot, const PlaybackEngineStatus& status);

} // namespace auralis::core
