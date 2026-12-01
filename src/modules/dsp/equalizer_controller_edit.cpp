// EqualizerController 改單一欄位的部分（每次修改即寫入，AC-21-1、AC-21-3、AC-21-5）。
#include "equalizer_controller.h"

namespace auralis::mod::dsp {

namespace {

EqFilterType typeFromIndex(int index) {
    switch (index) {
    case 1:
        return EqFilterType::LowShelf;
    case 2:
        return EqFilterType::HighShelf;
    default:
        break;
    }
    return EqFilterType::Peak;
}

} // namespace

bool EqualizerController::commitValues(const EqValues& values) {
    StoredPreset* preset = findPreset(m_currentId);
    if (preset == nullptr || !validValues(values)) {
        return false;
    }
    if (values == m_values) {
        return true;
    }
    m_values = values;
    preset->values = values;
    applyToPlayback();
    emit valuesChanged();
    emit playbackChanged();
    // 寫入失敗也保留畫面上的值：下一次修改整組再寫一次
    auto saved = m_store.update(preset->id, values);
    if (!saved) {
        setSaveError(saved.error());
    } else {
        setSaveError(QString());
    }
    return true;
}

bool EqualizerController::setPreamp(double db) {
    EqValues values = m_values;
    values.preampDb = db;
    return validPreamp(db) && commitValues(values);
}

bool EqualizerController::setBandEnabled(int band, bool on) {
    if (band < 0 || band >= kBandCount) {
        return false;
    }
    EqValues values = m_values;
    values.bands[band].enabled = on;
    return commitValues(values);
}

bool EqualizerController::setBandType(int band, int typeIndex) {
    if (band < 0 || band >= kBandCount || typeIndex < 0 || typeIndex > 2) {
        return false;
    }
    EqValues values = m_values;
    values.bands[band].type = typeFromIndex(typeIndex);
    return commitValues(values);
}

bool EqualizerController::setBandFrequency(int band, double hz) {
    if (band < 0 || band >= kBandCount || !validFrequency(hz)) {
        return false;
    }
    EqValues values = m_values;
    values.bands[band].freqHz = hz;
    return commitValues(values);
}

bool EqualizerController::setBandGain(int band, double db) {
    if (band < 0 || band >= kBandCount || !validGain(db)) {
        return false;
    }
    EqValues values = m_values;
    values.bands[band].gainDb = db;
    return commitValues(values);
}

bool EqualizerController::setBandQ(int band, double q) {
    if (band < 0 || band >= kBandCount || !validQ(q)) {
        return false;
    }
    EqValues values = m_values;
    values.bands[band].q = q;
    return commitValues(values);
}

bool EqualizerController::applySuggestedPreamp() {
    return setPreamp(checkClipping(m_values).suggestedPreampDb);
}

} // namespace auralis::mod::dsp
