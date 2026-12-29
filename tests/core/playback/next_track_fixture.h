// 播放服務的下一首測試（T-229、T-252）共用的零件：開檔可以停住或失敗的音源工廠，
// 與記下播過哪幾首、跳過哪幾首的服務。只給測試的 .cpp include。
#pragma once

#include "output_fixture.h"

#include "../audio/stall_source.h"

#include <catch2/catch_test_macros.hpp>

#include <set>

using auralis::PlaybackService;
using auralis::test::Gate;
using auralis::test::SourceCount;
using auralis::test::StallSource;
using auralis::test::StallTrack;
using auralis::test::waitUntil;
using RepeatMode = PlaybackService::RepeatMode;

namespace {

/// 副檔名 .nxt：gated 那首開檔停在 gate，broken 裡的開不了；記下每首開了幾次與沒關的音源。
class NextFactory final : public auralis::ISourceFactory {
public:
    QString name() const override { return QStringLiteral("下一首測試"); }
    QStringList extensions() const override { return {QStringLiteral("nxt")}; }
    auralis::Result<std::unique_ptr<auralis::IAudioSource>> open(const QString& path) override {
        {
            const std::lock_guard lock(m_mutex);
            ++m_opens[path];
        }
        if (path == gated) {
            gate.pass();
        }
        if (broken.contains(path)) {
            return auralis::Error{QStringLiteral("檔案損毀"), 0, QStringLiteral("open")};
        }
        StallTrack track;
        track.data = tracks.at(path);
        if (path == slowRead) {
            track.readGates = {{8192, &earlyRead}, {16384, &lateRead}};
        }
        return std::unique_ptr<auralis::IAudioSource>(
            std::make_unique<StallSource>(std::move(track), count));
    }
    int opens(const TrackRef& track) const {
        const std::lock_guard lock(m_mutex);
        const auto it = m_opens.find(track.path);
        return it == m_opens.end() ? 0 : it->second;
    }

    // 測試在開始播放前填好；之後只讀
    std::map<QString, QByteArray> tracks;
    std::set<QString> broken;
    QString gated;
    Gate gate;
    /// 這首讀到第 8192、16384 個樣本框時各停一次（都在填滿緩衝之前）。
    QString slowRead;
    Gate earlyRead;
    Gate lateRead;
    SourceCount count;

private:
    mutable std::mutex m_mutex;
    std::map<QString, int> m_opens;
};

struct NextFixture {
    NextFixture() {
        f.sources.add(files);
        QObject::connect(&f.service, &PlaybackService::trackChanged, &f.service,
                         [this] { played << f.service.currentEntry()->track.path; });
        QObject::connect(&f.service, &PlaybackService::trackSkipped, &f.service,
                         [this](const TrackRef& track) { skipped << track.path; });
    }
    ~NextFixture() { // 中途失敗時解構服務會等開檔與開始播放
        files->gate.release();
        files->earlyRead.release();
        files->lateRead.release();
    }

    TrackRef add(const char* name, double seconds, bool broken = false) {
        const QString path = QString::fromLatin1(name) + QStringLiteral(".nxt");
        files->tracks[path] =
            makeNoise(cd(), static_cast<int>(44100 * seconds), static_cast<quint32>(name[0]));
        if (broken) {
            files->broken.insert(path);
        }
        return TrackRef{path, 0};
    }
    /// 從頭播 list，等下一首（gated）真的卡在開檔。
    void playUntilGated(const QList<TrackRef>& list, const TrackRef& gated) {
        files->gated = gated.path;
        f.service.playFrom(list, 0);
        f.service.waitForStart();
        REQUIRE(f.service.state() == State::Playing);
        REQUIRE(waitUntil([&] { return files->gate.entered.load(); }));
    }
    QByteArray data(const TrackRef& track) const { return files->tracks.at(track.path); }
    bool untilStopped() {
        return f.drive([&] { return f.service.state() == State::Stopped; });
    }

    std::shared_ptr<NextFactory> files = std::make_shared<NextFactory>();
    QStringList played;
    QStringList skipped;
    Fixture f;
};

} // namespace
