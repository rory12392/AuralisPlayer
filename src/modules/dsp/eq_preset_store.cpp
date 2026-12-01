#include "eq_preset_store.h"

#include <auralis/module_database.h>

#include <QDateTime>

namespace auralis::mod::dsp {

namespace {

Error invalidValues() {
    return Error{QStringLiteral("預設組的值超出範圍或不是有限數值"), 0,
                 QStringLiteral("EqPresetStore")};
}

qint64 nowMs() {
    return QDateTime::currentMSecsSinceEpoch();
}

} // namespace

EqPresetStore::EqPresetStore(ModuleDatabase& database) : m_database(database) {}

Result<PresetList> EqPresetStore::load() {
    auto rows = m_database.query(
        QStringLiteral("SELECT id, name, preamp_db, bands_json FROM eq_presets ORDER BY id"));
    if (!rows) {
        return rows.error();
    }
    PresetList list;
    for (const ModuleDatabase::Row& row : rows.value()) {
        if (row.size() != 4) {
            continue;
        }
        const QString name = row[1].toString();
        list.takenNames.append(name);
        bool preampOk = false;
        const double preamp = row[2].toDouble(&preampOk);
        const auto bands = decodeBands(row[3].toString());
        if (!preampOk || !validPreamp(preamp) || !bands) {
            ++list.unreadable;
            continue;
        }
        StoredPreset preset;
        preset.id = row[0].toLongLong();
        preset.name = name;
        preset.values.preampDb = preamp;
        preset.values.bands = *bands;
        list.presets.append(preset);
    }
    return list;
}

Result<qint64> EqPresetStore::insert(const QString& name, const EqValues& values) {
    if (!validValues(values)) {
        return invalidValues();
    }
    const qint64 now = nowMs();
    auto inserted = m_database.execute(
        QStringLiteral("INSERT INTO eq_presets(name, preamp_db, bands_json, created_at, "
                       "updated_at) VALUES (?, ?, ?, ?, ?)"),
        {name, values.preampDb, encodeBands(values), now, now});
    if (!inserted) {
        return inserted.error();
    }
    auto found =
        m_database.query(QStringLiteral("SELECT id FROM eq_presets WHERE name = ?"), {name});
    if (!found) {
        return found.error();
    }
    if (found.value().isEmpty() || found.value().front().isEmpty()) {
        return Error{QStringLiteral("新增的預設組找不到"), 0, QStringLiteral("EqPresetStore")};
    }
    return found.value().front().front().toLongLong();
}

Result<bool> EqPresetStore::update(qint64 id, const EqValues& values) {
    if (!validValues(values)) {
        return invalidValues();
    }
    auto changed = m_database.execute(
        QStringLiteral("UPDATE eq_presets SET preamp_db = ?, bands_json = ?, updated_at = ? "
                       "WHERE id = ?"),
        {values.preampDb, encodeBands(values), nowMs(), id});
    if (!changed) {
        return changed.error();
    }
    return changed.value() == 1;
}

Result<bool> EqPresetStore::rename(qint64 id, const QString& name) {
    auto changed = m_database.execute(
        QStringLiteral("UPDATE eq_presets SET name = ?, updated_at = ? WHERE id = ?"),
        {name, nowMs(), id});
    if (!changed) {
        return changed.error();
    }
    return changed.value() == 1;
}

Result<bool> EqPresetStore::remove(qint64 id) {
    auto changed = m_database.execute(QStringLiteral("DELETE FROM eq_presets WHERE id = ?"), {id});
    if (!changed) {
        return changed.error();
    }
    return changed.value() == 1;
}

} // namespace auralis::mod::dsp
