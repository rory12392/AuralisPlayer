// 日誌測試共用：可以停住的寫檔函式，收下寫出的內容。只給測試的 .cpp include。
#pragma once

#include "../audio/stall_source.h"

#include "logging/log_writer.h"

#include <QStringList>

#include <memory>
#include <mutex>

namespace auralis::test {

/// 每次寫出都先停在 gate（最多 10 秒，之後 gate.expired 是 true），再收下內容。
/// sink 自己也握著一份，放棄等待之後醒來時還在。
class GatedSink : public std::enable_shared_from_this<GatedSink> {
public:
    /// stuck 是 false 時一開始就放行。
    static std::shared_ptr<GatedSink> create(bool stuck) {
        auto sink = std::make_shared<GatedSink>();
        if (!stuck) {
            sink->gate.release();
        }
        return sink;
    }

    core::LogSink sink() {
        return [self = shared_from_this()](const QByteArray& lines) {
            self->gate.pass();
            const std::lock_guard lock(self->m_mutex);
            self->m_text += lines;
            ++self->m_batches;
        };
    }
    /// 收到的各行（不含換行）。
    QStringList lines() const {
        const std::lock_guard lock(m_mutex);
        return QString::fromUtf8(m_text).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    }
    int batches() const {
        const std::lock_guard lock(m_mutex);
        return m_batches;
    }

    Gate gate;

private:
    mutable std::mutex m_mutex;
    QByteArray m_text;
    int m_batches = 0;
};

} // namespace auralis::test
