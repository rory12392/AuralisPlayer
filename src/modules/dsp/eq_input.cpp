#include "eq_input.h"

namespace auralis::mod::dsp {

std::optional<EqInput> eqInputFromStatus(const OutputStatus& status) {
    if (status.backend.isEmpty()) {
        return std::nullopt;
    }
    EqInput input;
    if (status.sourceFormat.dsdRate == 0) {
        input.rate = static_cast<int>(status.sourceFormat.rate);
    } else if (status.reasons.contains(QStringLiteral("DSD 轉 PCM"))) {
        input.rate = static_cast<int>(status.deviceFormat.rate);
    } else {
        input.dsdPassthrough = true;
    }
    return input;
}

} // namespace auralis::mod::dsp
