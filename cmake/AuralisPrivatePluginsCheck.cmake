# 主程式包的打包後檢查：研究用外掛不在包裡（T-131，US-22 AC-22-2）。
# 打包時由 cmake/AuralisPackaging.cmake 的 install(CODE) include；ctest 用假的包資料夾以 -P 測
# （boundary.private_plugins_package_check）。
#   AURALIS_PACKAGE_ROOT：包的根目錄
#   AURALIS_OFFICIAL_IDS：這次建置的官方外掛 id（逗號分隔）
#   AURALIS_PRIVATE_MARKERS：建置設定的研究用外掛 id 與資料夾路徑（逗號分隔，沒有時是空字串）
# 規則：
# 1. plugins\ 底下有 plugin.json 的資料夾只能是官方外掛（Qt 自己的外掛資料夾沒有 plugin.json，不看）。
# 2. 包裡任何檔案的路徑都不含研究用外掛的 id。
# 3. 包裡的文字檔（DLL、exe 以外，4 MiB 以下）不含研究用外掛資料夾的路徑（/ 與 \ 兩種寫法，不分大小寫）。
# -P 執行時沒有專案的政策設定（IN_LIST 要 CMP0057），只在這個檔案裡用 3.28 的政策
cmake_policy(PUSH)
cmake_policy(VERSION 3.28)
string(REPLACE "," ";" _auralis_official "${AURALIS_OFFICIAL_IDS}")
string(REPLACE "," ";" _auralis_markers "${AURALIS_PRIVATE_MARKERS}")
set(_auralis_private_ids "")
set(_auralis_private_paths "")
foreach(_auralis_marker IN LISTS _auralis_markers)
    if(_auralis_marker MATCHES "[/\\\\]")
        string(REPLACE "\\" "/" _auralis_marker "${_auralis_marker}")
        string(REGEX REPLACE "/+$" "" _auralis_marker "${_auralis_marker}")
        string(TOLOWER "${_auralis_marker}" _auralis_slash)
        string(REPLACE "/" "\\" _auralis_back "${_auralis_slash}")
        list(APPEND _auralis_private_paths "${_auralis_slash}" "${_auralis_back}")
    elseif(NOT _auralis_marker STREQUAL "")
        list(APPEND _auralis_private_ids "${_auralis_marker}")
    endif()
endforeach()

file(GLOB _auralis_manifests "${AURALIS_PACKAGE_ROOT}/plugins/*/plugin.json")
foreach(_auralis_manifest IN LISTS _auralis_manifests)
    get_filename_component(_auralis_dir "${_auralis_manifest}" DIRECTORY)
    get_filename_component(_auralis_id "${_auralis_dir}" NAME)
    if(NOT _auralis_id IN_LIST _auralis_official)
        message(FATAL_ERROR "打包內容有不是官方的外掛 plugins/${_auralis_id}（研究用外掛不能進發佈物，US-22）")
    endif()
endforeach()

if(_auralis_private_ids OR _auralis_private_paths)
    file(GLOB_RECURSE _auralis_files RELATIVE "${AURALIS_PACKAGE_ROOT}" "${AURALIS_PACKAGE_ROOT}/*")
    foreach(_auralis_file IN LISTS _auralis_files)
        string(TOLOWER "${_auralis_file}" _auralis_file_lower)
        foreach(_auralis_id IN LISTS _auralis_private_ids)
            string(TOLOWER "${_auralis_id}" _auralis_id_lower)
            string(FIND "${_auralis_file_lower}" "${_auralis_id_lower}" _auralis_at)
            if(_auralis_at GREATER_EQUAL 0)
                message(FATAL_ERROR "打包內容有研究用外掛 ${_auralis_id} 的檔案：${_auralis_file}（US-22）")
            endif()
        endforeach()
        if(NOT _auralis_private_paths OR _auralis_file_lower MATCHES "\\.(dll|exe)$")
            continue()
        endif()
        file(SIZE "${AURALIS_PACKAGE_ROOT}/${_auralis_file}" _auralis_size)
        if(_auralis_size GREATER 4194304)
            continue()
        endif()
        file(READ "${AURALIS_PACKAGE_ROOT}/${_auralis_file}" _auralis_text)
        string(TOLOWER "${_auralis_text}" _auralis_text)
        foreach(_auralis_path IN LISTS _auralis_private_paths)
            string(FIND "${_auralis_text}" "${_auralis_path}" _auralis_at)
            if(_auralis_at GREATER_EQUAL 0)
                message(FATAL_ERROR "打包內容的 ${_auralis_file} 有研究用外掛資料夾的路徑（US-22）")
            endif()
        endforeach()
    endforeach()
endif()
cmake_policy(POP)
