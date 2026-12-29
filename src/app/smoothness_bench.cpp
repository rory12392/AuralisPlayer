#include "smoothness_bench.h"

#include "modules/core_services.h"
#include "smoothness_runner.h"
#include "smoothness_stats.h"

#include <QEventLoop>
#include <QJsonArray>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QScreen>
#include <QTimer>
#include <QVariantAnimation>

#include <cmath>
#include <memory>
#include <utility>
#include <vector>

#include <windows.h>

#include <psapi.h>

namespace auralis::app {

namespace {

/// 每一項的第一次是暖機，不算進結果。
constexpr int kScrollRuns = 6;
constexpr int kScrollRunMs = 3000;
constexpr int kKeyRuns = 11;
constexpr int kRounds = 6;
constexpr int kBetweenRunsMs = 250;
constexpr int kPageSettleMs = 1000;
/// 面板開著這麼久再關：搜尋結果也到了，下一次才是從靜止開始。
constexpr int kPaletteOpenMs = 500;
constexpr int kStartupTimeoutMs = 60000;
constexpr int kIdleBeforeMemoryMs = 10000;

QString graphicsApiName(const QQuickWindow* window) {
    const auto api = window->rendererInterface()->graphicsApi();
    switch (api) {
    case QSGRendererInterface::Direct3D11:
        return QStringLiteral("Direct3D 11");
    case QSGRendererInterface::Direct3D12:
        return QStringLiteral("Direct3D 12");
    case QSGRendererInterface::Software:
        return QStringLiteral("Software");
    default:
        return QStringLiteral("其他（%1）").arg(static_cast<int>(api));
    }
}

/// 行程從建立到現在的毫秒數（含 main 之前載入 DLL 的時間）。
double processAgeMs() {
    FILETIME created{};
    FILETIME unused{};
    FILETIME now{};
    GetProcessTimes(GetCurrentProcess(), &created, &unused, &unused, &unused);
    GetSystemTimePreciseAsFileTime(&now);
    const auto ticks = [](const FILETIME& time) {
        return static_cast<qint64>((static_cast<quint64>(time.dwHighDateTime) << 32) |
                                   time.dwLowDateTime);
    };
    return static_cast<double>(ticks(now) - ticks(created)) / 1e4;
}

class SmoothnessBench {
public:
    SmoothnessBench(QQuickWindow* window, core::CoreServices& services, SmoothnessOptions options,
                    const QElapsedTimer& sinceStart)
        : m_run(window, services), m_options(std::move(options)), m_sinceStart(sinceStart) {
        if (m_options.part == QLatin1String("startup")) {
            // 第一個畫面在進入事件迴圈後馬上就到，所以現在就開始看
            m_run.probe().watch({[] { return true; }, listShown("albumGrid")});
        }
    }

    QJsonObject run() {
        if (m_options.part == QLatin1String("startup")) {
            startup();
        } else {
            measureParts();
        }
        const QQuickWindow* window = m_run.window();
        m_result.insert(QStringLiteral("part"), m_options.part);
        m_result.insert(QStringLiteral("size"),
                        QStringLiteral("%1x%2").arg(window->width()).arg(window->height()));
        m_result.insert(QStringLiteral("devicePixelRatio"), window->devicePixelRatio());
        m_result.insert(QStringLiteral("refreshHz"), window->screen()->refreshRate());
        m_result.insert(QStringLiteral("graphicsApi"), graphicsApiName(window));
        m_result.insert(QStringLiteral("items"), m_items);
        if (!m_run.error().isEmpty()) {
            m_result.insert(QStringLiteral("error"), m_run.error());
        }
        return m_result;
    }

private:
    void measureParts() {
        const bool playing = !m_options.play.isEmpty();
        if (playing && !m_run.beginPlaying(m_options.play)) {
            return;
        }
        // 上一次沒量完時會停在別的分頁
        m_run.services().navigator.open(QStringLiteral("library/albums"), {});
        if (m_run.ready("albumGrid")) {
            if (m_options.part == QLatin1String("scroll")) {
                scrollAll();
            } else if (m_run.activate()) {
                if (m_options.part == QLatin1String("keys")) {
                    keys();
                } else if (m_options.part == QLatin1String("pages")) {
                    libraryPages();
                    topTabs();
                } else {
                    palette();
                }
            }
        }
        if (playing) {
            m_result.insert(QStringLiteral("playback"), m_run.endPlaying());
        }
    }

    void openTracks() { m_run.services().navigator.open(QStringLiteral("library/tracks"), {}); }

    // ---- 捲動 ----

    /// 專輯頁檢視方式的第幾個：封面牆、清單、詳細。
    void setAlbumsView(int index) {
        if (QQuickItem* control = m_run.item("albumsView")) {
            QMetaObject::invokeMethod(control, "activated", Q_ARG(int, index));
        }
    }

    void scrollAll() {
        const std::pair<const char*, QString> albumViews[] = {
            {"albumGrid", QStringLiteral("封面牆")},
            {"albumList", QStringLiteral("專輯清單")},
            {"albumDetailList", QStringLiteral("專輯詳細")}};
        int index = 0;
        for (const auto& [list, name] : albumViews) {
            setAlbumsView(index++);
            scroll(list, name);
        }
        // 檢視方式會存進設定：還原成封面牆，之後的量測才找得到它
        setAlbumsView(0);
        openTracks();
        scroll("libraryTrackList", QStringLiteral("所有曲目"));
    }

    /// 等速捲動：用動畫每一幀推 contentY（和滑動後的慣性捲動同一種驅動）。位置照時間算，掉幀時
    /// 下一幀會多捲一點。每次從上一次停的地方接著捲，到底就往回，盡量都是還沒建立過的列。
    void scroll(const char* listName, const QString& name) {
        if (!m_run.ready(listName)) {
            return;
        }
        QQuickItem* list = m_run.item(listName);
        const double minY = list->property("originY").toDouble();
        const double range = list->property("contentHeight").toDouble() - list->height();
        if (range <= 0) {
            m_run.fail(QStringLiteral("%1：內容太少，捲不動").arg(name));
            return;
        }
        const double distance = m_options.speed * kScrollRunMs / 1000.0;
        std::vector<FrameStats> runs;
        for (int i = 0; i < kScrollRuns && !m_run.closed(); ++i) {
            QVariantAnimation animation;
            animation.setStartValue(distance * i);
            animation.setEndValue(distance * (i + 1));
            animation.setDuration(kScrollRunMs);
            QObject::connect(&animation, &QVariantAnimation::valueChanged, list,
                             [list, minY, range](const QVariant& value) {
                                 const double at = std::fmod(value.toDouble(), 2 * range);
                                 list->setProperty("contentY",
                                                   minY + (at <= range ? at : 2 * range - at));
                             });
            QEventLoop loop;
            QObject::connect(&animation, &QVariantAnimation::finished, &loop, &QEventLoop::quit);
            m_run.probe().startRecording();
            animation.start();
            loop.exec();
            runs.push_back(
                frameStats(m_run.probe().stopRecording(), m_run.window()->screen()->refreshRate()));
            m_run.wait(kBetweenRunsMs);
        }
        QJsonObject json = scrollJson(runs);
        json.insert(QStringLiteral("name"), name);
        json.insert(QStringLiteral("count"), list->property("count").toInt());
        json.insert(QStringLiteral("pxPerSecond"), m_options.speed);
        m_items.append(json);
    }

    // ---- 按鍵到畫面 ----

    /// 在清單上按同一個鍵，等目前的那一列換了。
    void listKey(const char* listName, int key, const QString& name) {
        QQuickItem* list = m_run.item(listName);
        const auto current = [list] {
            return list->property("currentIndex").toInt();
        };
        ResponseSeries series{name};
        list->forceActiveFocus();
        for (int i = 0; i < kKeyRuns; ++i) {
            m_run.press({key}, {[current, before = current()] {
                            return current() != before;
                        }},
                        {&series});
        }
        m_items.append(series.json(kMaxResponseMs));
    }

    void keys() {
        listKey("albumGrid", Qt::Key_Right, QStringLiteral("封面牆 →"));
        listKey("albumGrid", Qt::Key_Down, QStringLiteral("封面牆 ↓"));
        playPause();
        openTracks();
        if (m_run.ready("libraryTrackList")) {
            listKey("libraryTrackList", Qt::Key_Down, QStringLiteral("所有曲目 ↓"));
            listKey("libraryTrackList", Qt::Key_Up, QStringLiteral("所有曲目 ↑"));
        }
    }

    struct Page {
        QString name;
        /// 標示目前位置的元件：側欄的列、上排的分頁。
        const char* mark;
        std::function<bool()> contentShown;
    };

    /// 每一輪照 steps（按哪個鍵、會到第幾頁）走一遍；記兩個時間：目前位置的標示換了、那一頁的
    /// 內容出現。只有前者有目標。
    void walk(const std::vector<Page>& pages,
              const std::vector<std::pair<KeyPress, std::size_t>>& steps) {
        std::vector<ResponseSeries> marked;
        std::vector<ResponseSeries> filled;
        for (const Page& page : pages) {
            marked.push_back({QStringLiteral("切到") + page.name});
            filled.push_back({QStringLiteral("切到%1（內容出現）").arg(page.name)});
        }
        for (int round = 0; round < kRounds; ++round) {
            for (const auto& [key, to] : steps) {
                const QQuickItem* mark = m_run.item(pages[to].mark);
                if (mark == nullptr) {
                    m_run.fail(QStringLiteral("找不到 %1").arg(QLatin1String(pages[to].mark)));
                    return;
                }
                // 上一頁的內容分批載入完再按，量到的才是這一次切頁
                m_run.wait(kPageSettleMs);
                m_run.press(
                    key,
                    {[mark] { return mark->property("current").toBool(); }, pages[to].contentShown},
                    {&marked[to], &filled[to]});
            }
        }
        for (std::size_t i = 0; i < pages.size(); ++i) {
            m_items.append(marked[i].json(kMaxResponseMs));
            m_items.append(filled[i].json(0));
        }
    }

    std::function<bool()> listShown(const char* name) {
        return [this, name] {
            return m_run.shown(name);
        };
    }

    std::function<bool()> visible(const char* name) {
        return [this, name] {
            const QQuickItem* content = m_run.item(name);
            return content != nullptr && content->isVisible();
        };
    }

    void libraryPages() {
        const KeyPress next{Qt::Key_Tab, Qt::ControlModifier};
        walk({{QStringLiteral("專輯"), "librarySidebar-albums", listShown("albumGrid")},
              {QStringLiteral("藝人"), "librarySidebar-artists", listShown("artistList")},
              {QStringLiteral("資料夾"), "librarySidebar-folders", listShown("folderTree")},
              {QStringLiteral("所有曲目"), "librarySidebar-tracks", listShown("libraryTrackList")}},
             {{next, 1}, {next, 2}, {next, 3}, {next, 0}});
    }

    void topTabs() {
        if (QQuickItem* music = m_run.item("topTab-music")) {
            music->forceActiveFocus(Qt::TabFocusReason);
        }
        walk(
            {{QStringLiteral("音樂"), "topTab-music", listShown("albumGrid")},
             {QStringLiteral("訊號"), "topTab-signal", visible("signalPagePath")},
             {QStringLiteral("設定"), "topTab-settings", visible("settingsContent")}},
            {{{Qt::Key_Right}, 1}, {{Qt::Key_Right}, 2}, {{Qt::Key_Left}, 1}, {{Qt::Key_Left}, 0}});
    }

    void playPause() {
        const QQuickItem* button = m_run.item("playButton");
        QQuickItem* grid = m_run.item("albumGrid");
        if (m_options.play.isEmpty() || button == nullptr || grid == nullptr) {
            m_run.fail(QStringLiteral("量空白鍵要有 --bench-play，而且播放鍵與封面牆在畫面上"));
            return;
        }
        grid->forceActiveFocus();
        const auto icon = [button](const char* name) {
            return [button, name] {
                return button->property("iconName").toString() == QLatin1String(name);
            };
        };
        const KeyPress space{Qt::Key_Space, Qt::NoModifier, QStringLiteral(" ")};
        ResponseSeries pause{QStringLiteral("空白鍵 暫停")};
        ResponseSeries resume{QStringLiteral("空白鍵 播放")};
        for (int i = 0; i < kRounds; ++i) {
            m_run.press(space, {icon("play")}, {&pause});
            m_run.press(space, {icon("pause")}, {&resume});
        }
        m_items.append(pause.json(kMaxResponseMs));
        m_items.append(resume.json(kMaxResponseMs));
    }

    // ---- 指令面板 ----

    /// 面板的輸入框有焦點、看得到，裡面的字是 text。
    std::function<bool()> typing(const QString& text) {
        return [this, text] {
            const QQuickItem* field = m_run.window()->activeFocusItem();
            return field != nullptr && field->objectName() == QLatin1String("paletteField") &&
                   field->isVisible() && field->property("text").toString() == text;
        };
    }

    void palette() {
        // 封面牆會把字母拿去跳轉，所以在所有曲目頁打字
        openTracks();
        if (!m_run.ready("libraryTrackList")) {
            return;
        }
        m_run.item("libraryTrackList")->forceActiveFocus();
        const std::pair<QString, KeyPress> openings[] = {
            {QStringLiteral("Ctrl+K 開啟指令面板"), {Qt::Key_K, Qt::ControlModifier}},
            {QStringLiteral("直接打字開啟指令面板"),
             {Qt::Key_M, Qt::NoModifier, QStringLiteral("m")}}};
        for (const auto& [name, key] : openings) {
            ResponseSeries series{name};
            for (int i = 0; i < kKeyRuns; ++i) {
                m_run.press(key, {typing(key.text)}, {&series});
                m_run.wait(kPaletteOpenMs);
                m_run.send({Qt::Key_Escape});
            }
            m_items.append(series.json(kMaxResponseMs));
        }
    }

    // ---- 啟動與記憶體 ----

    void startup() {
        const FrameProbe& probe = m_run.probe();
        if (!m_run.waitUntil([&probe] { return probe.reached(); }, kStartupTimeoutMs)) {
            m_run.fail(QStringLiteral("等不到第一個畫面或專輯"));
            return;
        }
        const std::vector<qint64> times = probe.reachedNs();
        // 探針的時間軸換成從 main 開始算
        const double offset = static_cast<double>(m_sinceStart.nsecsElapsed() - probe.nowNs());
        const double beforeMain =
            processAgeMs() - static_cast<double>(m_sinceStart.nsecsElapsed()) / 1e6;
        m_run.wait(kIdleBeforeMemoryMs);
        PROCESS_MEMORY_COUNTERS_EX memory{};
        GetProcessMemoryInfo(GetCurrentProcess(),
                             reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
        constexpr double kMb = 1024.0 * 1024.0;
        m_result.insert(
            QStringLiteral("startup"),
            QJsonObject{
                {QStringLiteral("beforeMainMs"), beforeMain},
                {QStringLiteral("firstFrameMs"), (static_cast<double>(times[0]) + offset) / 1e6},
                {QStringLiteral("albumsShownMs"), (static_cast<double>(times[1]) + offset) / 1e6},
                {QStringLiteral("idleWorkingSetMB"), memory.WorkingSetSize / kMb},
                {QStringLiteral("idlePrivateMB"), memory.PrivateUsage / kMb},
                {QStringLiteral("peakWorkingSetMB"), memory.PeakWorkingSetSize / kMb}});
    }

    SmoothnessRunner m_run;
    SmoothnessOptions m_options;
    QElapsedTimer m_sinceStart;
    QJsonArray m_items;
    QJsonObject m_result;
};

} // namespace

void startSmoothnessBench(QQuickWindow* window, core::CoreServices& services,
                          const SmoothnessOptions& options, const QElapsedTimer& sinceStart,
                          std::function<void(QJsonObject)> done) {
    auto bench = std::make_shared<SmoothnessBench>(window, services, options, sinceStart);
    // 量測要在事件迴圈裡跑
    QTimer::singleShot(0, window, [bench, done = std::move(done)] { done(bench->run()); });
}

} // namespace auralis::app
