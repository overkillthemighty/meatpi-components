# ext_hello_b: an example pack component (see ../../README.md). The
# descriptor is kept in the image by ext_manager_register_extension().
idf_component_register(
    SRCS "ext_hello_b.c"
    PRIV_REQUIRES ext_manager
)
ext_manager_register_extension(ext_hello_b)
