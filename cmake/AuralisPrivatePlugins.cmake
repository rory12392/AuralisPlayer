# 研究用外掛的建置掛點（T-131，US-22 AC-22-1、AC-22-2）。
#
# -DAURALIS_PRIVATE_PLUGINS_DIR=<資料夾>：資料夾在兩個 repo 之外，每個子資料夾是一個外掛（自己的
# CMakeLists.txt 與 plugin.json.in）。子資料夾的 CMakeLists.txt 建一個 SHARED 目標，最後呼叫
# auralis_private_plugin(<目標>)：
#   add_library(my_plugin SHARED my_plugin.cpp)
#   auralis_private_plugin(my_plugin)
# 外掛只能用 ABI 2 的 dsp 契約（<auralis_plugin/dsp.h>，auralis::plugin_sdk），id 等於子資料夾名稱、
# 不能和官方外掛重複。建置後放在 build\<preset>\plugins\<id>\，加進「和主程式同一次建置」的雜湊清單，
# 主程式把它當內建外掛載入（和官方升頻外掛同時載入）。
#
# 研究用外掛不進任何發佈物：發佈設定（AURALIS_DEV_BUILD=OFF，或 windows-release preset）遇到這個選項
# 設定直接失敗；建置設定有它時打包（zip、安裝檔）失敗；這裡不寫任何 install() 規則。

# 官方外掛的 id（不管這次有沒有建置它；研究用外掛不能用這些 id）
set(AURALIS_OFFICIAL_PLUGIN_IDS AuralisAsio AuralisUpsampler)

# 在 project() 之前呼叫：發佈設定帶研究用外掛資料夾時直接失敗（不先跑 vcpkg 安裝）
function(auralis_check_private_plugins_allowed)
    if("${AURALIS_PRIVATE_PLUGINS_DIR}" STREQUAL "")
        return()
    endif()
    if(AURALIS_RELEASE_CONFIG OR (DEFINED AURALIS_DEV_BUILD AND NOT AURALIS_DEV_BUILD))
        # 從快取拿掉：下次不帶選項重新設定這個建置資料夾時不會又被快取裡的值擋下
        unset(AURALIS_PRIVATE_PLUGINS_DIR CACHE)
        message(FATAL_ERROR "研究用外掛不能進發佈建置：AURALIS_PRIVATE_PLUGINS_DIR 只能用在開發建置"
            "（windows-debug）。發佈設定（windows-release、AURALIS_DEV_BUILD=OFF）請拿掉這個選項（US-22）")
    endif()
endfunction()

# 檢查設定好的 plugin.json：id 等於資料夾名稱、不和官方外掛或別的研究用外掛重複、類型 dsp、ABI 2、
# dll 是 <id>.dll。不符就設定失敗並說明
function(auralis_validate_private_plugin_json json_file folder_name)
    file(READ "${json_file}" _json)
    string(JSON _id ERROR_VARIABLE _err GET "${_json}" id)
    if(_err)
        message(FATAL_ERROR "研究用外掛 ${folder_name} 的 plugin.json 讀不到 id：${_err}")
    endif()
    string(JSON _type ERROR_VARIABLE _err GET "${_json}" type)
    string(JSON _abi ERROR_VARIABLE _err GET "${_json}" abi)
    string(JSON _dll ERROR_VARIABLE _err GET "${_json}" dll)
    get_property(_private_ids GLOBAL PROPERTY AURALIS_PRIVATE_PLUGIN_IDS)
    if(_id IN_LIST AURALIS_OFFICIAL_PLUGIN_IDS)
        message(FATAL_ERROR "研究用外掛 ${folder_name} 的 id「${_id}」和官方外掛的 id 重複，請換一個 id"
            "（官方外掛：${AURALIS_OFFICIAL_PLUGIN_IDS}）")
    endif()
    if(_id IN_LIST _private_ids)
        message(FATAL_ERROR "研究用外掛的 id「${_id}」重複了（兩個子資料夾用同一個 id）")
    endif()
    if(NOT _id STREQUAL folder_name)
        message(FATAL_ERROR "研究用外掛的 id「${_id}」要等於子資料夾名稱「${folder_name}」")
    endif()
    if(NOT _type STREQUAL "dsp")
        message(FATAL_ERROR "研究用外掛 ${_id} 的類型只能是 dsp（plugin.json 寫的是「${_type}」）")
    endif()
    if(NOT _abi STREQUAL "2")
        message(FATAL_ERROR "研究用外掛 ${_id} 的 ABI 只能是 2（plugin.json 寫的是「${_abi}」）")
    endif()
    if(NOT _dll STREQUAL "${_id}.dll")
        message(FATAL_ERROR "研究用外掛 ${_id} 的 dll 要是「${_id}.dll」（plugin.json 寫的是「${_dll}」）")
    endif()
endfunction()

# 研究用外掛的 CMakeLists.txt 最後呼叫：設定輸出位置與 plugin.json、檢查、加進同一次建置的雜湊清單
function(auralis_private_plugin target)
    get_filename_component(_id "${CMAKE_CURRENT_SOURCE_DIR}" NAME)
    set(_dir "${CMAKE_BINARY_DIR}/plugins/${_id}")
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/plugin.json.in")
        message(FATAL_ERROR "研究用外掛 ${_id} 少了 plugin.json.in（可以用 @PROJECT_VERSION@ 填版本）")
    endif()
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/plugin.json.in" "${_dir}/plugin.json" @ONLY)
    auralis_validate_private_plugin_json("${_dir}/plugin.json" ${_id})
    target_link_libraries(${target} PRIVATE auralis::plugin_sdk)
    target_compile_definitions(${target} PRIVATE AURALIS_PRIVATE_PLUGIN_ID="${_id}")
    set_target_properties(${target} PROPERTIES
        OUTPUT_NAME ${_id}
        RUNTIME_OUTPUT_DIRECTORY "${_dir}"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${_dir}"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${_dir}")
    set_property(GLOBAL APPEND PROPERTY AURALIS_PRIVATE_PLUGIN_IDS ${_id})
    set_property(GLOBAL APPEND PROPERTY AURALIS_PRIVATE_PLUGIN_TARGETS ${target})
    set_property(GLOBAL APPEND PROPERTY AURALIS_OFFICIAL_PLUGINS "${_id}|$<TARGET_FILE:${target}>")
    set_property(GLOBAL APPEND PROPERTY AURALIS_OFFICIAL_PLUGIN_TARGETS ${target})
endfunction()

# src/plugins/CMakeLists.txt 在產生雜湊清單之前呼叫：把資料夾裡的每個外掛加進建置
function(auralis_add_private_plugins)
    if("${AURALIS_PRIVATE_PLUGINS_DIR}" STREQUAL "")
        return()
    endif()
    cmake_path(ABSOLUTE_PATH AURALIS_PRIVATE_PLUGINS_DIR BASE_DIRECTORY "${PROJECT_SOURCE_DIR}"
        NORMALIZE OUTPUT_VARIABLE _root)
    if(NOT IS_DIRECTORY "${_root}")
        message(FATAL_ERROR "AURALIS_PRIVATE_PLUGINS_DIR 不是資料夾：${_root}")
    endif()
    file(GLOB _children LIST_DIRECTORIES true "${_root}/*")
    list(SORT _children)
    set(_count 0)
    foreach(_child IN LISTS _children)
        if(NOT IS_DIRECTORY "${_child}" OR NOT EXISTS "${_child}/CMakeLists.txt")
            continue()
        endif()
        get_filename_component(_name "${_child}" NAME)
        get_property(_before GLOBAL PROPERTY AURALIS_PRIVATE_PLUGIN_TARGETS)
        add_subdirectory("${_child}" "${CMAKE_BINARY_DIR}/private_plugins/${_name}")
        get_property(_after GLOBAL PROPERTY AURALIS_PRIVATE_PLUGIN_TARGETS)
        list(LENGTH _before _n_before)
        list(LENGTH _after _n_after)
        math(EXPR _n_expected "${_n_before} + 1")
        if(NOT _n_after EQUAL _n_expected)
            message(FATAL_ERROR "研究用外掛 ${_name} 的 CMakeLists.txt 要剛好呼叫一次 auralis_private_plugin(<目標>)")
        endif()
        # 只能用外掛 SDK 的 C 契約：不連結主程式、核心或模組的任何目標
        list(GET _after -1 _target)
        get_target_property(_links ${_target} LINK_LIBRARIES)
        foreach(_link IN LISTS _links)
            if(_link MATCHES "auralis" AND NOT _link MATCHES "^(auralis::plugin_sdk|auralis_plugin_sdk)$")
                message(FATAL_ERROR "研究用外掛 ${_name} 只能連結 auralis::plugin_sdk（ABI 2 的 C 契約），"
                    "不能連結 ${_link}")
            endif()
        endforeach()
        math(EXPR _count "${_count} + 1")
    endforeach()
    if(_count EQUAL 0)
        message(FATAL_ERROR "AURALIS_PRIVATE_PLUGINS_DIR（${_root}）裡沒有外掛：每個外掛是一個有 CMakeLists.txt 的子資料夾")
    endif()
    message(STATUS "研究用外掛（只在這個開發建置）：${_count} 個")
endfunction()
