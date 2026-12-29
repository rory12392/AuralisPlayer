#pragma once

#include "fake_outputs.h"

#include <QObject>
#include <QString>
#include <QStringList>

namespace auralis::test {

/// 讓 QML 測試讀寫假的輸出清單（fakeOutputs）：選過哪些裝置、指定被佔用的裝置。
class OutputsProbe : public QObject {
    Q_OBJECT

public:
    explicit OutputsProbe(FakeOutputs& outputs) : m_outputs(outputs) {}
    Q_INVOKABLE QStringList selected() const { return m_outputs.selected; }
    Q_INVOKABLE void setBusy(const QString& deviceId) { m_outputs.busy.insert(deviceId); }
    /// 換成名稱很長的八個裝置（tst_output_panel）；reset 還原。
    Q_INVOKABLE void setLongDevices() {
        m_outputs.options.clear();
        for (int i = 0; i < 8; ++i) {
            m_outputs.options.append(
                {i < 4 ? QStringLiteral("WASAPI 獨占") : QStringLiteral("WASAPI 共享"),
                 QStringLiteral("long%1").arg(i),
                 QStringLiteral("Speakers %1 (Very Long Manufacturer Name USB Digital Interface "
                                "Gen2 High Definition Audio Device)")
                     .arg(i + 1),
                 i < 4 ? QStringLiteral("位元完美，可原生 DSD")
                       : QStringLiteral("經 Windows 混音，非位元完美")});
        }
    }
    /// 還沒列舉到任何裝置（tst_command_palette_use）；reset 還原。
    Q_INVOKABLE void setNoDevices() { m_outputs.options.clear(); }
    /// 每個測試開始前：原本的三個裝置、沒有被佔用的、還沒選過。
    Q_INVOKABLE void reset() {
        m_outputs.options = FakeOutputs{}.options;
        m_outputs.busy.clear();
        m_outputs.selected.clear();
        m_outputs.current = {};
    }

private:
    FakeOutputs& m_outputs;
};

} // namespace auralis::test
