#include "rpcprotocol.h"

#include <arpa/inet.h>
#include <cstring>
#include <limits>

namespace mprpc {
namespace {

std::uint64_t HostToNetwork64(std::uint64_t value)
{
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    return (static_cast<std::uint64_t>(htonl(static_cast<std::uint32_t>(value))) << 32) |
           htonl(static_cast<std::uint32_t>(value >> 32));
#else
    return value;
#endif
}

std::uint64_t NetworkToHost64(std::uint64_t value)
{
    return HostToNetwork64(value);
}

template <typename T>
void AppendNumber(std::string *out, T value)
{
    out->append(reinterpret_cast<const char *>(&value), sizeof(value));
}

void SetError(std::string *error, const std::string &message)
{
    if (error != nullptr)
    {
        *error = message;
    }
}

} // namespace

bool IsKnownFrameType(std::uint8_t type)
{
    return type >= static_cast<std::uint8_t>(RpcFrameType::kRequest) &&
           type <= static_cast<std::uint8_t>(RpcFrameType::kPong);
}

std::string RpcFrameCodec::Encode(const RpcFrame &frame, std::string *error) const
{
    if (error != nullptr) error->clear();
    if (!IsKnownFrameType(static_cast<std::uint8_t>(frame.type)))
    {
        SetError(error, "unknown frame type");
        return std::string();
    }
    const std::uint64_t payload_size =
        static_cast<std::uint64_t>(frame.header.size()) +
        static_cast<std::uint64_t>(frame.body.size());
    if (frame.header.size() > std::numeric_limits<std::uint32_t>::max() ||
        frame.body.size() > std::numeric_limits<std::uint32_t>::max() ||
        payload_size > max_frame_size_)
    {
        SetError(error, "frame exceeds configured size limit");
        return std::string();
    }

    std::string encoded;
    encoded.reserve(kRpcFrameHeaderSize + frame.header.size() + frame.body.size());
    const std::uint32_t magic = htonl(kRpcFrameMagic);
    const std::uint16_t flags = htons(frame.flags);
    const std::uint32_t header_length = htonl(static_cast<std::uint32_t>(frame.header.size()));
    const std::uint32_t body_length = htonl(static_cast<std::uint32_t>(frame.body.size()));
    const std::uint64_t request_id = HostToNetwork64(frame.request_id);

    AppendNumber(&encoded, magic);
    encoded.push_back(static_cast<char>(kRpcProtocolVersion));
    encoded.push_back(static_cast<char>(frame.type));
    AppendNumber(&encoded, flags);
    AppendNumber(&encoded, header_length);
    AppendNumber(&encoded, body_length);
    AppendNumber(&encoded, request_id);
    encoded.append(frame.header);
    encoded.append(frame.body);
    return encoded;
}

RpcDecodeResult RpcFrameCodec::DecodeOne(const char *data,
                                         std::size_t size,
                                         RpcFrame *frame,
                                         std::size_t *consumed,
                                         std::string *error) const
{
    if (error != nullptr) error->clear();
    if (consumed != nullptr)
    {
        *consumed = 0;
    }
    if (data == nullptr || frame == nullptr)
    {
        SetError(error, "invalid decoder argument");
        return RpcDecodeResult::kError;
    }
    if (size < kRpcFrameHeaderSize)
    {
        return RpcDecodeResult::kNeedMore;
    }

    std::uint32_t magic = 0;
    std::uint16_t flags = 0;
    std::uint32_t header_length = 0;
    std::uint32_t body_length = 0;
    std::uint64_t request_id = 0;
    std::memcpy(&magic, data, sizeof(magic));
    std::memcpy(&flags, data + 6, sizeof(flags));
    std::memcpy(&header_length, data + 8, sizeof(header_length));
    std::memcpy(&body_length, data + 12, sizeof(body_length));
    std::memcpy(&request_id, data + 16, sizeof(request_id));

    magic = ntohl(magic);
    flags = ntohs(flags);
    header_length = ntohl(header_length);
    body_length = ntohl(body_length);
    request_id = NetworkToHost64(request_id);

    if (magic != kRpcFrameMagic)
    {
        SetError(error, "invalid frame magic");
        return RpcDecodeResult::kError;
    }
    const std::uint8_t version = static_cast<std::uint8_t>(data[4]);
    const std::uint8_t type = static_cast<std::uint8_t>(data[5]);
    if (version != kRpcProtocolVersion)
    {
        SetError(error, "unsupported protocol version");
        return RpcDecodeResult::kError;
    }
    if (!IsKnownFrameType(type))
    {
        SetError(error, "unknown frame type");
        return RpcDecodeResult::kError;
    }

    const std::uint64_t payload_size = static_cast<std::uint64_t>(header_length) + body_length;
    if (payload_size > max_frame_size_)
    {
        SetError(error, "frame exceeds configured size limit");
        return RpcDecodeResult::kError;
    }
    const std::uint64_t total_size = kRpcFrameHeaderSize + payload_size;
    if (total_size > std::numeric_limits<std::size_t>::max())
    {
        SetError(error, "frame length overflow");
        return RpcDecodeResult::kError;
    }
    if (size < static_cast<std::size_t>(total_size))
    {
        return RpcDecodeResult::kNeedMore;
    }

    frame->type = static_cast<RpcFrameType>(type);
    frame->flags = flags;
    frame->request_id = request_id;
    frame->header.assign(data + kRpcFrameHeaderSize, header_length);
    frame->body.assign(data + kRpcFrameHeaderSize + header_length, body_length);
    if (consumed != nullptr)
    {
        *consumed = static_cast<std::size_t>(total_size);
    }
    return RpcDecodeResult::kFrame;
}

} // namespace mprpc
