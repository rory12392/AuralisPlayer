# ASIO 外掛後端的測試（T-195，標籤 OUT）：假的 IASIO 驅動，只在 AURALIS_WITH_ASIO=ON 時建置。
# 切回 PCM 的退路直接測外掛的後端本體；--self-check --probe-output 的 ASIO 探測連主程式的 self_check.cpp。
if(NOT TARGET auralis_asio_impl)
    return()
endif()

add_executable(auralis_asio_tests
    test_asio_pcm_fallback.cpp
    ${PROJECT_SOURCE_DIR}/tests/app/test_self_check_asio_probe.cpp
    ${PROJECT_SOURCE_DIR}/src/app/self_check.cpp
    # 後端的 DoP 退路用 OUT 的 DopSink（外掛也是自己編一份）
    ${PROJECT_SOURCE_DIR}/src/modules/hires_output/dop_sink.cpp
    # 中文的測試名稱從命令列傳進來要是 UTF-8
    ../../utf8.manifest
)
target_link_libraries(auralis_asio_tests PRIVATE auralis_asio_impl auralis_core
    Catch2::Catch2WithMain Qt6::Quick)
# 假驅動在 OUT 模組的測試資料夾；self_check 的標頭在主程式資料夾
target_include_directories(auralis_asio_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/tests/modules/hires_output
    ${PROJECT_SOURCE_DIR}/src/app)
# self_check.cpp 讀 FFmpeg 的建置設定
find_package(FFMPEG REQUIRED)
target_include_directories(auralis_asio_tests PRIVATE ${FFMPEG_INCLUDE_DIRS})
target_link_directories(auralis_asio_tests PRIVATE ${FFMPEG_LIBRARY_DIRS})
target_link_libraries(auralis_asio_tests PRIVATE ${FFMPEG_LIBRARIES})
# IASIO 介面的宣告需要完整的 COM 標頭（interface 巨集）
set_source_files_properties(test_asio_pcm_fallback.cpp
    ${PROJECT_SOURCE_DIR}/tests/app/test_self_check_asio_probe.cpp
    PROPERTIES COMPILE_OPTIONS /UWIN32_LEAN_AND_MEAN)
catch_discover_tests(auralis_asio_tests
    DISCOVERY_MODE PRE_TEST
    DL_PATHS "${AURALIS_QT_BIN}"
    PROPERTIES LABELS OUT
)
