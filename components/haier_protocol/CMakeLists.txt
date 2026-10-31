idf_component_register(
    SRCS "upstream/src/protocol/haier_message.cpp"
         "upstream/src/protocol/haier_protocol.cpp"
         "upstream/src/transport/haier_frame.cpp"
         "upstream/src/transport/protocol_transport.cpp"
         "upstream/src/utils/haier_log.cpp"
    INCLUDE_DIRS "upstream/src"
)
target_compile_definitions(${COMPONENT_LIB} PUBLIC HAIER_LOG_LEVEL=2)
