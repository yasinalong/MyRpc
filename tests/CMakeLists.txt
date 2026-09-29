add_executable(rpc_protocol_test rpc_protocol_test.cc)
target_link_libraries(rpc_protocol_test mprpc)
add_test(NAME rpc_protocol_test COMMAND rpc_protocol_test)

add_executable(rpc_controller_test rpc_controller_test.cc)
target_link_libraries(rpc_controller_test mprpc)
add_test(NAME rpc_controller_test COMMAND rpc_controller_test)

add_executable(rpc_governance_test rpc_governance_test.cc)
target_link_libraries(rpc_governance_test mprpc)
add_test(NAME rpc_governance_test COMMAND rpc_governance_test)

add_executable(client_transport_test client_transport_test.cc)
target_link_libraries(client_transport_test mprpc)
add_test(NAME client_transport_test COMMAND client_transport_test)

add_executable(client_transport_resilience_test
               client_transport_resilience_test.cc)
target_link_libraries(client_transport_resilience_test mprpc)
add_test(NAME client_transport_resilience_test
         COMMAND client_transport_resilience_test)

add_executable(rpc_channel_test rpc_channel_test.cc)
target_link_libraries(rpc_channel_test mprpc user_proto)
add_test(NAME rpc_channel_test COMMAND rpc_channel_test)

add_executable(runtime_primitives_test runtime_primitives_test.cc)
target_link_libraries(runtime_primitives_test mprpc)
add_test(NAME runtime_primitives_test COMMAND runtime_primitives_test)

add_executable(rpc_provider_resilience_test
               rpc_provider_resilience_test.cc)
target_link_libraries(rpc_provider_resilience_test mprpc user_proto)
add_test(NAME rpc_provider_resilience_test
         COMMAND rpc_provider_resilience_test)
