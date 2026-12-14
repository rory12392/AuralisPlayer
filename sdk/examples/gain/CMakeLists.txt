# SPDX-License-Identifier: GPL-3.0-only
# AuralisPlayer 外掛 SDK 範例：固定增益的處理器外掛。
# 可以單獨建置（cmake -S sdk/examples/gain -B <建置資料夾>），也能從主專案 add_subdirectory。
# 只用 sdk/include/ 的標頭，不連結主程式或核心的任何東西。
cmake_minimum_required(VERSION 3.21)
project(AuralisExampleGain VERSION 1.0.0 LANGUAGES CXX)

# SDK 標頭的位置；把範例複製到別處時改成你的 sdk/include/
set(AURALIS_SDK_INCLUDE_DIR "${CMAKE_CURRENT_LIST_DIR}/../../include"
    CACHE PATH "AuralisPlayer 外掛 SDK 的 include 資料夾")

add_library(ExampleGain SHARED gain.cpp)
target_include_directories(ExampleGain PRIVATE "${AURALIS_SDK_INCLUDE_DIR}")
target_compile_features(ExampleGain PRIVATE cxx_std_17)
if(MSVC)
    # SDK 標頭與這份原始碼的註解是 UTF-8
    target_compile_options(ExampleGain PRIVATE /utf-8)
endif()

# 建置結果就是一個可以匯入的外掛資料夾：<建置資料夾>/ExampleGain/（DLL 與 plugin.json），
# 資料夾名稱等於外掛 id。$<1:…> 讓 Visual Studio 等多設定的產生器不再多一層 Debug/、Release/
set_target_properties(ExampleGain PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_CURRENT_BINARY_DIR}/ExampleGain>")
add_custom_command(TARGET ExampleGain POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${CMAKE_CURRENT_LIST_DIR}/plugin.json" "$<TARGET_FILE_DIR:ExampleGain>/plugin.json"
    VERBATIM)
