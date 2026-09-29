#include "rpcprotocol.h"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <random>
#include <vector>

int main()
{
    mprpc::RpcFrameCodec codec;
    mprpc::RpcFrame request;
    request.type = mprpc::RpcFrameType::kRequest;
    request.flags = 7;
    request.request_id = 0x1122334455667788ULL;
    request.header.assign("head\0er", 7);
    request.body.assign("body\0payload", 12);

    std::string error;
    const std::string encoded = codec.Encode(request, &error);
    assert(error.empty());
    assert(encoded.size() == mprpc::kRpcFrameHeaderSize + 19);

    for (std::size_t size = 0; size < encoded.size(); ++size)
    {
        mprpc::RpcFrame partial;
        std::size_t consumed = 99;
        const mprpc::RpcDecodeResult result = codec.DecodeOne(
            encoded.data(), size, &partial, &consumed, &error);
        assert(result == mprpc::RpcDecodeResult::kNeedMore);
        assert(consumed == 0);
    }

    mprpc::RpcFrame decoded;
    std::size_t consumed = 0;
    assert(codec.DecodeOne(encoded.data(), encoded.size(), &decoded,
                           &consumed, &error) == mprpc::RpcDecodeResult::kFrame);
    assert(consumed == encoded.size());
    assert(decoded.type == request.type);
    assert(decoded.flags == request.flags);
    assert(decoded.request_id == request.request_id);
    assert(decoded.header == request.header);
    assert(decoded.body == request.body);

    const std::string joined = encoded + encoded;
    assert(codec.DecodeOne(joined.data(), joined.size(), &decoded,
                           &consumed, &error) == mprpc::RpcDecodeResult::kFrame);
    assert(consumed == encoded.size());

    std::string invalid = encoded;
    invalid[0] = 0;
    assert(codec.DecodeOne(invalid.data(), invalid.size(), &decoded,
                           &consumed, &error) == mprpc::RpcDecodeResult::kError);
    invalid = encoded;
    invalid[4] = 99;
    assert(codec.DecodeOne(invalid.data(), invalid.size(), &decoded,
                           &consumed, &error) == mprpc::RpcDecodeResult::kError);

    mprpc::RpcFrameCodec small_codec(4);
    assert(small_codec.Encode(request, &error).empty());

    // Deterministic fuzz-style smoke test: arbitrary input must either need
    // more bytes, decode one bounded frame, or return a protocol error.
    std::mt19937 random(20260715U);
    std::uniform_int_distribution<int> length_distribution(0, 512);
    std::uniform_int_distribution<int> byte_distribution(0, 255);
    for (int iteration = 0; iteration < 5000; ++iteration)
    {
        std::vector<char> bytes(static_cast<std::size_t>(length_distribution(random)));
        for (char &value : bytes) value = static_cast<char>(byte_distribution(random));
        consumed = 0;
        const char empty = 0;
        const char *data = bytes.empty() ? &empty : bytes.data();
        const mprpc::RpcDecodeResult result = codec.DecodeOne(
            data, bytes.size(), &decoded, &consumed, &error);
        if (result == mprpc::RpcDecodeResult::kFrame)
        {
            assert(consumed >= mprpc::kRpcFrameHeaderSize);
            assert(consumed <= bytes.size());
        }
        else
        {
            assert(consumed == 0);
        }
    }
    std::cout << "rpc_protocol_test passed" << std::endl;
    return 0;
}
