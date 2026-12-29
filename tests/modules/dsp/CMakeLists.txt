# ---- 音訊處理模組的測試（標籤 DSP）----
add_executable(auralis_dsp_tests
    test_eq_filter.cpp
    test_eq_processor.cpp
    # process() 不配置記憶體：這個檔案替換整個測試程式的 operator new（只數被監看的執行緒）
    test_eq_realtime.cpp
    test_eq_presets.cpp
    test_eq_controller.cpp
    # AutoEQ 匯入（T-135）：fixture 是自己寫的小檔
    test_autoeq_import.cpp
    # 升頻接手（T-134）：假的 dsp 升頻外掛是 C 函式表，處理器鏈與通知列也是假的
    test_upsample.cpp
    # 升頻外掛的狀態訊息上通知列（T-160）
    test_upsample_status.cpp
    # DSD 重新調變的開關與探問（T-223）
    test_remodulate_setting.cpp
    # 外掛處理器（T-180）：假的 dsp 固定框數處理器是 C 函式表
    test_plugin_processor.cpp
    plugin_processor_test_helpers.h
    upsample_test_helpers.h
    dsp_test_helpers.h
    preset_test_helpers.h
    # 假的播放服務（輸出狀態、停止與暫停）
    ${PROJECT_SOURCE_DIR}/tests/ui/fake_playback_service.h
    ../../utf8.manifest
)
# 模組是 OBJECT library：連結它就把物件檔（含靜態註冊）帶進來；測試直接 include 模組的標頭
target_link_libraries(auralis_dsp_tests PRIVATE auralis_core auralis_mod_dsp auralis_mod_dsp_qml
    Catch2::Catch2WithMain)
target_include_directories(auralis_dsp_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/src/modules/dsp
    ${PROJECT_SOURCE_DIR}/tests/core/audio
    ${PROJECT_SOURCE_DIR}/tests/ui)
target_compile_definitions(auralis_dsp_tests PRIVATE AURALIS_TEST_TMP="${AURALIS_TEST_TMP}"
    AURALIS_DSP_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
catch_discover_tests(auralis_dsp_tests
    DISCOVERY_MODE PRE_TEST
    DL_PATHS "${AURALIS_QT_BIN}"
    PROPERTIES LABELS DSP
)

# 設定頁「音訊處理」分區與輸出面板區塊的 Qt Quick Test（qml/tst_*.qml，T-133）。分區用到 Auralis.Ui 的
# 共用元件與核心的介面服務，所以連結介面的 QML 模組；用 offscreen 平台跑，不需要螢幕。結果寫到測試暫存的
# 檔案（視窗程式的輸出 ctest 收不到），失敗時看那個檔案
find_package(Qt6 REQUIRED COMPONENTS QuickTest)
add_executable(auralis_dsp_quick_tests
    dsp_quick_test_main.cpp
    ${PROJECT_SOURCE_DIR}/tests/ui/fake_playback_service.h
    ../../utf8.manifest
)
target_link_libraries(auralis_dsp_quick_tests PRIVATE auralis_core auralis_ui auralis_uiplugin
    auralis_mod_dsp_qml auralis_mod_dsp_qmlplugin Qt6::QuickTest)
target_include_directories(auralis_dsp_quick_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/src/modules/dsp
    ${PROJECT_SOURCE_DIR}/src/ui
    ${PROJECT_SOURCE_DIR}/tests/ui)
target_compile_definitions(auralis_dsp_quick_tests PRIVATE
    AURALIS_TEST_TMP="${AURALIS_TEST_TMP}"
    AURALIS_DSP_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
    QUICK_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/qml")
file(MAKE_DIRECTORY "${AURALIS_TEST_TMP}/t-133-quick-result")
add_test(NAME DSP.quick_screens
    COMMAND auralis_dsp_quick_tests -o "${AURALIS_TEST_TMP}/t-133-quick-result/result.txt,txt")
# 每個修改都寫進預設組表（每次一個 SQLite 交易）：機器上同時有其他建置時一輪 12–90 秒不等，逾時放寬
set_tests_properties(DSP.quick_screens PROPERTIES
    LABELS DSP
    TIMEOUT 300
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_FONTDIR=C:/Windows/Fonts"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${AURALIS_QT_BIN}")
