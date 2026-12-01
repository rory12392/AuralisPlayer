#include "audio/processor_chain_impl.h"

#include <algorithm>

namespace auralis::core {

void ProcessorChainImpl::add(std::shared_ptr<IProcessorFactory> factory, int order) {
    if (!factory) {
        return;
    }
    std::lock_guard lock(m_mutex);
    // 插在最後一個權重 <= order 的後面：同權重照註冊順序，與模組啟動順序無關
    const auto at = std::upper_bound(m_factories.begin(), m_factories.end(), order,
                                     [](int value, const Entry& e) { return value < e.order; });
    m_factories.insert(at, {order, std::move(factory)});
}

void ProcessorChainImpl::setRateConverter(std::shared_ptr<RateConverter> converter) {
    std::lock_guard lock(m_mutex);
    m_converter = std::move(converter);
    ++m_converterGeneration;
}

void ProcessorChainImpl::requestRedo() noexcept {
    m_redoGeneration.fetch_add(1, std::memory_order_acq_rel);
}

ProcessorChainImpl::ConverterRef ProcessorChainImpl::rateConverter() const {
    std::lock_guard lock(m_mutex);
    return {m_converter, m_converterGeneration};
}

bool ProcessorChainImpl::clearRateConverter(const RateConverter* failed) {
    std::lock_guard lock(m_mutex);
    if (!m_converter || m_converter.get() != failed) {
        return false;
    }
    m_converter.reset();
    ++m_converterGeneration;
    return true;
}

std::vector<std::unique_ptr<IProcessor>> ProcessorChainImpl::createAll(int minOrder) const {
    std::vector<Entry> factories;
    {
        std::lock_guard lock(m_mutex);
        factories = m_factories;
    }
    std::vector<std::unique_ptr<IProcessor>> processors;
    for (const auto& entry : factories) {
        if (entry.order < minOrder) {
            continue;
        }
        if (auto processor = entry.factory->create()) {
            processors.push_back(std::move(processor));
        }
    }
    return processors;
}

} // namespace auralis::core
