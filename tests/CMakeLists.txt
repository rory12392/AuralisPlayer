find_package(Catch2 3 CONFIG REQUIRED)
include(Catch)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(Qt6 REQUIRED COMPONENTS Test QuickTest)
# 測試共用的標頭（test_qt_app.h）；這個資料夾與底下的模組測試都看得到
include_directories(${CMAKE_CURRENT_SOURCE_DIR})

# 測試只寫 .localdata\tmp\ 底下，不碰使用者的真實資料
set(AURALIS_TEST_TMP "${PROJECT_SOURCE_DIR}/.localdata/tmp/ctest")
file(MAKE_DIRECTORY "${AURALIS_TEST_TMP}")
set(AURALIS_QT_BIN "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_BINS}")
set(AURALIS_TEST_ENV
    "PATH=path_list_prepend:${AURALIS_QT_BIN}"
    "AURALIS_TEST_TMP=set:${AURALIS_TEST_TMP}"
    "QT_QPA_PLATFORM=set:offscreen"
    "PYTHONUTF8=set:1"
)

# ctest 行程內先把 PATH 裡含非 ASCII 字元的項目移掉：Catch2 的測試探索（DL_PATHS）在 ctest 行程內
# 用 cmake_path(CONVERT) 處理 PATH，CMake 3.29 遇到這種項目會崩潰（0xC0000409）。
# 要排在所有 catch_discover_tests 之前，ctest 才會先執行它
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ctest_path_filter.cmake" @ONLY CONTENT [==[
# 由 tests/CMakeLists.txt 產生：移掉 PATH 裡含非 ASCII 字元的項目（只影響這次 ctest 與它啟動的測試）
set(_auralis_entries "$ENV{PATH}")
set(_auralis_kept "")
foreach(_auralis_entry IN LISTS _auralis_entries)
    string(REGEX REPLACE "[ -~]" "" _auralis_other "${_auralis_entry}")
    if(_auralis_other STREQUAL "")
        list(APPEND _auralis_kept "${_auralis_entry}")
    endif()
endforeach()
set(ENV{PATH} "${_auralis_kept}")
]==])
set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${CMAKE_CURRENT_BINARY_DIR}/ctest_path_filter.cmake")

# ---- 核心單元測試（標籤 core）----
add_executable(auralis_core_tests
    core/test_data_dir.cpp
    core/test_hires_deps.cpp
    core/test_job_runner.cpp
    core/test_job_runner_deferring.cpp
    core/test_module_settings.cpp
    # 輸出監看的讀者按模組收回（M-10 審查修正）
    core/test_module_monitor.cpp
    # 收模組之前播放先停下來（US-32，T-260）
    core/test_module_stop_playback.cpp
    core/test_output_settings.cpp
    core/test_result.cpp
    core/test_ui_scale.cpp
    core/test_ui_services.cpp
    # 上排分頁、指令登記、搜尋提供者（US-37，T-212）
    core/test_ui_commands.cpp
    core/test_ui_search.cpp
    core/test_ui_top_tabs.cpp
    core/audio/engine_helpers.h
    core/audio/fake_wasapi.cpp
    core/audio/fake_wasapi.h
    core/audio/signal_writer.cpp
    core/audio/signal_writer.h
    core/audio/test_bitperfect.cpp
    core/audio/test_dsd_silence.cpp
    core/audio/test_dsd_drain.cpp
    core/audio/test_engine_seek.cpp
    # 音源從記憶體開啟（US-32，T-255）
    core/audio/memory_source_helpers.h
    core/audio/test_ffmpeg_memory.cpp
    core/audio/test_ffmpeg_open_errors.cpp
    core/audio/test_ffmpeg_probe_fallback.cpp
    core/audio/test_ffmpeg_protocol.cpp
    core/audio/test_ffmpeg_source.cpp
    core/audio/test_gapless.cpp
    core/audio/test_gapless_lossy.cpp
    # 長延遲的轉換器（0.1–2 秒，超過 0.5 秒的預填緩衝，T-149）
    core/audio/fake_delay_converter.h
    core/audio/test_long_latency.cpp
    core/audio/test_long_latency_seek.cpp
    # 輸出監看（US-23，T-161）
    core/audio/monitor_helpers.h
    core/audio/test_output_monitor.cpp
    core/audio/test_output_monitor_position.cpp
    # 讀寫同步：跳轉換世代的順序、寫入端的覆寫公告（M-10 審查修正）
    core/audio/monitor_probe.h
    core/audio/test_output_monitor_sync.cpp
    core/audio/test_output_registry.cpp
    core/audio/test_processor_chain.cpp
    core/audio/test_processor_order.cpp
    core/audio/test_processor_redo.cpp
    core/audio/fake_rate_converter.h
    core/audio/test_rate_converter.cpp
    core/audio/test_rate_converter_dsd.cpp
    # 開了裝置才知道能力的後端（ASIO）：開啟後以升頻格式重開一次（T-143）
    core/audio/test_rate_converter_caps.cpp
    # M-08 審查修正：換格式空窗、接續、轉換器錯誤、跳轉時的處理器歷史
    core/audio/test_rate_converter_errors.cpp
    core/audio/test_rate_converter_switch.cpp
    # DSD 重新調變（T-223）
    core/audio/remodulate_fixture.h
    core/audio/test_remodulate.cpp
    core/audio/test_remodulate_switch.cpp
    core/audio/test_remodulate_fallback.cpp
    core/playback/test_remodulate_service.cpp
    core/audio/test_seek_processors.cpp
    core/audio/test_realtime_rules.cpp
    core/audio/test_ring_buffer.cpp
    core/audio/test_seek_accuracy.cpp
    core/audio/test_soak.cpp
    core/audio/test_source_registry.cpp
    core/audio/test_volume.cpp
    core/audio/test_volume_live.cpp
    core/audio/volume_probe.h
    core/audio/test_wasapi_backend.cpp
    # 緩衝大小可調與狀態跟著聽到的曲目換（US-32，T-221）
    core/audio/test_decode_ahead.cpp
    core/audio/test_heard_processors.cpp
    core/audio/test_heard_status.cpp
    core/audio/test_large_period.cpp
    core/audio/test_refill_abort.cpp
    # 下一首由準備執行緒先開好，硬碟停頓時不斷音（US-32，T-229）
    core/audio/stall_source.h
    core/audio/test_next_track_late.cpp
    core/audio/test_next_track_prepare.cpp
    core/audio/test_next_track_stall.cpp
    core/audio/test_wasapi_buffer.cpp
    core/covers/test_cover_image.cpp
    core/covers/test_cover_response.cpp
    core/covers/test_cover_service.cpp
    core/covers/test_cover_throttle.cpp
    core/library/cue_fixtures.cpp
    core/library/cue_fixtures.h
    core/library/library_fixtures.cpp
    core/library/library_fixtures.h
    core/library/test_content_path.cpp
    core/library/test_cue_library.cpp
    core/library/test_cue_open_source.cpp
    core/library/test_cue_playback.cpp
    core/library/test_cue_sheet.cpp
    core/library/test_drag_query.cpp
    core/library/test_embedded_sylt.cpp
    core/library/test_library_input_hardening.cpp
    core/library/test_library_scan.cpp
    core/library/test_library_service.cpp
    core/library/test_library_watcher.cpp
    core/library/test_meta_backfill.cpp
    core/library/migration_test_helpers.h
    core/library/test_migrations.cpp
    core/library/test_migrations_upgrade.cpp
    core/library/test_module_database_dsp.cpp
    core/library/test_open_paths.cpp
    core/library/test_scan_deferring.cpp
    core/library/test_scan_links.cpp
    core/library/test_tag_reader.cpp
    core/library/test_text_decoder.cpp
    # 日誌由自己的執行緒寫檔（US-32，T-259）
    core/logging/gated_sink.h
    core/logging/test_log_writer.cpp
    core/logging/test_logger.cpp
    core/playback/test_buffering.cpp
    core/playback/test_buffering_edges.cpp
    core/playback/test_dsd_output_path.cpp
    core/playback/test_dsd_pcm_volume.cpp
    # 引擎可能在用外掛的訊號（T-216）
    core/playback/gated_factory.h
    core/playback/watched_output.h
    # 記憶體播放（T-222）
    core/playback/memory_fixture.h
    core/playback/test_content_cache.cpp
    core/playback/test_content_cache_key.cpp
    core/playback/test_memory_fallback.cpp
    core/playback/test_memory_files.cpp
    core/playback/test_memory_handover.cpp
    core/playback/test_memory_playback.cpp
    core/playback/test_memory_stall.cpp
    core/playback/test_dsd_to_pcm_line.cpp
    core/playback/test_engine_in_use.cpp
    core/playback/next_track_fixture.h
    core/playback/test_next_track_service.cpp
    core/playback/test_queue_withdraw.cpp
    core/playback/test_skip_notice.cpp
    core/playback/test_output_status.cpp
    core/playback/test_play_history.cpp
    core/playback/test_play_history_listened.cpp
    core/playback/test_play_start.cpp
    core/playback/test_playback_cue.cpp
    core/playback/test_playback_queue.cpp
    core/playback/test_playback_service.cpp
    # 引擎狀態快照（T-211）：訊號路徑、緩衝水位與這次播放的累計
    core/playback/snapshot_fixture.h
    core/playback/test_playback_snapshot_path.cpp
    core/playback/test_playback_snapshot_level.cpp
    core/playback/test_playback_snapshot_session.cpp
    core/playback/test_processor_redo_service.cpp
    core/playback/test_rate_converter_service.cpp
    core/playback/test_restart_fade.cpp
    # 重開前的淡出在背景執行緒做（T-250）
    core/playback/restart_fixture.h
    core/playback/test_restart_async.cpp
    core/playback/test_restart_interrupt.cpp
    core/playback/test_status_while_opening.cpp
    core/playback/test_stop_release.cpp
    core/playback/test_underrun_log.cpp
    core/playback/test_volume_service.cpp
    # 外掛管理（T-103）：用下面建的假外掛 DLL
    core/plugins/plugin_fixtures.h
    core/plugins/test_plugin_builtin.cpp
    core/plugins/test_plugin_loading.cpp
    core/plugins/test_plugin_manage.cpp
    # 第三方外掛的信任層（T-176）
    core/plugins/test_plugin_trust.cpp
    core/plugins/test_plugin_trust_manage.cpp
    # 第三方外掛的當掉偵測與 PluginRegistry::status（T-177）
    core/plugins/test_plugin_crash.cpp
    # 登出、一次性模式、檔名大小寫、標誌圖（T-204）
    core/plugins/test_plugin_startup.cpp
    # 移除外掛不跟進連結、官方 id 不分大小寫（T-188）
    core/plugins/test_plugin_remove_links.cpp
    # 確認與匯入加固：確認後被改、. 開頭的檔案、大小上限、匯入不跟進連結（T-207）
    core/plugins/test_plugin_confirm.cpp
    core/plugins/test_plugin_import_links.cpp
    # 大小上限的邊界、載入 DLL 的上限、刪當掉標記失敗要再試（T-213）
    core/plugins/test_plugin_limits.cpp
    core/plugins/test_plugin_marker_retry.cpp
    # 外掛 SDK（ABI 2 的 C 契約）的結構版面（T-127）
    core/plugins/test_plugin_sdk.cpp
    # 播放時的系統層設定（AC-32-4，T-219）
    core/settings/test_low_interference_settings.cpp
    core/playback/test_playback_activity.cpp
    core/platform/fake_power_api.h
    core/platform/test_playback_system_guard.cpp
    ui/fake_playback_service.h
    # 波形輪廓（US-37，T-235）
    core/waveform/waveform_fixtures.cpp
    core/waveform/waveform_fixtures.h
    core/waveform/test_waveform_analyzer.cpp
    core/waveform/test_waveform_cache.cpp
    core/waveform/test_waveform_measure.cpp
    core/waveform/test_waveform_service.cpp
    # DSD 的音源在進階輸出模組：只編讀檔的部分，用真的 DSF／DFF 測輪廓
    ${PROJECT_SOURCE_DIR}/src/modules/hires_output/dff_parser.cpp
    ${PROJECT_SOURCE_DIR}/src/modules/hires_output/dsd_file.cpp
    ${PROJECT_SOURCE_DIR}/src/modules/hires_output/dsd_source.cpp
    ${PROJECT_SOURCE_DIR}/src/modules/hires_output/dsf_parser.cpp
    app/test_self_check_low_interference.cpp
    ${PROJECT_SOURCE_DIR}/src/app/self_check.cpp
    # 主程式的長時間播放欠載檢查（--soak）：判定與 JSON 在核心測試裡直接測
    ${PROJECT_SOURCE_DIR}/src/app/soak.cpp
    # 命令列的檢查、資料庫開不起來時訊息框的內文與哪些模式要顯示（T-208）
    app/test_command_line.cpp
    app/test_startup_error.cpp
    # 流暢度量測的計算（AC-37-8，T-241）
    app/test_smoothness_stats.cpp
    ${PROJECT_SOURCE_DIR}/src/app/smoothness_stats.cpp
    ${PROJECT_SOURCE_DIR}/src/app/command_line.cpp
    ${PROJECT_SOURCE_DIR}/src/app/startup_error.cpp
    utf8.manifest
)
target_link_libraries(auralis_core_tests PRIVATE auralis_core Catch2::Catch2WithMain Qt6::Test)
target_include_directories(auralis_core_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/app
    ${PROJECT_SOURCE_DIR}/src/modules/hires_output)
# 封面測試在測試時產生圖檔（QImage），並直接呼叫 image://cover 影像提供者
target_link_libraries(auralis_core_tests PRIVATE Qt6::Gui Qt6::Quick)
target_include_directories(auralis_core_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/core/library)
# 測試音樂庫的標籤用 TagLib 寫進測試時產生的檔案
find_package(TagLib CONFIG REQUIRED)
target_link_libraries(auralis_core_tests PRIVATE TagLib::tag)
target_compile_definitions(auralis_core_tests PRIVATE AURALIS_TEST_TMP="${AURALIS_TEST_TMP}"
    AURALIS_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
# 測試時用 FFmpeg 的編碼器產生測試訊號
find_package(FFMPEG REQUIRED)
target_include_directories(auralis_core_tests PRIVATE ${FFMPEG_INCLUDE_DIRS})
target_link_directories(auralis_core_tests PRIVATE ${FFMPEG_LIBRARY_DIRS})
target_link_libraries(auralis_core_tests PRIVATE ${FFMPEG_LIBRARIES})
# 進階輸出的建置依賴只做連結與編譯的確認；ASIO SDK 只在 AURALIS_WITH_ASIO=ON 時有
target_link_libraries(auralis_core_tests PRIVATE auralis::ebur128)
if(TARGET auralis::asiosdk)
    target_link_libraries(auralis_core_tests PRIVATE auralis::asiosdk)
endif()
target_link_libraries(auralis_core_tests PRIVATE auralis::plugin_sdk)
# 日誌在 qFatal、exit() 時有沒有寫完：會結束行程，所以由測試另外啟動這一個（T-259）
add_executable(auralis_logger_probe core/logging/logger_probe.cpp utf8.manifest)
target_link_libraries(auralis_logger_probe PRIVATE auralis_core)
add_dependencies(auralis_core_tests auralis_logger_probe)
target_compile_definitions(auralis_core_tests PRIVATE
    AURALIS_LOGGER_PROBE="$<TARGET_FILE:auralis_logger_probe>")
# 假外掛 DLL（T-103；T-136 改 ABI 2）：同一份原始碼建成幾種行為（各模式見 fake_plugin.cpp），
# 只用外掛 SDK 的 C 介面。OUT 的測試也用（外掛轉接層）
set(fake_plugin_dir "${CMAKE_CURRENT_BINARY_DIR}/fake_plugins")
foreach(mode ok throw null error abi abi1 small smallapi fnfail dsp crashinit crashplay
        crashstart holdplay dllsearch)
    add_library(auralis_fake_plugin_${mode} SHARED core/plugins/fake_plugin.cpp)
    target_link_libraries(auralis_fake_plugin_${mode} PRIVATE auralis::plugin_sdk)
    set(fake_abi1 0)
    if(mode STREQUAL "abi1")
        set(fake_abi1 1)
    endif()
    target_compile_definitions(auralis_fake_plugin_${mode} PRIVATE
        FAKE_PLUGIN_MODE="${mode}" FAKE_PLUGIN_ID="fake-${mode}" FAKE_PLUGIN_ABI1=${fake_abi1})
    set_target_properties(auralis_fake_plugin_${mode} PROPERTIES
        OUTPUT_NAME fake_plugin_${mode} RUNTIME_OUTPUT_DIRECTORY "${fake_plugin_dir}")
    add_dependencies(auralis_core_tests auralis_fake_plugin_${mode})
endforeach()
target_compile_definitions(auralis_core_tests PRIVATE AURALIS_FAKE_PLUGINS="${fake_plugin_dir}")
# 外掛 SDK 的標頭要能用純 C 編譯（T-127）：只用 C 寫的外掛填得出能力表，結束碼 0 才算通過
enable_language(C)
add_executable(auralis_sdk_c_check core/plugins/sdk_c_check.c)
target_link_libraries(auralis_sdk_c_check PRIVATE auralis::plugin_sdk)
add_test(NAME core.plugin_sdk_c COMMAND auralis_sdk_c_check)
set_tests_properties(core.plugin_sdk_c PROPERTIES LABELS core)
catch_discover_tests(auralis_core_tests
    DISCOVERY_MODE PRE_TEST
    DL_PATHS "${AURALIS_QT_BIN}"
    PROPERTIES LABELS core
)

# 主程式的自我檢查與資料夾保護（標籤 core）
add_test(NAME app.self_check
    COMMAND AuralisPlayer --self-check --data-dir "${AURALIS_TEST_TMP}/self-check")
add_test(NAME app.self_check_requires_data_dir COMMAND AuralisPlayer --self-check)
set_tests_properties(app.self_check_requires_data_dir PROPERTIES WILL_FAIL TRUE)
# 長時間播放欠載的短版（里程碑完整驗證跑 --soak 60）：欠載、沒換過格式、播放失敗都讓結束碼不是 0
add_test(NAME app.self_check_soak
    COMMAND AuralisPlayer --self-check --data-dir "${AURALIS_TEST_TMP}/self-check-soak" --soak 5)
# 以實際時間的裝置節奏數欠載：不和其他測試同時跑，別的測試佔滿 CPU 時會有假的欠載
set_tests_properties(app.self_check_soak PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
# 同上加 DSD64（--soak-dsd）：經進階輸出模組註冊的包裝器；沒有註冊時 DSD 部分略過、結束碼仍是 0
add_test(NAME app.self_check_soak_dsd
    COMMAND AuralisPlayer --self-check --data-dir "${AURALIS_TEST_TMP}/self-check-soak-dsd"
        --soak 5 --soak-dsd)
set_tests_properties(app.self_check_soak_dsd PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
# 同上但全程開著全螢幕頁（--fullscreen，T-76；全螢幕頁由歌詞模組登記，沒有時結束碼 1）
add_test(NAME app.self_check_soak_fullscreen
    COMMAND AuralisPlayer --self-check --data-dir "${AURALIS_TEST_TMP}/self-check-soak-fullscreen"
        --soak 5 --fullscreen)
set_tests_properties(app.self_check_soak_fullscreen PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
# 自我檢查印出 FFmpeg 的版本與建置設定，發佈前的授權檢查照它判斷（T-98，STACK §10）
add_test(NAME app.self_check_ffmpeg
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/core/check_self_check_ffmpeg.py
            $<TARGET_FILE:AuralisPlayer> "${AURALIS_TEST_TMP}/self-check-ffmpeg")
# 發佈時留存對應原始碼的腳本：乾跑列得出每個 port 的原始碼封存與 Qt 模組，且不寫檔（T-102，STACK §9）
add_test(NAME app.collect_sources_dry_run
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/core/check_collect_sources.py
            ${PROJECT_SOURCE_DIR} ${CMAKE_BINARY_DIR} "${AURALIS_TEST_TMP}/collect-sources")
set_tests_properties(app.collect_sources_dry_run PROPERTIES SKIP_RETURN_CODE 77)
# 自我檢查列出外掛與狀態；外掛壞掉不讓自我檢查失敗（T-103）
add_test(NAME app.self_check_plugins
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/core/check_self_check_plugins.py
            $<TARGET_FILE:AuralisPlayer> "${AURALIS_TEST_TMP}/self-check-plugins")
set(app_tests app.self_check app.self_check_requires_data_dir app.self_check_soak
    app.self_check_soak_dsd app.self_check_soak_fullscreen app.self_check_ffmpeg
    app.collect_sources_dry_run app.self_check_plugins)
# 自我檢查列出播放時的系統層設定，並用真的系統呼叫當場試（AC-32-4，T-219）
add_test(NAME app.self_check_low_interference_AC-32-4
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/app/check_self_check_low_interference.py
            $<TARGET_FILE:AuralisPlayer> "${AURALIS_TEST_TMP}/self-check-low-interference")
list(APPEND app_tests app.self_check_low_interference_AC-32-4)
# 第三方外掛在進入點讓程式結束：下一次啟動自動停用它、程式照常（AC-25-3，T-177）
add_test(NAME app.self_check_plugin_crash
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/core/plugins/check_crash_init.py
            $<TARGET_FILE:AuralisPlayer> "${AURALIS_TEST_TMP}/self-check-plugin-crash"
            $<TARGET_FILE:auralis_fake_plugin_crashinit>)
list(APPEND app_tests app.self_check_plugin_crash)
# 主程式真的載入假外掛播放（T-204，US-25）：播放中當掉、程式開著時的一次性模式、DLL 的搜尋位置
add_test(NAME app.plugin_crash_playing
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/core/plugins/check_crash_playing.py
            $<TARGET_FILE:AuralisPlayer> "${AURALIS_TEST_TMP}/plugin-crash-playing"
            $<TARGET_FILE:auralis_fake_plugin_crashplay>)
# 外掛在後端的 start() 裡就當掉：標記要在啟動外掛之前寫好（T-216）
add_test(NAME app.plugin_crash_start_AC-25-3
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/core/plugins/check_crash_playing.py
            $<TARGET_FILE:AuralisPlayer> "${AURALIS_TEST_TMP}/plugin-crash-start"
            $<TARGET_FILE:auralis_fake_plugin_crashstart>)
add_test(NAME app.plugin_one_shot_observe
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/core/plugins/check_one_shot_observe.py
            $<TARGET_FILE:AuralisPlayer> "${AURALIS_TEST_TMP}/plugin-one-shot"
            $<TARGET_FILE:auralis_fake_plugin_holdplay>)
add_test(NAME app.plugin_dll_search
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/core/plugins/check_dll_search.py
            $<TARGET_FILE:AuralisPlayer> "${AURALIS_TEST_TMP}/plugin-dll-search"
            $<TARGET_FILE:auralis_fake_plugin_dllsearch>)
# 播放中登出（P-132）：對主程式隱藏啟動的視窗送登出訊息，不真的登出
add_test(NAME app.plugin_session_end
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/core/plugins/check_session_end.py
            $<TARGET_FILE:AuralisPlayer> "${AURALIS_TEST_TMP}/plugin-session-end"
            $<TARGET_FILE:auralis_fake_plugin_holdplay>)
# 主程式播放時套用、播完後還原系統層設定（AC-32-4，T-219）：用同一個假外掛的輸出
add_test(NAME app.system_guard_playing_AC-32-4
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/app/check_system_guard_playing.py
            $<TARGET_FILE:AuralisPlayer> "${AURALIS_TEST_TMP}/system-guard-playing"
            $<TARGET_FILE:auralis_fake_plugin_holdplay>)
list(APPEND app_tests app.system_guard_playing_AC-32-4)
# 主程式把記憶體播放的設定與上限交給播放服務（AC-32-1，T-251）：用同一個假外掛的輸出
add_test(NAME app.memory_playback_AC-32-1
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/app/check_memory_playback.py
            $<TARGET_FILE:AuralisPlayer> "${AURALIS_TEST_TMP}/memory-playback"
            $<TARGET_FILE:auralis_fake_plugin_holdplay>)
list(APPEND app_tests app.memory_playback_AC-32-1)
# 日誌寫不出去時，關掉後馬上再開一次可以開，登出不會被拖住（US-32，T-259）
add_test(NAME app.restart_while_logging
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/app/check_restart_while_logging.py
            $<TARGET_FILE:AuralisPlayer> "${AURALIS_TEST_TMP}/restart-while-logging"
            $<TARGET_FILE:auralis_fake_plugin_holdplay>)
# 有秒數上限，不和其他測試同時跑
set_tests_properties(app.restart_while_logging PROPERTIES RUN_SERIAL TRUE)
list(APPEND app_tests app.restart_while_logging)
list(APPEND app_tests app.plugin_crash_playing app.plugin_one_shot_observe app.plugin_dll_search
    app.plugin_session_end app.plugin_crash_start_AC-25-3)
if(AURALIS_DEV_BUILD)
    # 開發版沒有資料夾時要拒絕；LOCALAPPDATA 也指到暫存，保護失效時才不會寫進真實資料夾
    add_test(NAME app.dev_build_refuses_without_data_dir COMMAND AuralisPlayer)
    set_tests_properties(app.dev_build_refuses_without_data_dir PROPERTIES
        PASS_REGULAR_EXPRESSION "AURALIS_DATA_DIR"
        ENVIRONMENT_MODIFICATION "AURALIS_DATA_DIR=unset:;LOCALAPPDATA=set:${AURALIS_TEST_TMP}/fake-localappdata"
        TIMEOUT 20)
    list(APPEND app_tests app.dev_build_refuses_without_data_dir)
    # 離線算圖（AC-26-2，T-147）：只有開發建置有。處理鏈與寫檔、輸出位置限制在核心測試裡直接測，
    # 命令列（--render、--start、--seconds、--overwrite、拒絕的位置）用主程式跑
    target_sources(auralis_core_tests PRIVATE
        app/test_offline_paths.cpp
        app/test_offline_render.cpp
        app/test_offline_latency.cpp
        ${PROJECT_SOURCE_DIR}/src/app/offline_backend.cpp
        ${PROJECT_SOURCE_DIR}/src/app/offline_file.cpp
        ${PROJECT_SOURCE_DIR}/src/app/offline_paths.cpp
        ${PROJECT_SOURCE_DIR}/src/app/offline_render.cpp)
    # 命令列的 --render 只在開發建置認得（command_line.h）
    target_compile_definitions(auralis_core_tests PRIVATE AURALIS_DEV_BUILD)
    add_test(NAME app.offline_render
        COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/app/check_offline_render.py
                $<TARGET_FILE:AuralisPlayer> "${AURALIS_TEST_TMP}/offline-render")
    list(APPEND app_tests app.offline_render)
    # 播放負載量測（AC-32-7，T-225）：假的即時輸出外掛、測試檔產生程式，用主程式跑短的一輪
    add_library(auralis_realtime_fake_plugin SHARED app/realtime_fake_plugin.cpp)
    target_link_libraries(auralis_realtime_fake_plugin PRIVATE auralis::plugin_sdk avrt)
    set_target_properties(auralis_realtime_fake_plugin PROPERTIES
        OUTPUT_NAME realtime_fake_plugin RUNTIME_OUTPUT_DIRECTORY "${fake_plugin_dir}")
    add_executable(auralis_playback_bench_signals app/playback_bench_signals.cpp
        core/audio/signal_writer.cpp ${PROJECT_SOURCE_DIR}/src/app/offline_file.cpp utf8.manifest)
    target_link_libraries(auralis_playback_bench_signals PRIVATE auralis_core ${FFMPEG_LIBRARIES})
    target_include_directories(auralis_playback_bench_signals PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
        ${PROJECT_SOURCE_DIR}/src/app ${FFMPEG_INCLUDE_DIRS})
    target_link_directories(auralis_playback_bench_signals PRIVATE ${FFMPEG_LIBRARY_DIRS})
    add_dependencies(auralis_core_tests auralis_realtime_fake_plugin auralis_playback_bench_signals)
    add_test(NAME app.playback_bench_AC-32-7
        COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/app/check_playback_bench.py
                $<TARGET_FILE:AuralisPlayer> "${AURALIS_TEST_TMP}/playback-bench"
                $<TARGET_FILE:auralis_realtime_fake_plugin>)
    # 以實際時間的裝置節奏數欠載，而且自己有負載：不和其他測試同時跑
    set_tests_properties(app.playback_bench_AC-32-7 PROPERTIES TIMEOUT 600 RUN_SERIAL TRUE)
    list(APPEND app_tests app.playback_bench_AC-32-7)
endif()
# 播放負載量測的工具（AC-32-7，T-225）：負載腳本怎麼結束都清乾淨、每一種不通過的判定、只在開發建置
add_test(NAME app.playback_load_AC-32-7
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_playback_load.py
            "${AURALIS_TEST_TMP}/playback-load")
set_tests_properties(app.playback_load_AC-32-7 PROPERTIES TIMEOUT 300 RUN_SERIAL TRUE)
add_test(NAME app.playback_bench_report_AC-32-7
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_playback_bench_report.py)
add_test(NAME app.playback_bench_dev_only_AC-32-7
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/app/check_playback_bench_dev_only.py
            $<TARGET_FILE:AuralisPlayer> "${AURALIS_DEV_BUILD}")
list(APPEND app_tests app.playback_load_AC-32-7 app.playback_bench_report_AC-32-7
    app.playback_bench_dev_only_AC-32-7)
if(AURALIS_DEV_UI)
    target_compile_definitions(auralis_core_tests PRIVATE AURALIS_DEV_UI)
    # 播放中、一直換曲時結束主程式不當掉（US-32，T-260）：用截圖模式的示範佇列，只有開發建置有
    add_test(NAME app.exit_while_playing
        COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/app/check_exit_while_playing.py
                $<TARGET_FILE:AuralisPlayer> "${AURALIS_TEST_TMP}/exit-while-playing")
    set_tests_properties(app.exit_while_playing PROPERTIES TIMEOUT 180)
    list(APPEND app_tests app.exit_while_playing)
endif()
# 資料庫版本太新時，一次性模式照舊直接結束、不跳訊息框（跳了會卡到逾時；T-208）
add_test(NAME app.database_too_new_one_shot
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/app/check_database_too_new.py
            $<TARGET_FILE:AuralisPlayer> "${AURALIS_TEST_TMP}/database-too-new")
set_tests_properties(app.database_too_new_one_shot PROPERTIES TIMEOUT 120)
list(APPEND app_tests app.database_too_new_one_shot)
set_property(TEST ${app_tests} APPEND PROPERTY LABELS core)
set_property(TEST ${app_tests} APPEND PROPERTY ENVIRONMENT_MODIFICATION "${AURALIS_TEST_ENV}")

# ---- 效能量測（標籤 perf；STACK §6：ctest --preset windows-release -L perf）----
add_executable(auralis_perf_tests
    perf/test_scan_perf.cpp
    perf/test_upgrade_perf.cpp
    perf/test_perf_affinity.cpp
    # 開始跑測試時綁到效能核心（Catch2 listener，T-199）
    support/perf_affinity.cpp
    core/audio/signal_writer.cpp
    core/library/library_fixtures.cpp
    utf8.manifest
)
target_link_libraries(auralis_perf_tests PRIVATE auralis_core Catch2::Catch2WithMain TagLib::tag)
target_include_directories(auralis_perf_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/core/library
    ${CMAKE_CURRENT_SOURCE_DIR}/support ${FFMPEG_INCLUDE_DIRS})
target_link_directories(auralis_perf_tests PRIVATE ${FFMPEG_LIBRARY_DIRS})
target_link_libraries(auralis_perf_tests PRIVATE ${FFMPEG_LIBRARIES})
target_compile_definitions(auralis_perf_tests PRIVATE AURALIS_TEST_TMP="${AURALIS_TEST_TMP}")
catch_discover_tests(auralis_perf_tests
    DISCOVERY_MODE PRE_TEST
    DL_PATHS "${AURALIS_QT_BIN}"
    # 量時間的測試不和其他測試同時跑
    PROPERTIES LABELS perf TIMEOUT 3600 RUN_SERIAL TRUE
)

# ---- 介面測試（標籤 ui）：主題與主視窗狀態、共用元件的鍵盤與焦點、截圖與開頁 ----
add_executable(auralis_ui_tests
    ui/catch_gui_main.cpp
    ui/fake_outputs.h
    ui/fake_playback_service.h
    # 指令面板的模型與核心的指令（T-240）
    ui/palette_probe.h
    ui/test_core_commands.cpp
    ui/test_palette_controller.cpp
    ui/test_dialogs.cpp
    ui/test_icon_library.cpp
    ui/test_library_controller.cpp
    ui/test_low_interference.cpp
    # 設定、暫緩的時機與狀態文字（T-224）：系統呼叫用核心測試的假 API，10 秒用假時鐘
    core/platform/fake_power_api.h
    ui/fake_timers.h
    ui/test_low_interference_settings.cpp
    # 記憶體播放的設定與狀態文字（T-251）
    core/audio/signal_writer.cpp
    ui/test_memory_playback_settings.cpp
    ui/test_now_playing.cpp
    ui/test_open_files.cpp
    ui/test_output_controller.cpp
    ui/test_queue_drag_query.cpp
    ui/test_queue_model.cpp
    ui/test_signal_opening.cpp
    ui/test_signal_status.cpp
    ui/test_single_instance.cpp
    ui/test_theme_controller.cpp
    # 主程式的單一執行個體（AC-11-5）不在函式庫裡，原始檔直接編進來測
    ${PROJECT_SOURCE_DIR}/src/app/single_instance.cpp
    utf8.manifest
)
# 外部檔案拖放的測試（test_open_files）載入 Auralis.Ui 的 QML，所以連結 QML 外掛
target_link_libraries(auralis_ui_tests PRIVATE auralis_ui auralis_uiplugin Catch2::Catch2 Qt6::Test)
target_compile_definitions(auralis_ui_tests PRIVATE AURALIS_TEST_TMP="${AURALIS_TEST_TMP}"
    AURALIS_ICON_DIR="${PROJECT_SOURCE_DIR}/src/ui/icons")
target_include_directories(auralis_ui_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/ui
    ${PROJECT_SOURCE_DIR}/src/app)
catch_discover_tests(auralis_ui_tests
    DISCOVERY_MODE PRE_TEST
    DL_PATHS "${AURALIS_QT_BIN}"
    # 系統深淺色的訊號要用真的 Windows 平台外掛（offscreen 不會回報），測試本身不開視窗
    PROPERTIES LABELS ui ENVIRONMENT "QT_QPA_PLATFORM=windows"
)

add_executable(auralis_quick_tests ui/quick_test_main.cpp ui/fake_outputs.h
    ui/fake_playback_service.h ui/frame_probe.h ui/fake_plugins.h ui/ui_scale_probe.h
    ui/jobs_probe.h ui/window_mode_probe.h ui/signal_probe.h ui/outputs_probe.h
    ui/palette_probe.h)
target_link_libraries(auralis_quick_tests PRIVATE auralis_ui auralis_uiplugin Qt6::QuickTest)
target_compile_definitions(auralis_quick_tests PRIVATE
    AURALIS_TEST_TMP="${AURALIS_TEST_TMP}"
    QUICK_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/ui/qml")
# 低干擾播放的探針（T-224）
target_sources(auralis_quick_tests PRIVATE ui/low_interference_probe.h
    core/platform/fake_power_api.h)
# Qt Quick Test 是視窗程式，ctest 收不到它的標準輸出，失敗時原本什麼訊息都沒有：
# 結果用 -o 寫到測試暫存的檔案，失敗（含逾時）時由這支腳本印出來，看得到是哪個函式
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/run_quick_tests.cmake" @ONLY CONTENT [==[
# 由 tests/CMakeLists.txt 產生：cmake -DEXE=<auralis_quick_tests> -DINPUT=<tst_*.qml> -DOUT=<輸出檔>
#   -DNAME=<ctest 名稱> -DTIMEOUT=<秒> -P run_quick_tests.cmake
get_filename_component(_auralis_out_dir "${OUT}" DIRECTORY)
file(MAKE_DIRECTORY "${_auralis_out_dir}")
file(REMOVE "${OUT}")
# 逾時比 ctest 的 TIMEOUT 短：卡住時由這裡結束它，才來得及把已經寫出的部分印出來
execute_process(COMMAND "${EXE}" -input "${INPUT}" -o "${OUT},txt"
    RESULT_VARIABLE _auralis_rc TIMEOUT ${TIMEOUT})
if(NOT _auralis_rc STREQUAL "0")
    if(EXISTS "${OUT}")
        file(READ "${OUT}" _auralis_text)
        message("${_auralis_text}")
    endif()
    message(FATAL_ERROR "${NAME} 失敗（${_auralis_rc}）；完整輸出在 ${OUT}")
endif()
]==])
# 每個 tst_*.qml 一個 ctest（ui.quick_<檔名>）：可平行、各自逾時、各自的輸出檔與設定資料夾。
# 全部放一個行程時總時間隨測試增加，和其他測試同時跑會撞到固定的逾時（P-59）。
# 進出全螢幕那個檔要真的視窗，由下面的 window.fullscreen_transition 跑
file(GLOB quick_test_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/ui/qml/tst_*.qml")
list(FILTER quick_test_files EXCLUDE REGEX "/tst_fullscreen_transition\\.qml$")
set(quick_tests)
foreach(quick_file IN LISTS quick_test_files)
    get_filename_component(quick_name "${quick_file}" NAME_WE)
    string(REGEX REPLACE "^tst_" "" quick_name "${quick_name}")
    add_test(NAME ui.quick_${quick_name}
        COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:auralis_quick_tests> -DINPUT=${quick_file}
                -DOUT=${AURALIS_TEST_TMP}/quick-tests/${quick_name}.txt -DNAME=ui.quick_${quick_name}
                -DTIMEOUT=60 -P "${CMAKE_CURRENT_BINARY_DIR}/run_quick_tests.cmake")
    set_tests_properties(ui.quick_${quick_name} PROPERTIES TIMEOUT 90
        ENVIRONMENT "AURALIS_QUICK_STATE_DIR=${AURALIS_TEST_TMP}/quick-tests/${quick_name}")
    list(APPEND quick_tests ui.quick_${quick_name})
endforeach()
# 以實際時間為門檻的 QML 測試不和其他測試同時跑：骨架 150 ms 才顯示（display）、背景工作約 300 ms
# 才出現（jobs）、4 萬首拖曳 1 秒內（lists）；負載下事件迴圈延遲會讓它們偶發失敗（P-39）
set_tests_properties(ui.quick_display ui.quick_jobs ui.quick_lists PROPERTIES RUN_SERIAL TRUE)
# 進出全螢幕不畫出跑版的一格（P-LYR-11）：要真的 windows 平台視窗，會在螢幕上開最上層的視窗並進出
# 全螢幕約一兩秒，所以不放進 -L ui（使用者常在前景用電腦），標籤 window，任務檢查與里程碑驗證另外跑
# 視窗程式的輸出 ctest 收不到：結果寫進檔案、一律印出來（逐格紀錄與略過的原因才看得到；cmake 的
# execute_process 會把視窗藏起來，所以用 PowerShell 啟動）。畫不出新格子的環境（螢幕關閉、鎖定）測試裡
# 會 skip()，ctest 要顯示成略過、不算通過（P-54）
add_test(NAME window.fullscreen_transition
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/ui/run_window_test.ps1"
            -Exe $<TARGET_FILE:auralis_quick_tests> -Qml "${CMAKE_CURRENT_SOURCE_DIR}/ui/qml/tst_fullscreen_transition.qml"
            -Out "${AURALIS_TEST_TMP}/window-tests/fullscreen_transition.txt")
set_tests_properties(window.fullscreen_transition PROPERTIES TIMEOUT 120 LABELS window
    SKIP_REGULAR_EXPRESSION "SKIP +: "
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${AURALIS_QT_BIN};QT_QPA_PLATFORM=set:windows")

set(screenshot_dir "${AURALIS_TEST_TMP}/screenshots")
add_test(NAME ui.screenshot_shell
    COMMAND AuralisPlayer --data-dir "${AURALIS_TEST_TMP}/ui-app" --screenshot shell
            --size 960x640 --theme paper --out "${screenshot_dir}/shell.png")
set_tests_properties(ui.screenshot_shell PROPERTIES PASS_REGULAR_EXPRESSION "截圖：")
add_test(NAME ui.page_unknown
    COMMAND AuralisPlayer --data-dir "${AURALIS_TEST_TMP}/ui-app-page" --page no/such-page)
set_tests_properties(ui.page_unknown PROPERTIES PASS_REGULAR_EXPRESSION "沒有這個頁面")
add_test(NAME ui.dev_page
    COMMAND AuralisPlayer --data-dir "${AURALIS_TEST_TMP}/ui-app-dev" --screenshot dev/ui
            --size 1600x900 --theme void --out "${screenshot_dir}/dev-ui.png")
# 頁面 id 可以帶開頁參數（展示頁的區段，截圖用）
add_test(NAME ui.dev_page_section
    COMMAND AuralisPlayer --data-dir "${AURALIS_TEST_TMP}/ui-app-dev-section" --screenshot "dev/ui?section=lists"
            --size 960x640 --theme paper --out "${screenshot_dir}/dev-ui-lists.png")
# 元件展示頁只在開發建置；發佈建置要回報沒有這個頁面（介面規範 §8）
if(AURALIS_DEV_UI)
    set_tests_properties(ui.dev_page ui.dev_page_section PROPERTIES PASS_REGULAR_EXPRESSION "截圖：")
else()
    set_tests_properties(ui.dev_page ui.dev_page_section PROPERTIES PASS_REGULAR_EXPRESSION "沒有這個頁面")
endif()
# 命令列給檔案（AC-11-5）：選項與選項的值不能被當成檔案；加入佇列並開始播放（截圖模式用 Capture 後端，
# 不開實體裝置）；網址照「只開啟本機檔案」略過
add_test(NAME ui.command_line_open
    COMMAND AuralisPlayer --data-dir "${AURALIS_TEST_TMP}/ui-app-open" --screenshot "shell?panel=queue"
            --size 960x640 --theme paper --out "${screenshot_dir}/open.png"
            "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/audio/sine-440hz-1s.mp3" "http://auralis-test.invalid/a.flac")
set_tests_properties(ui.command_line_open PROPERTIES
    PASS_REGULAR_EXPRESSION "開啟：加入 1 首，播放中，目前曲目：.*sine-440hz-1s\\.mp3.*截圖：")
# 截圖的 &panel=<面板 id 後半>：切到那個面板頁籤（收合的面板先展開）；對不到已登記的面板時失敗、
# stderr 列出已登記的面板 id，不靜默截成預設頁籤
add_test(NAME ui.screenshot_panel
    COMMAND AuralisPlayer --data-dir "${AURALIS_TEST_TMP}/ui-app-panel" --screenshot "shell?panel=now-playing"
            --size 960x640 --theme paper --out "${screenshot_dir}/panel-now-playing.png")
set_tests_properties(ui.screenshot_panel PROPERTIES
    PASS_REGULAR_EXPRESSION "面板：panel/now-playing.*截圖：")
add_test(NAME ui.screenshot_panel_unknown
    COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:AuralisPlayer>
            "-DARGS=--data-dir|${AURALIS_TEST_TMP}/ui-app-panel-unknown|--screenshot|shell?panel=no-such|--size|960x640|--out|${screenshot_dir}/panel-unknown.png"
            "-DSTDERR_REGEX=沒有這個面板：panel/no-such.*panel/now-playing.*panel/queue"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/ui/expect_failure.cmake")
# 訊號頁（T-234）：上排分頁的頁面，沒有播放時也截得到
add_test(NAME ui.screenshot_signal
    COMMAND AuralisPlayer --data-dir "${AURALIS_TEST_TMP}/ui-app-signal" --screenshot signal
            --size 960x640 --theme paper --out "${screenshot_dir}/signal.png")
set_tests_properties(ui.screenshot_signal PROPERTIES PASS_REGULAR_EXPRESSION "截圖：")
# windows 平台截圖、視窗畫不出來（隱藏啟動，等同螢幕關閉或鎖定）時明確失敗並說明原因，不一直等（P-41）；
# 視窗隱藏，不會出現在螢幕上
add_test(NAME ui.screenshot_no_frames
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/ui/screenshot_no_frames.ps1"
            -Exe $<TARGET_FILE:AuralisPlayer> -DataDir "${AURALIS_TEST_TMP}/ui-app-no-frames"
            -Out "${screenshot_dir}/no-frames.png")
set_tests_properties(ui.screenshot_no_frames PROPERTIES TIMEOUT 180
    PASS_REGULAR_EXPRESSION "rc=1[^0-9].*截圖等不到畫面")
set(ui_script_tests ${quick_tests} ui.screenshot_shell ui.page_unknown ui.dev_page ui.dev_page_section
    ui.screenshot_signal ui.command_line_open ui.screenshot_panel ui.screenshot_panel_unknown ui.screenshot_no_frames)
set_property(TEST ${ui_script_tests} APPEND PROPERTY LABELS ui)
set_property(TEST ${ui_script_tests} APPEND PROPERTY ENVIRONMENT_MODIFICATION "${AURALIS_TEST_ENV}")

# ---- 隔離測試（標籤 boundary）：停用、故障注入、include 掃描、能力合約、單檔行數 ----
add_executable(auralis_boundary_tests
    boundary/fake_modules.cpp
    boundary/fake_modules.h
    boundary/test_module_isolation.cpp
    boundary/test_write_whitelist.cpp
    # 模組停止時等自己的背景工作（T-97）：直接用各模組送背景工作的元件與假服務
    boundary/stop_fakes.h
    boundary/test_module_stop.cpp
    # 模組停下來時收回它登記的上排分頁、指令與搜尋提供者（T-212）
    boundary/test_module_ui_release.cpp
    utf8.manifest
)
target_link_libraries(auralis_boundary_tests PRIVATE auralis_core Catch2::Catch2WithMain)
target_compile_definitions(auralis_boundary_tests PRIVATE AURALIS_TEST_TMP="${AURALIS_TEST_TMP}")
auralis_link_modules(auralis_boundary_tests)
target_link_libraries(auralis_boundary_tests PRIVATE auralis_mod_playlists_qml
    auralis_mod_lyrics_qml auralis_mod_hires_output_qml auralis_mod_dsp_qml)
target_include_directories(auralis_boundary_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/src/core
    ${PROJECT_SOURCE_DIR}/src/modules/playlists
    ${PROJECT_SOURCE_DIR}/src/modules/lyrics
    ${PROJECT_SOURCE_DIR}/src/modules/hires_output
    ${PROJECT_SOURCE_DIR}/src/modules/smtc
    ${PROJECT_SOURCE_DIR}/src/modules/dsp)
# Catch2 測試的 PATH 由 DL_PATHS 帶入；其他設定編進程式（PROPERTIES 不能傳含分號的清單）
catch_discover_tests(auralis_boundary_tests
    DISCOVERY_MODE PRE_TEST
    DL_PATHS "${AURALIS_QT_BIN}"
    PROPERTIES LABELS boundary
)

set(boundary_dir "${CMAKE_CURRENT_SOURCE_DIR}/boundary")
add_test(NAME boundary.file_length
    COMMAND ${CMAKE_COMMAND} -DROOT=${PROJECT_SOURCE_DIR} -P ${boundary_dir}/check_file_length.cmake)
add_test(NAME boundary.file_length_self_test
    COMMAND ${CMAKE_COMMAND} -DSELF_TEST=ON -DWORK_DIR=${AURALIS_TEST_TMP}
            -P ${boundary_dir}/check_file_length.cmake)
add_test(NAME boundary.includes
    COMMAND Python3::Interpreter ${boundary_dir}/check_includes.py --root ${PROJECT_SOURCE_DIR})
add_test(NAME boundary.includes_self_test
    COMMAND Python3::Interpreter ${boundary_dir}/check_includes.py --self-test)
add_test(NAME boundary.capabilities
    COMMAND Python3::Interpreter ${boundary_dir}/check_capabilities.py --root ${PROJECT_SOURCE_DIR})
add_test(NAME boundary.capabilities_self_test
    COMMAND Python3::Interpreter ${boundary_dir}/check_capabilities.py --self-test)
# 對外連線只有 LRCLIB：歌詞模組以外不得 include Qt Network（T-78）
add_test(NAME boundary.network_includes
    COMMAND Python3::Interpreter ${boundary_dir}/check_network.py --root ${PROJECT_SOURCE_DIR})
add_test(NAME boundary.network_includes_self_test
    COMMAND Python3::Interpreter ${boundary_dir}/check_network.py --self-test)
# 模組送進 JobRunner 的工作都要用停止閘門（JobGate，T-97）：submit 次數 ≤ Pass 次數、有 close
add_test(NAME boundary.job_gate
    COMMAND Python3::Interpreter ${boundary_dir}/check_job_gate.py --root ${PROJECT_SOURCE_DIR})
add_test(NAME boundary.job_gate_self_test
    COMMAND Python3::Interpreter ${boundary_dir}/check_job_gate.py --self-test)
# 連結守門的自我測試：用假專案只跑設定，歌詞模組連結 Network 通過、核心或其他模組連結時設定失敗
foreach(case lyrics core smtc)
    add_test(NAME boundary.network_guard_${case}
        COMMAND ${CMAKE_COMMAND} --fresh -S ${boundary_dir}/network_guard
                -B ${CMAKE_CURRENT_BINARY_DIR}/network_guard/${case} -G ${CMAKE_GENERATOR}
                -DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM} -DFIXTURE_CASE=${case})
endforeach()
set_tests_properties(boundary.network_guard_lyrics PROPERTIES PASS_REGULAR_EXPRESSION "網路守門通過")
set_tests_properties(boundary.network_guard_core PROPERTIES PASS_REGULAR_EXPRESSION "違反：fake_core")
set_tests_properties(boundary.network_guard_smtc PROPERTIES PASS_REGULAR_EXPRESSION "違反：fake_mod_smtc")
# 主程式不含 ASIO（T-103）：主程式、核心與每個模組的連結清單沒有 ASIO SDK 與外掛；exe 裡沒有 ASIO 的程式。
# 建置了 ASIO 外掛時，用外掛當對照組確認兩個檢查都抓得到
get_property(asio_check_targets GLOBAL PROPERTY AURALIS_MODULE_TARGETS)
list(APPEND asio_check_targets AuralisPlayer auralis_core auralis_ui auralis_mod_hires_output_qml)
set(asio_links_content "")
foreach(target IN LISTS asio_check_targets)
    string(APPEND asio_links_content "${target}|$<TARGET_PROPERTY:${target},LINK_LIBRARIES>\n")
endforeach()
if(TARGET auralis_asio_impl)
    string(APPEND asio_links_content
        "CONTROL auralis_asio_impl|$<TARGET_PROPERTY:auralis_asio_impl,LINK_LIBRARIES>\n")
endif()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/asio_links.txt" CONTENT "${asio_links_content}")
add_test(NAME boundary.no_asio_sdk_links
    COMMAND ${CMAKE_COMMAND} -DLINKS_FILE=${CMAKE_CURRENT_BINARY_DIR}/asio_links.txt
            -P ${boundary_dir}/check_asio_links.cmake)
add_test(NAME boundary.no_asio_sdk_strings
    COMMAND ${CMAKE_COMMAND} -DSCAN_FILE=$<TARGET_FILE:AuralisPlayer> -DEXPECT=absent
            -P ${PROJECT_SOURCE_DIR}/cmake/AuralisNoAsioCheck.cmake)
# 主程式包的打包後檢查：內建 ASIO 外掛少了外掛、標誌或授權時失敗（T-105）
add_test(NAME boundary.bundled_asio_package_check
    COMMAND Python3::Interpreter ${boundary_dir}/check_bundled_asio.py ${CMAKE_COMMAND}
            ${PROJECT_SOURCE_DIR}/cmake/AuralisNoAsioCheck.cmake "${AURALIS_TEST_TMP}/bundled-asio")
set(asio_boundary_tests boundary.no_asio_sdk_links boundary.no_asio_sdk_strings
    boundary.bundled_asio_package_check)
# libsoxr 只連進官方升頻外掛（T-130）：同一批目標的連結清單沒有 soxr，升頻外掛當對照組
set(soxr_links_content "")
foreach(target IN LISTS asio_check_targets)
    string(APPEND soxr_links_content "${target}|$<TARGET_PROPERTY:${target},LINK_LIBRARIES>\n")
endforeach()
string(APPEND soxr_links_content
    "CONTROL auralis_plugin_upsampler|$<TARGET_PROPERTY:auralis_plugin_upsampler,LINK_LIBRARIES>\n")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/soxr_links.txt" CONTENT "${soxr_links_content}")
add_test(NAME boundary.no_soxr_links
    COMMAND ${CMAKE_COMMAND} -DLINKS_FILE=${CMAKE_CURRENT_BINARY_DIR}/soxr_links.txt
            -P ${boundary_dir}/check_soxr_links.cmake)
list(APPEND asio_boundary_tests boundary.no_soxr_links)
# 研究用外掛不進發佈物（T-131，AC-22-2）：發佈設定帶研究用外掛資料夾時設定失敗、plugin.json 的 id 不能和
# 官方重複；打包後檢查擋得住非官方的外掛；repo 裡沒有指向研究用外掛資料夾的字串。
# 建置設定帶這個資料夾時，另外確認每個研究用外掛和官方升頻外掛一起載入（AC-22-1）
set(private_fixture_dir "${PROJECT_SOURCE_DIR}/tests/fixtures/private_plugins")
set(private_guard_release -DAURALIS_DEV_BUILD=OFF "-DAURALIS_PRIVATE_PLUGINS_DIR=${private_fixture_dir}")
set(private_guard_preset -DAURALIS_RELEASE_CONFIG=ON -DAURALIS_DEV_BUILD=ON
    "-DAURALIS_PRIVATE_PLUGINS_DIR=${private_fixture_dir}")
set(private_guard_dev -DAURALIS_DEV_BUILD=ON "-DAURALIS_PRIVATE_PLUGINS_DIR=${private_fixture_dir}")
set(private_guard_release_without -DAURALIS_DEV_BUILD=OFF)
foreach(case release preset dev release_without duplicate_id wrong_type wrong_abi valid)
    add_test(NAME boundary.private_plugins_guard_${case}
        COMMAND ${CMAKE_COMMAND} --fresh -S ${boundary_dir}/private_plugins_guard
                -B ${CMAKE_CURRENT_BINARY_DIR}/private_plugins_guard/${case} -G ${CMAKE_GENERATOR}
                -DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM} -DFIXTURE_CASE=${case} ${private_guard_${case}})
    list(APPEND asio_boundary_tests boundary.private_plugins_guard_${case})
endforeach()
foreach(case release preset)
    set_tests_properties(boundary.private_plugins_guard_${case} PROPERTIES
        PASS_REGULAR_EXPRESSION "研究用外掛不能進發佈建置")
endforeach()
foreach(case dev release_without valid)
    set_tests_properties(boundary.private_plugins_guard_${case} PROPERTIES
        PASS_REGULAR_EXPRESSION "私人外掛守門通過")
endforeach()
set_tests_properties(boundary.private_plugins_guard_duplicate_id PROPERTIES
    PASS_REGULAR_EXPRESSION "和官方外掛的 id 重複")
set_tests_properties(boundary.private_plugins_guard_wrong_type PROPERTIES
    PASS_REGULAR_EXPRESSION "類型只能是 dsp")
set_tests_properties(boundary.private_plugins_guard_wrong_abi PROPERTIES
    PASS_REGULAR_EXPRESSION "ABI 只能是 2")
add_test(NAME boundary.private_plugins_package_check
    COMMAND Python3::Interpreter ${boundary_dir}/check_private_plugins_package.py ${CMAKE_COMMAND}
            ${PROJECT_SOURCE_DIR}/cmake/AuralisPrivatePluginsCheck.cmake "${AURALIS_TEST_TMP}/private-plugins-package")
get_property(private_plugin_ids GLOBAL PROPERTY AURALIS_PRIVATE_PLUGIN_IDS)
string(REPLACE ";" "," private_plugin_ids_arg "${private_plugin_ids}")
add_test(NAME boundary.no_private_plugin_paths
    COMMAND Python3::Interpreter ${boundary_dir}/check_private_plugin_paths.py --root ${PROJECT_SOURCE_DIR}
            "--private-dir=${AURALIS_PRIVATE_PLUGINS_DIR}" "--ids=${private_plugin_ids_arg}")
add_test(NAME boundary.no_private_plugin_paths_self_test
    COMMAND Python3::Interpreter ${boundary_dir}/check_private_plugin_paths.py --self-test)
list(APPEND asio_boundary_tests boundary.private_plugins_package_check boundary.no_private_plugin_paths
    boundary.no_private_plugin_paths_self_test)
# 離線算圖只有開發建置有（AC-26-2，T-147）：原始碼只在 AURALIS_DEV_BUILD 底下用到它；發佈建置的 exe
# 沒有 --render、沒有它的字串（開發建置時當對照組）
add_test(NAME boundary.offline_render_dev_only
    COMMAND Python3::Interpreter ${boundary_dir}/check_offline_render_dev_only.py --root ${PROJECT_SOURCE_DIR}
            --exe $<TARGET_FILE:AuralisPlayer> --dev-build "${AURALIS_DEV_BUILD}"
            --tmp "${AURALIS_TEST_TMP}/offline-render-dev-only")
add_test(NAME boundary.offline_render_dev_only_self_test
    COMMAND Python3::Interpreter ${boundary_dir}/check_offline_render_dev_only.py --self-test)
list(APPEND asio_boundary_tests boundary.offline_render_dev_only boundary.offline_render_dev_only_self_test)
if(private_plugin_ids)
    add_test(NAME boundary.private_plugins_loaded
        COMMAND Python3::Interpreter ${boundary_dir}/check_private_plugins_loaded.py $<TARGET_FILE:AuralisPlayer>
                "${AURALIS_TEST_TMP}/self-check-private-plugins" "${private_plugin_ids_arg}")
    list(APPEND asio_boundary_tests boundary.private_plugins_loaded)
endif()
if(TARGET auralis_plugin_asio)
    add_test(NAME boundary.asio_strings_control
        COMMAND ${CMAKE_COMMAND} -DSCAN_FILE=$<TARGET_FILE:auralis_plugin_asio> -DEXPECT=present
                -P ${PROJECT_SOURCE_DIR}/cmake/AuralisNoAsioCheck.cmake)
    list(APPEND asio_boundary_tests boundary.asio_strings_control)
endif()
set(script_tests ${asio_boundary_tests} boundary.file_length boundary.file_length_self_test boundary.includes
    boundary.includes_self_test boundary.capabilities boundary.capabilities_self_test
    boundary.network_includes boundary.network_includes_self_test
    boundary.job_gate boundary.job_gate_self_test
    boundary.network_guard_lyrics boundary.network_guard_core boundary.network_guard_smtc)
set_property(TEST ${script_tests} APPEND PROPERTY LABELS boundary)
set_property(TEST ${script_tests} APPEND PROPERTY ENVIRONMENT_MODIFICATION "${AURALIS_TEST_ENV}")

# ---- 以實際時間為門檻的 Catch2 測試不和其他測試同時跑（RUN_SERIAL）----
# 8 個測試平行時 CPU 被佔滿，「UI 執行緒最長間隔 < 200 ms」這類門檻會偶發超過。Catch2 的測試在 ctest
# 執行時才探索出來，這裡設定不到，所以產生一支排在探索之後的腳本，照測試名稱設定。
# 新增以實際時間為門檻的測試時把名稱加進來；名稱對不到（改名、刪掉）時 ctest 開頭會警告
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ctest_serial_tests.cmake" @ONLY CONTENT [==[
# 由 tests/CMakeLists.txt 產生
set(_auralis_timing_tests
    [=[AC-08-1：加入資料夾後在背景掃描，UI 執行緒照常運作並顯示已掃描數／總數]=]
    [=[AC-08-2：重新啟動後在背景對已加入的資料夾做增量檢查，沒有變動時不改資料]=]
    [=[AC-08-3：資料夾中新增、刪除、移動檔案後，音樂庫在 10 秒內更新]=]
    [=[AC-08-3：連續的變動去抖 2 秒後只掃描一次；掃描本身不會觸發監看]=]
    [=[AC-19-1：跟隨系統時，系統深淺色改變後 1 秒內跟著變]=]
    [=[AC-02-7：播放中改音量不重開裝置、不掉樣本，增益連續過渡，回到 100% 後恢復逐位元相同]=]
    [=[AC-02-7：同格式接續的前後改音量，兩首之間不掉樣本、增益連續]=]
    [=[AC-02-7：改音量到送進裝置的延遲在 0.2 秒內（FLAC 經 FFmpeg 音源，不重開裝置）]=]
    [=[AC-04-5：soak 經 DSD 包裝器播 DSD64，和 PCM 交替，沒有欠載與不連續]=]
    [=[AC-21-6：播放中改處理器設定，0.2 秒內送進裝置，接續處連續、不掉樣本、不重開裝置]=]
    [=[AC-21-6：處理器作用中改音量，照舊收回緩衝重做，增益連續]=]
    [=[AC-02-1：處理器都不作用時，播放中的重做要求不改變輸出（逐位元相同）]=]
    [=[AC-21-6：處理器關掉的那一刻要求重做，從處理過的資料連續淡回直通，之後逐位元相同]=]
    [=[AC-21-6：經轉換器的曲目，重做要求改成從目前位置重開；拖曳時兩次重開至少隔 0.25 秒]=]
    [=[AC-20-3：從目前位置重開前先淡出再送靜音，切斷點不在有聲音的地方]=]
    [=[AC-23-2：播放中改音量重做緩衝時，讀到的仍是送進裝置的資料（不給收回前的樣本）]=]
    [=[AC-32-2：裝置緩衝 100 毫秒時，播放中改音量或處理器設定沒有欠載、沒有突跳]=]
    [=[AC-32-2：裝置緩衝 100 毫秒時重做的內容正確：不錯位、增益連續，拖曳音量也一樣]=]
    [=[AC-32-6：跳轉、改音量、換格式、換首、曲尾都不會讓最低水位變成假的低點]=]
)
set(_auralis_known ${auralis_core_tests_TESTS} ${auralis_ui_tests_TESTS})
foreach(_auralis_test IN LISTS _auralis_timing_tests)
    # ctest 讀這支腳本時沒有啟用 if(IN_LIST) 的政策，用 list(FIND)
    list(FIND _auralis_known "${_auralis_test}" _auralis_index)
    if(NOT _auralis_index EQUAL -1)
        set_tests_properties("${_auralis_test}" PROPERTIES RUN_SERIAL TRUE)
    elseif(_auralis_known)
        message(WARNING "計時類測試的名稱對不到，沒有設成 RUN_SERIAL（tests/CMakeLists.txt）：${_auralis_test}")
    endif()
endforeach()
]==])
set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${CMAKE_CURRENT_BINARY_DIR}/ctest_serial_tests.cmake")
# 多片專輯的 Disc 子資料夾分組（T-91）
target_sources(auralis_core_tests PRIVATE core/library/test_disc_folders.cpp)
# 官方升頻外掛（T-130）
add_subdirectory(plugins/upsampler)
add_subdirectory(plugins/asio)
# 外掛 SDK 範例的載入測試（T-182，標籤 sdk）
if(TARGET ExampleGain)
    add_subdirectory(sdk)
endif()
# 每個模組的測試在 tests/modules/<模組>/CMakeLists.txt；新模組的測試資料夾自動加入
file(GLOB _auralis_module_tests LIST_DIRECTORIES false
    "${CMAKE_CURRENT_SOURCE_DIR}/modules/*/CMakeLists.txt")
foreach(_auralis_module_cmake IN LISTS _auralis_module_tests)
    get_filename_component(_auralis_module_dir "${_auralis_module_cmake}" DIRECTORY)
    add_subdirectory("${_auralis_module_dir}")
endforeach()
