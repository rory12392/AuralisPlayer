#include "equalizer_controller.h"

#include <auralis/audio_processor.h>
#include <auralis/module_settings.h>

#include <QJSEngine>
#include <QLoggingCategory>
#include <QVariantMap>

#include <algorithm>
#include <utility>

Q_DECLARE_LOGGING_CATEGORY(lcDspProcessor)

namespace auralis::mod::dsp {

namespace {

EqualizerController* g_instance = nullptr;

const QString kEnabledKey = QStringLiteral("eqEnabled");
const QString kCurrentKey = QStringLiteral("currentPreset");

int indexFromType(EqFilterType type) {
    switch (type) {
    case EqFilterType::LowShelf:
        return 1;
    case EqFilterType::HighShelf:
        return 2;
    case EqFilterType::Peak:
        break;
    }
    return 0;
}

bool lessByName(const StoredPreset& a, const StoredPreset& b) {
    const int order = QString::localeAwareCompare(a.name, b.name);
    return order != 0 ? order < 0 : a.name < b.name;
}

} // namespace

EqualizerController::EqualizerController(ModuleSettings& settings, PlaybackService& playback,
                                         EqPresetStore& store, std::shared_ptr<EqShared> shared,
                                         ProcessorChain* processors, QObject* parent)
    : QObject(parent), m_settings(settings), m_playback(playback), m_store(store),
      m_shared(std::move(shared)), m_processors(processors) {
    m_enabled = m_settings.value(kEnabledKey, false).toBool();
    reload();
    connect(&m_playback, &PlaybackService::outputStatusChanged, this,
            &EqualizerController::refreshInput);
    connect(&m_playback, &PlaybackService::rateConversionChanged, this,
            &EqualizerController::refreshInput);
    connect(&m_playback, &PlaybackService::stateChanged, this, &EqualizerController::refreshInput);
    refreshInput();
}

EqualizerController::~EqualizerController() {
    if (g_instance == this) {
        g_instance = nullptr;
    }
}

void EqualizerController::reload() {
    auto loaded = m_store.load();
    m_presets.clear();
    m_unreadableNames.clear();
    if (loaded) {
        const PresetList& list = loaded.value();
        m_presets = list.presets;
        for (const QString& name : list.takenNames) {
            const bool readable =
                std::any_of(m_presets.begin(), m_presets.end(),
                            [&](const StoredPreset& p) { return p.name == name; });
            if (!readable) {
                m_unreadableNames.append(name);
            }
        }
        if (list.unreadable > 0) {
            qCWarning(lcDspProcessor) << "有" << list.unreadable << "組預設組讀不到，不顯示";
        }
    } else {
        qCWarning(lcDspProcessor) << "讀不到預設組：" << loaded.error().message;
    }
    std::sort(m_presets.begin(), m_presets.end(), lessByName);
    const qint64 wanted = m_settings.value(kCurrentKey, 0).toLongLong();
    const StoredPreset* found = findPreset(wanted);
    m_currentId = found != nullptr ? found->id : 0;
    m_values = found != nullptr ? found->values : flatValues();
    applyToPlayback();
}

void EqualizerController::applyToPlayback() {
    m_shared->publish(m_values);
    m_shared->setEnabled(m_enabled);
    // 處理器在寫進環形緩衝（長度照解碼超前設定，0.5–2 秒）之前執行，所以要「0.2 秒內聽得到」
    // （AC-21-6）還要請引擎收回緩衝尾端重做。先發佈設定再請求；連續請求由核心合併，拖曳時不用自己節流
    if (m_processors != nullptr) {
        m_processors->requestRedo();
    }
}

StoredPreset* EqualizerController::findPreset(qint64 id) {
    for (StoredPreset& preset : m_presets) {
        if (preset.id == id) {
            return &preset;
        }
    }
    return nullptr;
}

void EqualizerController::setEnabled(bool on) {
    if (on == m_enabled) {
        return;
    }
    m_enabled = on;
    m_settings.setValue(kEnabledKey, on);
    applyToPlayback();
    emit enabledChanged();
}

QVariantList EqualizerController::presets() const {
    QVariantList list;
    list.append(QVariantMap{{QStringLiteral("id"), 0},
                            {QStringLiteral("name"), tr("平坦")},
                            {QStringLiteral("builtIn"), true}});
    for (const StoredPreset& preset : m_presets) {
        list.append(QVariantMap{{QStringLiteral("id"), preset.id},
                                {QStringLiteral("name"), preset.name},
                                {QStringLiteral("builtIn"), false}});
    }
    return list;
}

int EqualizerController::currentIndex() const {
    for (int i = 0; i < m_presets.size(); ++i) {
        if (m_presets[i].id == m_currentId) {
            return i + 1;
        }
    }
    return 0;
}

QString EqualizerController::currentName() const {
    const int index = currentIndex();
    return index == 0 ? tr("平坦") : m_presets[index - 1].name;
}

QVariantList EqualizerController::bands() const {
    const QList<int> skipped = bandsAtOrAboveNyquist(m_values, m_input.rate);
    QVariantList list;
    for (int i = 0; i < kBandCount; ++i) {
        const EqBand& band = m_values.bands[i];
        list.append(QVariantMap{{QStringLiteral("enabled"), band.enabled},
                                {QStringLiteral("typeIndex"), indexFromType(band.type)},
                                {QStringLiteral("freq"), band.freqHz},
                                {QStringLiteral("gain"), band.gainDb},
                                {QStringLiteral("q"), band.q},
                                {QStringLiteral("skipped"), skipped.contains(i)}});
    }
    return list;
}

QVariantList EqualizerController::typeOptions() const {
    QVariantList list;
    for (const QString& text : {tr("峰值"), tr("低架"), tr("高架")}) {
        list.append(QVariantMap{{QStringLiteral("text"), text}});
    }
    return list;
}

double EqualizerController::maxBoost() const {
    return checkClipping(m_values).maxBoostDb;
}

bool EqualizerController::mayClip() const {
    return checkClipping(m_values).mayClip;
}

double EqualizerController::suggestedPreamp() const {
    return checkClipping(m_values).suggestedPreampDb;
}

QVariantList EqualizerController::skippedBands() const {
    QVariantList list;
    for (const int band : bandsAtOrAboveNyquist(m_values, m_input.rate)) {
        list.append(band + 1);
    }
    return list;
}

QStringList EqualizerController::takenNames() const {
    QStringList names = m_unreadableNames;
    names.append(tr("平坦"));
    for (const StoredPreset& preset : m_presets) {
        names.append(preset.name);
    }
    return names;
}

void EqualizerController::switchTo(qint64 id) {
    const StoredPreset* found = findPreset(id);
    m_currentId = found != nullptr ? found->id : 0;
    m_values = found != nullptr ? found->values : flatValues();
    m_settings.setValue(kCurrentKey, m_currentId);
    applyToPlayback();
    emit presetsChanged();
    emit valuesChanged();
    emit playbackChanged(); // 略過的段跟著目前預設組的頻率變
}

void EqualizerController::selectPreset(int index) {
    if (index == 0) {
        switchTo(0);
    } else if (index > 0 && index <= m_presets.size()) {
        switchTo(m_presets[index - 1].id);
    }
}

bool EqualizerController::addPreset() {
    return addPresetFrom(tr("新預設組"), m_values).hasValue();
}

Result<qint64> EqualizerController::addPresetFrom(const QString& baseName, const EqValues& values) {
    if (!validValues(values)) {
        return Error{QStringLiteral("預設組的值超出範圍或不是有限數值"), 0,
                     QStringLiteral("EqualizerController::addPresetFrom")};
    }
    const QString base = baseName.trimmed().isEmpty() ? tr("新預設組") : baseName.trimmed();
    const QString name = uniqueName(base, takenNames());
    auto inserted = m_store.insert(name, values);
    if (!inserted) {
        setSaveError(inserted.error());
        return inserted.error();
    }
    setSaveError(QString());
    m_presets.append({inserted.value(), name, values});
    std::sort(m_presets.begin(), m_presets.end(), lessByName);
    switchTo(inserted.value());
    return inserted.value();
}

QString EqualizerController::renamePreset(const QString& name) {
    StoredPreset* preset = findPreset(m_currentId);
    if (preset == nullptr) {
        return tr("「平坦」不能修改。要調整時先按「新增預設組」。");
    }
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return tr("名稱不能空白。");
    }
    if (trimmed == preset->name) {
        return {};
    }
    if (takenNames().contains(trimmed)) {
        return tr("已經有叫「%1」的預設組。").arg(trimmed);
    }
    auto renamed = m_store.rename(preset->id, trimmed);
    if (!renamed) {
        setSaveError(renamed.error());
        return {};
    }
    setSaveError(QString());
    preset->name = trimmed;
    std::sort(m_presets.begin(), m_presets.end(), lessByName);
    emit presetsChanged();
    return {};
}

bool EqualizerController::removePreset() {
    if (findPreset(m_currentId) == nullptr) {
        return false;
    }
    auto removed = m_store.remove(m_currentId);
    if (!removed) {
        setSaveError(removed.error());
        return false;
    }
    setSaveError(QString());
    const qint64 id = m_currentId;
    m_presets.erase(std::remove_if(m_presets.begin(), m_presets.end(),
                                   [id](const StoredPreset& p) { return p.id == id; }),
                    m_presets.end());
    // 刪掉的是目前預設組：退回「平坦」並關閉等化器（其他設定不動）
    setEnabled(false);
    switchTo(0);
    return true;
}

void EqualizerController::setSaveError(const Error& error) {
    qCWarning(lcDspProcessor) << "預設組寫入失敗：" << error.message;
    const bool busy = error.message.contains(QLatin1String("locked")) ||
                      error.message.contains(QLatin1String("busy"));
    setSaveError(busy ? tr("資料庫被其他程式鎖住") : tr("無法寫入資料庫"));
}

void EqualizerController::setSaveError(const QString& reason) {
    if (reason != m_saveError) {
        m_saveError = reason;
        emit saveErrorChanged();
    }
}

void EqualizerController::refreshInput() {
    EqInput input = m_input;
    if (m_playback.state() == PlaybackService::State::Stopped) {
        input = {};
    } else if (const auto current =
                   eqInputFromStatus(m_playback.outputStatus(), m_playback.rateConversion())) {
        input = *current;
    }
    if (!(input == m_input)) {
        m_input = input;
        emit playbackChanged();
        emit valuesChanged(); // bands 的 skipped 跟著變
    }
}

void EqualizerController::setInstance(EqualizerController* instance) {
    g_instance = instance;
}

EqualizerController* EqualizerController::create(QQmlEngine*, QJSEngine*) {
    Q_ASSERT_X(g_instance, "EqualizerController", "模組要在載入區塊前呼叫 setInstance");
    QJSEngine::setObjectOwnership(g_instance, QJSEngine::CppOwnership);
    return g_instance;
}

} // namespace auralis::mod::dsp
