set(USER_PROTO_FILE ${CMAKE_CURRENT_SOURCE_DIR}/user.proto)
set(USER_PROTO_SRC ${CMAKE_CURRENT_SOURCE_DIR}/user.pb.cc)
set(USER_PROTO_HDR ${CMAKE_CURRENT_SOURCE_DIR}/user.pb.h)

add_custom_command(
	OUTPUT ${USER_PROTO_SRC} ${USER_PROTO_HDR}
	COMMAND ${PROTOC_EXECUTABLE} --proto_path=${CMAKE_CURRENT_SOURCE_DIR} --cpp_out=${CMAKE_CURRENT_SOURCE_DIR} ${USER_PROTO_FILE}
	DEPENDS ${USER_PROTO_FILE}
	COMMENT "Generating user protobuf sources"
	VERBATIM
)

add_custom_target(user_proto_gen DEPENDS ${USER_PROTO_SRC} ${USER_PROTO_HDR})

add_subdirectory(callee)

add_subdirectory(caller)

add_dependencies(provider user_proto_gen)
add_dependencies(consurmer user_proto_gen)