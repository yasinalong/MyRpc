add_executable(provider userservice.cc)

target_link_libraries(provider mprpc user_proto)
