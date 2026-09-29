#ifndef MPRPC_RPCPROTOCOL_H
#define MPRPC_RPCPROTOCOL_H

#include <cstddef>
#include <cstdint>
#include <string>

namespace mprpc {

// Wire format (network byte order):
// magic(4), version(1), type(1), flags(2), header_length(4),
// body_length(4), request_id(8).
static const std::size_t kRpcFrameHeaderSize = 24;
static const std::uint32_t kRpcFrameMagic = 0x4D525043U; // "MRPC"
static const std::uint8_t kRpcProtocolVersion = 2;
static const std::size_t kDefaultMaxFrameSize = 16U * 1024U * 1024U;

enum class RpcFrameType : std::uint8_t {
    kRequest = 1,
    kResponse = 2,
    kCancel = 3,
    kPing = 4,
    kPong = 5
};

struct RpcFrame {
    RpcFrameType type;
    std::uint16_t flags;
    std::uint64_t request_id;
    std::string header;
    std::string body;

    RpcFrame()
        : type(RpcFrameType::kRequest), flags(0), request_id(0) {}
};

enum class RpcDecodeResult {
    kNeedMore,
    kFrame,
    kError
};

class RpcFrameCodec {
public:
    explicit RpcFrameCodec(std::size_t max_frame_size = kDefaultMaxFrameSize)
        : max_frame_size_(max_frame_size) {}

    std::string Encode(const RpcFrame &frame, std::string *error = nullptr) const;

    RpcDecodeResult DecodeOne(const char *data,
                              std::size_t size,
                              RpcFrame *frame,
                              std::size_t *consumed,
                              std::string *error) const;

    std::size_t maxFrameSize() const { return max_frame_size_; }

private:
    std::size_t max_frame_size_;
};

bool IsKnownFrameType(std::uint8_t type);

} // namespace mprpc

#endif // MPRPC_RPCPROTOCOL_H
