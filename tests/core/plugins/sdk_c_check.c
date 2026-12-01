/* 外掛 SDK 的純 C 檢查（T-127，AC-20-0）：三個契約標頭要能用 C 編譯，
 * 一個只用 C 寫的外掛要填得出能力表；AURALIS_HAS_FIELD 對舊版（較小 structSize）的結構判斷正確。
 * 結束碼 0 表示全部通過，其他值是第幾項失敗。 */
#include <auralis_plugin/common.h>
#include <auralis_plugin/dsp.h>
#include <auralis_plugin/output.h>

#include <string.h>

static AuralisResult AURALIS_CALL fakeOutputFormat(const AuralisAudioFormat* source,
                                                   const AuralisDeviceCaps* caps,
                                                   AuralisAudioFormat* output) {
    if (source == NULL || caps == NULL || output == NULL || caps->rateCount == 0) {
        return AURALIS_ERR_INVALID_ARGUMENT;
    }
    *output = *source;
    output->structSize = (uint32_t)sizeof(AuralisAudioFormat);
    output->rate = caps->rates[caps->rateCount - 1];
    return AURALIS_OK;
}

static const AuralisRateConverterApi kConverter = {
    sizeof(AuralisRateConverterApi), fakeOutputFormat, NULL, NULL, NULL, NULL, NULL, NULL, NULL};

static const AuralisDspPluginApi kDsp = {sizeof(AuralisDspPluginApi), 0, NULL, &kConverter};

static const AuralisOutputPluginApi kOutput = {sizeof(AuralisOutputPluginApi),
                                               AURALIS_OUTPUT_NATIVE_DSD, NULL, NULL, NULL};

static const AuralisPluginInfo kInfo = {sizeof(AuralisPluginInfo), AURALIS_SDK_ABI_VERSION,
                                        "c-check", AURALIS_PLUGIN_TYPE_DSP, &kDsp};

int main(void) {
    const AuralisDspPluginApi* dsp = (const AuralisDspPluginApi*)kInfo.capability;
    const uint32_t rates[] = {44100u, 88200u, 176400u};
    const AuralisDeviceCaps caps = {sizeof(AuralisDeviceCaps), rates, 3u, 24u, 0u};
    AuralisAudioFormat source;
    AuralisAudioFormat output;
    AuralisPluginInfo old;

    if (kInfo.abiVersion != 2u || strcmp(kInfo.type, "dsp") != 0) {
        return 1;
    }
    memset(&source, 0, sizeof source);
    source.structSize = (uint32_t)sizeof source;
    source.rate = 44100u;
    source.channels = 2u;
    if (dsp->rateConverter->outputFormat(&source, &caps, &output) != AURALIS_OK ||
        output.rate != 176400u) {
        return 2;
    }
    /* 完整大小的結構每個欄位都有 */
    if (!AURALIS_HAS_FIELD(&kInfo, AuralisPluginInfo, capability) ||
        !AURALIS_HAS_FIELD(&kOutput, AuralisOutputPluginApi, backendApi)) {
        return 3;
    }
    /* 舊版的結構（只到 type）：capability 當成沒有 */
    old = kInfo;
    old.structSize = (uint32_t)AURALIS_SIZE_THROUGH(AuralisPluginInfo, type);
    if (AURALIS_HAS_FIELD(&old, AuralisPluginInfo, capability) ||
        !AURALIS_HAS_FIELD(&old, AuralisPluginInfo, type) ||
        old.structSize >= AURALIS_PLUGIN_INFO_MIN_SIZE) {
        return 4;
    }
    if ((kOutput.flags & AURALIS_OUTPUT_NATIVE_DSD) == 0u) {
        return 5;
    }
    return 0;
}
