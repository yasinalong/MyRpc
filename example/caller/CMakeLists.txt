add_executable(consurmer calluserservice.cc)

target_link_libraries(consurmer mprpc user_proto)
