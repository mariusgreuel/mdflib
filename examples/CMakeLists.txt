add_executable(mdfdump mdfdump/main.cpp)
target_link_libraries(mdfdump PRIVATE mdflib::mdflib)
mdf_set_project_options(mdfdump)
mdf_enable_sanitizers(mdfdump)

add_executable(mdfgen mdfgen/main.cpp)
target_link_libraries(mdfgen PRIVATE mdflib::mdflib)
mdf_set_project_options(mdfgen)
mdf_enable_sanitizers(mdfgen)
