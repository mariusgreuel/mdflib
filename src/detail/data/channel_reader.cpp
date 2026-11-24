#include "detail/data/channel_reader.hpp"

#include "detail/file_impl.hpp"

#include <algorithm>

namespace mdf::detail {

std::size_t RecordsPerChunk(std::size_t record_size) noexcept
{
    constexpr std::size_t chunk_bytes = std::size_t{4} << 20U;
    return record_size == 0 ? 65536U : std::max<std::size_t>(1U, chunk_bytes / record_size);
}

ChannelReader::ChannelReader(const FileImpl& file, const model::DataGroup& dg, const model::ChannelGroup& cg,
                             const model::Channel& ch, const std::stop_token& stop)
    : m_channel(&ch), m_diagnostics(file.logger), m_group(*file.source, file.cache.get(), dg, cg, m_diagnostics, stop),
      m_decoder(dg, cg, ch), m_converter(file.model, ch.conversion, m_decoder.IsInteger(), m_diagnostics)
{
    if (m_decoder.IsVlsd()) {
        m_signalData.emplace(*file.source, file.cache.get(), ch, m_diagnostics, stop);
    }
}

std::span<const std::byte> ChannelReader::Bytes(const std::byte* record, ViewBuffer& scratch) const
{
    if (m_signalData) {
        return m_signalData->Value(m_decoder.SignalDataOffset(record), scratch);
    }
    return m_decoder.FieldBytes(record);
}

std::string ChannelReader::Text(const std::byte* record, ViewBuffer& scratch) const
{
    return DecodeText(Bytes(record, scratch), m_decoder.Encoding());
}

} // namespace mdf::detail
