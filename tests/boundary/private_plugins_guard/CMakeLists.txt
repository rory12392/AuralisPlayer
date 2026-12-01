# 研究用外掛建置守門的自我測試（tests/CMakeLists.txt 的 boundary.private_plugins_guard_*，T-131，AC-22-2）：
# 不需要編譯器（LANGUAGES NONE），只跑設定，確認：
# - 發佈設定（AURALIS_DEV_BUILD=OFF，或 windows-release preset 的 AURALIS_RELEASE_CONFIG=ON）帶
#   AURALIS_PRIVATE_PLUGINS_DIR 時設定失敗；開發設定帶它、或發佈設定不帶它時通過
# - plugin.json 的 id 和官方外掛重複、類型不是 dsp、ABI 不是 2 時設定失敗
# FIXTURE_CASE：release、preset、dev、release_without、duplicate_id、wrong_type、wrong_abi、valid
cmake_minimum_required(VERSION 3.28)
project(auralis_private_plugins_guard_fixture LANGUAGES NONE)

include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/AuralisPrivatePlugins.cmake)

auralis_check_private_plugins_allowed()

# plugin.json 的檢查：每個情況寫一份假的說明檔，資料夾名稱固定 FixtureGuard
set(_id FixtureGuard)
set(_type dsp)
set(_abi 2)
if(FIXTURE_CASE STREQUAL "duplicate_id")
    set(_id AuralisUpsampler)
elseif(FIXTURE_CASE STREQUAL "wrong_type")
    set(_type output)
elseif(FIXTURE_CASE STREQUAL "wrong_abi")
    set(_abi 1)
endif()
if(FIXTURE_CASE MATCHES "^(duplicate_id|wrong_type|wrong_abi|valid)$")
    set(_folder FixtureGuard)
    if(FIXTURE_CASE STREQUAL "duplicate_id")
        set(_folder AuralisUpsampler)
    endif()
    set(_json "${CMAKE_CURRENT_BINARY_DIR}/plugin.json")
    file(WRITE "${_json}" "{ \"id\": \"${_id}\", \"name\": \"守門測試\", \"type\": \"${_type}\",
  \"version\": \"0.1.0\", \"appVersion\": { \"min\": \"0.1.0\", \"max\": \"0.1.0\" }, \"abi\": ${_abi},
  \"dll\": \"${_id}.dll\", \"license\": \"GPL-3.0-only\", \"url\": \"https://example.invalid\" }")
    auralis_validate_private_plugin_json("${_json}" ${_folder})
endif()

message(STATUS "私人外掛守門通過")
