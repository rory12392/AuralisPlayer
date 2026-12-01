# 官方升頻外掛的測試（T-130，標籤 core）：直接載入外掛 DLL 呼叫 C 函式表，不連結主程式與 soxr。
add_executable(auralis_upsampler_tests
    spectrum.h
    test_upsampler_plugin.cpp
    test_upsampler_quality.cpp
    upsampler_fixture.h
    # 中文的測試名稱從命令列傳進來要是 UTF-8
    ../../utf8.manifest
)
target_link_libraries(auralis_upsampler_tests PRIVATE auralis::plugin_sdk Catch2::Catch2WithMain)
target_compile_definitions(auralis_upsampler_tests PRIVATE
    AURALIS_UPSAMPLER_DLL=L"$<TARGET_FILE:auralis_plugin_upsampler>")
add_dependencies(auralis_upsampler_tests auralis_plugin_upsampler)
catch_discover_tests(auralis_upsampler_tests
    DISCOVERY_MODE PRE_TEST
    PROPERTIES LABELS core
)

# 主程式把它當內建外掛載入：--self-check 的外掛清單有 AuralisUpsampler、已啟用、dsp 類型
add_test(NAME app.self_check_builtin_upsampler
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/check_builtin_upsampler.py
            $<TARGET_FILE:AuralisPlayer> "${AURALIS_TEST_TMP}/self-check-upsampler")
set_tests_properties(app.self_check_builtin_upsampler PROPERTIES LABELS core
    ENVIRONMENT_MODIFICATION "${AURALIS_TEST_ENV}")
