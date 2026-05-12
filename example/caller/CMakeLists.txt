aux_source_directory(. SRC_LIST)

add_executable(consurmer ${SRC_LIST} ../user.pb.cc)

target_link_libraries(consurmer mprpc protobuf)
