# ext_manager_register_extension(<id>): called by a pack component after
# its idf_component_register(), for each WICAN_EXTENSION(<id>, ...) it
# declares. The descriptor's object file is referenced by nothing else, so
# without this the linker leaves it in the archive and the pack never runs:
# "-u" makes the link pull it in (the linker fragment then keeps it).
function(ext_manager_register_extension id)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u wican_ext_${id}")
endfunction()
