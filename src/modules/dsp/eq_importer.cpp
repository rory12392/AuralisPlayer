#include "eq_importer.h"

#include "equalizer_controller.h"

#include <auralis/dialogs.h>
#include <auralis/text_decoder.h>

#include <QFile>
#include <QFileInfo>
#include <QJSEngine>
#include <QLoggingCategory>
#include <QPointer>
#include <QVariantMap>

Q_DECLARE_LOGGING_CATEGORY(lcDspProcessor)

namespace auralis::mod::dsp {

namespace {

EqImporter* g_instance = nullptr;

QString reasonText(AutoEqSkip reason) {
    switch (reason) {
    case AutoEqSkip::UnsupportedType:
        return EqImporter::tr("不支援的濾波器類型");
    case AutoEqSkip::TooManyBands:
        return EqImporter::tr("超過 10 段");
    case AutoEqSkip::OutOfRange:
        return EqImporter::tr("數值超出範圍");
    case AutoEqSkip::Unreadable:
        break;
    }
    return EqImporter::tr("無法解讀");
}

} // namespace

EqImporter::EqImporter(Dialogs& dialogs, EqualizerController& equalizer, QObject* parent)
    : QObject(parent), m_dialogs(dialogs), m_equalizer(equalizer) {}

QVariantList EqImporter::skippedLines() const {
    QVariantList list;
    for (const AutoEqSkippedLine& skipped : m_parse.skipped) {
        const QString text = skipped.text.size() > kMaxShownChars
                                 ? skipped.text.left(kMaxShownChars) + QStringLiteral("…")
                                 : skipped.text;
        list.append(QVariantMap{{QStringLiteral("line"), skipped.line},
                                {QStringLiteral("text"), text},
                                {QStringLiteral("reason"), reasonText(skipped.reason)}});
    }
    return list;
}

void EqImporter::choose() {
    QPointer<EqImporter> self(this);
    m_dialogs.chooseFiles(tr("匯入預設組"), {tr("參數文字檔 (*.txt)")},
                          [self](const QStringList& paths) {
                              if (self && !paths.isEmpty()) {
                                  self->importFile(paths.first());
                              }
                          });
}

bool EqImporter::importFile(const QString& path) {
    m_parse = {};
    m_presetName.clear();
    m_fileName = QFileInfo(path).fileName();

    // 只讀：唯讀開啟，先看大小再讀，最多讀上限多 1 個位元組（大小在開啟後才變大也擋得住）
    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly)) {
        qCWarning(lcDspProcessor) << "匯入預設組：無法開啟" << path << file.errorString();
        return fail(tr("無法讀取這個檔案"));
    }
    if (file.size() > kMaxFileBytes) {
        return fail(tr("檔案超過 64 KiB"));
    }
    return importFrom(file, path);
}

bool EqImporter::importFrom(QIODevice& device, const QString& path) {
    m_fileName = QFileInfo(path).fileName();
    // 讀到結尾或上限多 1 個位元組為止；途中失敗時 read() 先交出已讀到的部分、下一次才回 −1，
    // 所以一直讀到 0（結尾）才算讀完，不能把讀到一半的內容當成整個檔案
    QByteArray bytes(kMaxFileBytes + 1, Qt::Uninitialized);
    qint64 total = 0;
    while (total < bytes.size()) {
        const qint64 count = device.read(bytes.data() + total, bytes.size() - total);
        if (count < 0) {
            qCWarning(lcDspProcessor) << "匯入預設組：讀取失敗" << path << device.errorString();
            device.close();
            return fail(tr("無法讀取這個檔案"));
        }
        if (count == 0) {
            break;
        }
        total += count;
    }
    bytes.truncate(total);
    device.close();
    if (bytes.size() > kMaxFileBytes) {
        return fail(tr("檔案超過 64 KiB"));
    }

    const AutoEqParse parse = parseAutoEq(TextDecoder::decode(bytes).text);
    if (parse.bandCount == 0) {
        return fail(tr("沒有可匯入的濾波器"));
    }
    auto added = m_equalizer.addPresetFrom(QFileInfo(path).completeBaseName(), parse.values);
    if (!added) {
        // 寫入失敗的原因 Equalizer 已經寫進 saveError；這裡用同一句
        const QString reason = m_equalizer.saveError();
        return fail(reason.isEmpty() ? added.error().message : reason);
    }
    m_parse = parse;
    m_presetName = m_equalizer.currentName();
    m_failure.clear();
    m_status = QStringLiteral("success");
    emit resultChanged();
    return true;
}

void EqImporter::clear() {
    if (m_status.isEmpty()) {
        return;
    }
    m_parse = {};
    m_status.clear();
    m_presetName.clear();
    m_fileName.clear();
    m_failure.clear();
    emit resultChanged();
}

bool EqImporter::fail(const QString& reason) {
    m_parse = {};
    m_presetName.clear();
    m_failure = reason;
    m_status = QStringLiteral("failure");
    emit resultChanged();
    return false;
}

void EqImporter::setInstance(EqImporter* instance) {
    g_instance = instance;
}

EqImporter* EqImporter::create(QQmlEngine*, QJSEngine*) {
    Q_ASSERT_X(g_instance, "EqImporter", "模組要在載入區塊前呼叫 setInstance");
    QJSEngine::setObjectOwnership(g_instance, QJSEngine::CppOwnership);
    return g_instance;
}

} // namespace auralis::mod::dsp
