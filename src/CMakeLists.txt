# Keep the framework source list explicit. On macOS, archive/copy operations
# may materialize AppleDouble files named ._*.cc; directory globbing would make
# Linux compilers treat those binary metadata files as C++ sources.
set(SRC_LISTS
	clienttransport.cc
	mprpcapplication.cc
	mprpcchannel.cc
	mprpcconfig.cc
	mprpccontroller.cc
	mprpcprovider.cc
	rpcexecutor.cc
	rpcgovernance.cc
	rpcprotocol.cc
	zookeeperutil.cc)

set(RPC_PROTO_FILE ${CMAKE_CURRENT_SOURCE_DIR}/rpcheader.proto)
set(RPC_PROTO_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
set(RPC_PROTO_SRC ${RPC_PROTO_GEN_DIR}/rpcheader.pb.cc)
set(RPC_PROTO_HDR ${RPC_PROTO_GEN_DIR}/rpcheader.pb.h)
file(MAKE_DIRECTORY ${RPC_PROTO_GEN_DIR})

add_custom_command(
	OUTPUT ${RPC_PROTO_SRC} ${RPC_PROTO_HDR}
	COMMAND ${PROTOC_EXECUTABLE} --proto_path=${CMAKE_CURRENT_SOURCE_DIR} --cpp_out=${RPC_PROTO_GEN_DIR} ${RPC_PROTO_FILE}
	DEPENDS ${RPC_PROTO_FILE}
	COMMENT "Generating rpcheader protobuf sources"
	VERBATIM
)

add_custom_target(rpcheader_proto_gen DEPENDS ${RPC_PROTO_SRC} ${RPC_PROTO_HDR})


#编译为静态库
add_library(mprpc ${SRC_LISTS} ${RPC_PROTO_SRC})
add_dependencies(mprpc rpcheader_proto_gen)

target_include_directories(mprpc BEFORE PUBLIC
	${RPC_PROTO_GEN_DIR}
	${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(mprpc PUBLIC mymuduo pthread zookeeper_mt protobuf)
