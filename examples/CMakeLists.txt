add_executable(mdfdump mdfdump/main.cpp)
target_link_libraries(mdfdump PRIVATE mdflib::mdflib)
mdf_set_project_options(mdfdump)
mdf_enable_sanitizers(mdfdump)
