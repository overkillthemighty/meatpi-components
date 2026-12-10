# Pure modules only: the stream framing + protobuf walker (mesh_link_pb.c)
# and the command gate (mesh_link_auth.c). Vectors: real frames from a
# Meshtastic 2.8.1 node (2026-12-09) and the official protobuf serializer.
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")

idf_component_register(
    SRCS "test_main.c"
         "test_pb.c"
         "test_auth.c"
         "test_report.c"
         "${comp_dir}/mesh_link_pb.c"
         "${comp_dir}/mesh_link_auth.c"
         "${comp_dir}/mesh_link_report.c"
    INCLUDE_DIRS "${comp_dir}"
    REQUIRES unity
)
