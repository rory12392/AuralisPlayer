qt_add_executable(AuralisPlayer WIN32
    command_line.cpp
    command_line.h
    gui.cpp
    gui.h
    gui_hooks.cpp
    gui_hooks.h
    gui_screenshot.cpp
    gui_screenshot.h
    main.cpp
    play_entry.cpp
    play_entry.h
    process_guard.h
    self_check.cpp
    self_check.h
    smoothness_stats.cpp
    smoothness_stats.h
    single_instance.cpp
    single_instance.h
    soak.cpp
    soak.h
    startup_error.cpp
    startup_error.h
    AuralisPlayer.manifest
    AuralisPlayer.rc
)

qt_add_qml_module(AuralisPlayer
    URI Auralis.App
    VERSION 1.0
    QML_FILES Main.qml
)

# 離線算圖（AC-26-2）只有開發建置有：發佈設定（AURALIS_DEV_BUILD=OFF）不編進來，--render 不是認得的
# 選項（boundary.offline_render_dev_only）
if(AURALIS_DEV_BUILD)
    target_sources(AuralisPlayer PRIVATE
        offline_backend.cpp
        offline_backend.h
        offline_file.cpp
        offline_file.h
        offline_paths.cpp
        offline_paths.h
        offline_render.cpp
        offline_render.h
        # 播放負載量測（AC-32-7）
        playback_bench.cpp
        playback_bench.h
    )
    target_compile_definitions(AuralisPlayer PRIVATE AURALIS_DEV_BUILD)
endif()

target_compile_definitions(AuralisPlayer PRIVATE AURALIS_VERSION="${PROJECT_VERSION}")
if(AURALIS_DEV_UI)
    # 介面流暢度量測（AC-37-8）只有開發建置有
    target_sources(AuralisPlayer PRIVATE
        frame_probe.cpp
        frame_probe.h
        smoothness_bench.cpp
        smoothness_bench.h
        smoothness_runner.cpp
        smoothness_runner.h
    )
    target_compile_definitions(AuralisPlayer PRIVATE AURALIS_DEV_UI)
endif()
target_link_libraries(AuralisPlayer PRIVATE auralis_core auralis_ui auralis_uiplugin Qt6::Gui Qt6::Qml
    Qt6::Quick Qt6::QuickControls2)
auralis_link_modules(AuralisPlayer)
# 外掛管理比對用的官方外掛雜湊（建置時產生；T-103）
target_link_libraries(AuralisPlayer PRIVATE auralis_official_plugins)
# --self-check 印出 FFmpeg 的版本與建置設定（T-98）；FFMPEG_* 由 src/core 的 find_package(FFMPEG) 設定
target_include_directories(AuralisPlayer PRIVATE ${FFMPEG_INCLUDE_DIRS})
target_link_directories(AuralisPlayer PRIVATE ${FFMPEG_LIBRARY_DIRS})
target_link_libraries(AuralisPlayer PRIVATE ${FFMPEG_LIBRARIES})
