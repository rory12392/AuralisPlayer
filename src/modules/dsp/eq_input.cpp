#include "eq_input.h"

namespace auralis::mod::dsp {

std::optional<EqInput> eqInputFromStatus(const OutputStatus& status,
                                         const RateConversionStatus& conversion) {
    if (status.backend.isEmpty()) {
        return std::nullopt;
    }
    EqInput input;
    if (status.sourceFormat.dsdRate == 0) {
        input.rate = static_cast<int>(status.sourceFormat.rate);
    } else if (status.reasons.contains(QStringLiteral("DSD 轉 PCM"))) {
        input.rate = static_cast<int>(status.deviceFormat.rate);
    } else if (conversion.state == RateConversionStatus::State::DsdRemodulated) {
        input.rate = static_cast<int>(conversion.intermediateRate);
    } else {
        input.dsdPassthrough = true;
    }
    return input;
}

} // namespace auralis::mod::dsp
