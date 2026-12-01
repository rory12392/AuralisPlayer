# 官方升頻外掛（T-130，US-20 AC-20-0–AC-20-2）：AuralisUpsampler.dll＋plugin.json，dsp 類型（取樣率轉換），
# 和主程式同一次建置的官方外掛。每個建置設定都建（不像 ASIO 要選項），隨主程式包預先安裝在
# plugins\AuralisUpsampler\（內建、可停用，同 ASIO 外掛）。
# 演算法是 libsoxr（LGPL-2.1）：只連進這個外掛 DLL、動態連結 soxr.dll，soxr.dll 放在外掛資料夾
# （主程式用 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR 載入外掛，相依的 DLL 要在外掛旁邊）。
# 主程式、核心與模組不連結 soxr（-L boundary 的 boundary.no_soxr_links）。

set(AURALIS_UPSAMPLER_PLUGIN_ID AuralisUpsampler CACHE INTERNAL "升頻外掛的 id（也是外掛資料夾名稱）")
set(auralis_upsampler_dir "${CMAKE_BINARY_DIR}/plugins/${AURALIS_UPSAMPLER_PLUGIN_ID}")

# soxr 只在這個資料夾看得到（根 CMakeLists.txt 只找路徑）：別的目錄連結不到這個目標
add_library(auralis_soxr UNKNOWN IMPORTED)
set_target_properties(auralis_soxr PROPERTIES
    IMPORTED_LOCATION "${AURALIS_SOXR_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES "${AURALIS_SOXR_INCLUDE_DIR}")

add_library(auralis_plugin_upsampler SHARED
    rate_choice.h
    soxr_converter.cpp
    soxr_converter.h
    upsampler_plugin.cpp
)
target_link_libraries(auralis_plugin_upsampler PRIVATE auralis_soxr auralis::plugin_sdk)
target_compile_definitions(auralis_plugin_upsampler PRIVATE
    AURALIS_UPSAMPLER_PLUGIN_ID="${AURALIS_UPSAMPLER_PLUGIN_ID}")
set_target_properties(auralis_plugin_upsampler PROPERTIES
    OUTPUT_NAME ${AURALIS_UPSAMPLER_PLUGIN_ID}
    RUNTIME_OUTPUT_DIRECTORY "${auralis_upsampler_dir}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${auralis_upsampler_dir}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${auralis_upsampler_dir}")

# soxr.dll 跟外掛 DLL 放在一起：從 soxr.lib 旁邊的 bin\ 取同一個建置設定（Debug／Release）的那一份
get_filename_component(auralis_soxr_lib_dir "${AURALIS_SOXR_LIBRARY}" DIRECTORY)
set(auralis_soxr_dll "${auralis_soxr_lib_dir}/../bin/soxr.dll")
if(NOT EXISTS "${auralis_soxr_dll}")
    message(FATAL_ERROR "找不到 soxr.dll：${auralis_soxr_dll}（T-130）")
endif()
add_custom_command(TARGET auralis_plugin_upsampler POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${auralis_soxr_dll}" "${auralis_upsampler_dir}/soxr.dll"
    VERBATIM)

configure_file(plugin.json.in "${auralis_upsampler_dir}/plugin.json" @ONLY)
configure_file(THIRD-PARTY-NOTICES.txt "${auralis_upsampler_dir}/THIRD-PARTY-NOTICES.txt" COPYONLY)

# 授權全文照原樣複製（不手抄）：libsoxr 的 LICENCE 是 vcpkg 的 share/soxr/copyright；它要求附的
# LGPL-2.1 全文 vcpkg 的 soxr port 沒有安裝，取 TagLib port 的 copyright（就是 FSF 的 LGPL-2.1 原文），
# 設定時確認是那一份
set(auralis_vcpkg_share "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share")
set(auralis_lgpl21 "${auralis_vcpkg_share}/taglib/copyright")
file(STRINGS "${auralis_lgpl21}" auralis_lgpl21_head LIMIT_COUNT 2)
if(NOT auralis_lgpl21_head MATCHES "GNU LESSER GENERAL PUBLIC LICENSE.*Version 2\\.1, February 1999")
    message(FATAL_ERROR "${auralis_lgpl21} 不是 LGPL-2.1 全文（T-130）")
endif()
configure_file("${auralis_vcpkg_share}/soxr/copyright" "${auralis_upsampler_dir}/licenses/soxr.txt"
    COPYONLY)
configure_file("${auralis_lgpl21}" "${auralis_upsampler_dir}/licenses/LGPL-2.1.txt" COPYONLY)

# 主程式包預先安裝（STACK §9）：外掛資料夾的檔案原樣放進 plugins\AuralisUpsampler\
set(auralis_upsampler_files
    "${auralis_upsampler_dir}/plugin.json"
    "${auralis_upsampler_dir}/soxr.dll"
    "${auralis_upsampler_dir}/THIRD-PARTY-NOTICES.txt")
install(FILES "$<TARGET_FILE:auralis_plugin_upsampler>" ${auralis_upsampler_files}
    DESTINATION ${CMAKE_INSTALL_BINDIR}/plugins/${AURALIS_UPSAMPLER_PLUGIN_ID})
install(FILES "${auralis_upsampler_dir}/licenses/soxr.txt" "${auralis_upsampler_dir}/licenses/LGPL-2.1.txt"
    DESTINATION ${CMAKE_INSTALL_BINDIR}/plugins/${AURALIS_UPSAMPLER_PLUGIN_ID}/licenses)
# 安裝後檢查：內建的升頻外掛少了任何一個檔就打包失敗
install(CODE "
    set(_dir \"\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}/plugins/${AURALIS_UPSAMPLER_PLUGIN_ID}\")
    foreach(_file ${AURALIS_UPSAMPLER_PLUGIN_ID}.dll plugin.json soxr.dll THIRD-PARTY-NOTICES.txt
            licenses/soxr.txt licenses/LGPL-2.1.txt)
        if(NOT EXISTS \"\${_dir}/\${_file}\")
            message(FATAL_ERROR \"內建的升頻外掛少了 \${_file}（\${_dir}）\")
        endif()
    endforeach()
")

# 官方雜湊：建好 DLL 後算 SHA-256，主程式比對（src/plugins/CMakeLists.txt 收集）
set_property(GLOBAL APPEND PROPERTY AURALIS_OFFICIAL_PLUGINS
    "${AURALIS_UPSAMPLER_PLUGIN_ID}|$<TARGET_FILE:auralis_plugin_upsampler>")
set_property(GLOBAL APPEND PROPERTY AURALIS_OFFICIAL_PLUGIN_TARGETS auralis_plugin_upsampler)
