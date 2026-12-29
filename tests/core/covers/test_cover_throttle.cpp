// 播放中暫緩背景工作時的封面讀取（AC-32-3）：一次只讀一個，但都會讀完。
#include "covers/cover_image_provider.h"
#include "covers/cover_service_impl.h"
#include "test_qt_app.h"

#include <catch2/catch_test_macros.hpp>

#include <QObject>
#include <QQuickImageResponse>
#include <QTest>

using namespace auralis::core;

TEST_CASE("AC-32-3：暫緩時封面一次讀一個、排隊的都會讀完，恢復後回到四個") {
    auralis::test::ensureQtApp("auralis_core_tests");
    const QString noDatabase;
    CoverServiceImpl covers(noDatabase); // 沒有資料庫：每次讀圖很快就回報錯誤
    CoverImageProvider provider(covers);
    CHECK(provider.threadLimit() == CoverImageProvider::kMaxThreads);

    int finished = 0;
    const auto request = [&](int count) {
        for (int i = 0; i < count; ++i) {
            QQuickImageResponse* response =
                provider.requestImageResponse(QStringLiteral("x"), QSize(48, 48));
            QObject::connect(response, &QQuickImageResponse::finished, response,
                             [&finished, response] {
                                 ++finished;
                                 response->deleteLater();
                             });
        }
    };
    request(20);
    provider.setThrottled(true); // 還有封面在排隊時切換
    CHECK(provider.threadLimit() == 1);
    request(20);
    CHECK(QTest::qWaitFor([&] { return finished == 40; }, 10000));

    request(20);
    provider.setThrottled(false);
    CHECK(provider.threadLimit() == CoverImageProvider::kMaxThreads);
    CHECK(QTest::qWaitFor([&] { return finished == 60; }, 10000));
}
