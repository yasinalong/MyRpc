set(USER_PROTO_FILE ${CMAKE_CURRENT_SOURCE_DIR}/user.proto)
set(USER_PROTO_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
set(USER_PROTO_SRC ${USER_PROTO_GEN_DIR}/user.pb.cc)
set(USER_PROTO_HDR ${USER_PROTO_GEN_DIR}/user.pb.h)
file(MAKE_DIRECTORY ${USER_PROTO_GEN_DIR})

add_custom_command(
	OUTPUT ${USER_PROTO_SRC} ${USER_PROTO_HDR}
	COMMAND ${PROTOC_EXECUTABLE} --proto_path=${CMAKE_CURRENT_SOURCE_DIR} --cpp_out=${USER_PROTO_GEN_DIR} ${USER_PROTO_FILE}
	DEPENDS ${USER_PROTO_FILE}
	COMMENT "Generating user protobuf sources"
	VERBATIM
)

add_custom_target(user_proto_gen DEPENDS ${USER_PROTO_SRC} ${USER_PROTO_HDR})

add_library(user_proto STATIC ${USER_PROTO_SRC})
add_dependencies(user_proto user_proto_gen)
target_include_directories(user_proto PUBLIC ${USER_PROTO_GEN_DIR})
target_link_libraries(user_proto PUBLIC protobuf)

add_subdirectory(callee)

add_subdirectory(caller)
