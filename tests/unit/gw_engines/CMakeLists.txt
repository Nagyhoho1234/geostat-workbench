# gw_engines unit tests, one directory per adapter family (vw/, gs/, ...). Every subdirectory with a
# CMakeLists.txt is added, so workstreams add theirs without editing this file.
file(GLOB _gw_engines_unit_children LIST_DIRECTORIES true RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/*")
list(SORT _gw_engines_unit_children)
foreach(_child IN LISTS _gw_engines_unit_children)
    if(IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/${_child}")
        gw_add_optional_subdirectory(${_child})
    endif()
endforeach()
