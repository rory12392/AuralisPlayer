# 外掛 SDK 範例的載入測試（T-182，標籤 sdk）：建好 sdk/examples/gain 的 ExampleGain.dll，
# 走第三方匯入與載入，再用它的函式表處理樣本。範例只在 AURALIS_BUILD_SDK_EXAMPLES=ON 時有。
add_executable(auralis_sdk_tests
    test_sdk_example.cpp
    # 中文的測試名稱從命令列傳進來要是 UTF-8
    ../utf8.manifest
)
target_link_libraries(auralis_sdk_tests PRIVATE auralis_core Catch2::Catch2WithMain)
target_compile_definitions(auralis_sdk_tests PRIVATE AURALIS_TEST_TMP="${AURALIS_TEST_TMP}"
    AURALIS_SDK_EXAMPLE_DIR="$<TARGET_FILE_DIR:ExampleGain>")
add_dependencies(auralis_sdk_tests ExampleGain)
catch_discover_tests(auralis_sdk_tests
    DISCOVERY_MODE PRE_TEST
    DL_PATHS "${AURALIS_QT_BIN}"
    PROPERTIES LABELS sdk
)
