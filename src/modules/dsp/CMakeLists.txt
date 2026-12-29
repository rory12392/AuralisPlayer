# 音訊處理（DSP）：參數等化器處理器、預設組（eq_presets）與單例 Equalizer（T-132）。
# 畫面（設定頁分區、輸出面板區塊，T-133）在下面的 QML 模組；升頻接手（T-134）也在那裡。
auralis_add_module(auralis_mod_dsp
    SOURCES
        dsp_module.cpp
)
# 模組的標頭以模組資料夾為根（#include "eq_processor.h"）
target_include_directories(auralis_mod_dsp PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# QML 模組 Auralis.Dsp（單例 Equalizer）。單例要用 QML 的型別註冊，所以處理器、預設組與單例
# 一起放進這個靜態函式庫（照 lyrics）；模組的 dsp_module.cpp 用 Q_IMPORT_QML_PLUGIN 帶進外掛。
# 只依賴核心 API 與 Qt。
qt_add_library(auralis_mod_dsp_qml STATIC)
# 設定頁分區與輸出面板區塊（T-133）。原始檔放 qml/，資源放在模組根目錄：同一個目錄的 QML 才看得到
# 模組自己的單例（照 lyrics）
set(dsp_qml_files qml/DspSettingsSection.qml qml/DspPanelSection.qml qml/EqPresetRow.qml
    qml/EqBandTable.qml qml/EqBandRow.qml qml/EqFormat.js qml/EqImportBlock.qml
    qml/UpsampleBlock.qml qml/UpsamplePanelRow.qml qml/UpsampleReason.js
    qml/PluginProcessorBlock.qml)
foreach(qml_file IN LISTS dsp_qml_files)
    get_filename_component(qml_name ${qml_file} NAME)
    set_source_files_properties(${qml_file} PROPERTIES QT_RESOURCE_ALIAS ${qml_name})
endforeach()
qt_add_qml_module(auralis_mod_dsp_qml
    URI Auralis.Dsp
    VERSION 1.0
    QML_FILES ${dsp_qml_files}
    SOURCES
        autoeq_parser.cpp
        autoeq_parser.h
        biquad.cpp
        biquad.h
        eq_importer.cpp
        eq_importer.h
        eq_input.cpp
        eq_input.h
        eq_preset_store.cpp
        eq_preset_store.h
        eq_processor.cpp
        eq_processor.h
        eq_shared.cpp
        eq_shared.h
        eq_types.cpp
        eq_types.h
        equalizer_controller.cpp
        equalizer_controller.h
        equalizer_controller_edit.cpp
        plugin_processor.cpp
        plugin_processor.h
        plugin_processor_controller.cpp
        plugin_processor_controller.h
        plugin_rate_converter.cpp
        plugin_rate_converter.h
        remodulate_probe.cpp
        remodulate_probe.h
        upsample_controller.cpp
        upsample_controller.h
        upsample_controller_remodulate.cpp
)
target_include_directories(auralis_mod_dsp_qml PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# qmlcachegen 產生的 C++ 會讓 Qt 標頭出現「不可能執行到的程式碼」警告（C4702），不是我們的程式
target_compile_options(auralis_mod_dsp_qml PRIVATE /wd4702)
# 升頻（T-134）：dsp 外掛只經 ABI 2 的 C 契約（只有標頭），不連結任何外掛
target_link_libraries(auralis_mod_dsp_qml PUBLIC auralis::core_api auralis::plugin_sdk Qt6::Qml)
target_link_libraries(auralis_mod_dsp PRIVATE auralis_mod_dsp_qml auralis_mod_dsp_qmlplugin)
