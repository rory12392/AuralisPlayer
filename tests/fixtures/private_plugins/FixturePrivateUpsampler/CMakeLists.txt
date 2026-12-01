# 測試用的假研究用外掛（T-131）：-DAURALIS_PRIVATE_PLUGINS_DIR=tests/fixtures/private_plugins 時建置，
# 驗證研究用外掛的建置掛點（建得出來、被主程式載入、和官方升頻外掛同時載入）。研究用外掛照這個寫法：
# 一個 SHARED 目標，最後呼叫 auralis_private_plugin(<目標>)。
add_library(fixture_private_upsampler SHARED fixture_private_upsampler.cpp)
auralis_private_plugin(fixture_private_upsampler)
