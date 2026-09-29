aux_source_directory(. SRC_LISTS)

set(RPC_PROTO_FILE ${CMAKE_CURRENT_SOURCE_DIR}/rpcheader.proto)
set(RPC_PROTO_SRC ${CMAKE_CURRENT_SOURCE_DIR}/rpcheader.pb.cc)
set(RPC_PROTO_HDR_TMP ${CMAKE_CURRENT_SOURCE_DIR}/rpcheader.pb.h)
set(RPC_PROTO_HDR ${CMAKE_CURRENT_SOURCE_DIR}/include/rpcheader.pb.h)

add_custom_command(
	OUTPUT ${RPC_PROTO_SRC} ${RPC_PROTO_HDR}
	COMMAND ${PROTOC_EXECUTABLE} --proto_path=${CMAKE_CURRENT_SOURCE_DIR} --cpp_out=${CMAKE_CURRENT_SOURCE_DIR} ${RPC_PROTO_FILE}
	COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RPC_PROTO_HDR_TMP} ${RPC_PROTO_HDR}
	DEPENDS ${RPC_PROTO_FILE}
	COMMENT "Generating rpcheader protobuf sources"
	VERBATIM
)

add_custom_target(rpcheader_proto_gen DEPENDS ${RPC_PROTO_SRC} ${RPC_PROTO_HDR})


#编译为静态库
# Include the generated source even when it does not exist at configure time.
list(REMOVE_ITEM SRC_LISTS ./rpcheader.pb.cc rpcheader.pb.cc ${RPC_PROTO_SRC})
list(APPEND SRC_LISTS ${RPC_PROTO_SRC})
add_library(mprpc ${SRC_LISTS})
add_dependencies(mprpc rpcheader_proto_gen)

target_link_libraries(mprpc mymuduo pthread zookeeper_mt)
