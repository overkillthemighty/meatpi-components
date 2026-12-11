# Pure modules only: the stream framing + protobuf walker (mesh_link_pb.c),
# the command gate (mesh_link_auth.c), the report frame, the PKI-only rules
# (mesh_link_pki.c) and the node configuration decoder (mesh_link_nodecfg.c).
# Vectors: real frames from a Meshtastic 2.8.1 node (2026-12-09) and the
# official protobuf serializer.
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")

idf_component_register(
    SRCS "test_main.c"
         "test_pb.c"
         "test_auth.c"
         "test_chal.c"
         "test_chal2.c"
         "test_report.c"
         "test_pki.c"
         "test_nodecfg.c"
         "test_fuzz.c"
         "test_migrate.c"
         "${comp_dir}/mesh_link_pb.c"
         "${comp_dir}/mesh_link_auth.c"
         "${comp_dir}/mesh_link_chal.c"
         "${comp_dir}/mesh_link_report.c"
         "${comp_dir}/mesh_link_pki.c"
         "${comp_dir}/mesh_link_nodecfg.c"
         "${comp_dir}/mesh_link_migrate.c"
    INCLUDE_DIRS "${comp_dir}"
    REQUIRES unity
)
