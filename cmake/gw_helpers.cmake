# =============================================================================
#  gw_helpers.cmake — build conventions for Geostatistics Workbench (contract C7)
# =============================================================================
#  Two flag sets:
#    GW::BuildFlags     new Workbench code (libs/gw_*, apps): strict warnings,
#                       warnings as errors (GW_WARNINGS_AS_ERRORS, default ON).
#    GW::ImportedFlags  copied code (libs/imported/*): same language settings,
#                       relaxed warnings, never -Werror. Imported code is not
#                       reformatted or cleaned up beyond what porting needs.
#
#  Helpers for new code:
#    gw_add_library(<name> [SOURCES ...] [HEADERS ...] [DEPS ...] [PRIVATE_DEPS ...])
#    gw_add_catch2_test(<name> SOURCES ... [DEPS ...] [LABELS ...] [WORKING_DIRECTORY dir] [STRESS])
#    gw_add_qt_test(<name> SOURCES ... [DEPS ...] [LABELS ...] [STRESS])
#  STRESS adds the CTest label "stress" (long-running tests: many runs, large
#  grids, repeated save/load). They stay in the default ctest run and are not
#  part of the per-PR gate (-L "unit|imported"); docs/dev/testing.md.
#
#  Compatibility for imported Gridding Studio CMakeLists (unchanged files):
#    gs_add_library / gs_add_catch2_test / gs_discover_catch2_tests and the
#    GS::BuildFlags target map onto the imported flag set.
# =============================================================================
include_guard(GLOBAL)

option(GW_WARNINGS_AS_ERRORS "Treat warnings as errors in new Workbench code" ON)

# ---- MSVC debug information and link concurrency (E45 / E-P-9) -----------------
# /Zi makes every cl.exe of a target write one shared compile PDB through
# mspdbsrv (one server per user, shared by all concurrent builds), and every
# consumer's link.exe then reads that PDB next to the static library. /Z7
# keeps the debug records in each .obj, so a static library is self-contained
# and the build has no shared file written by several processes at once (the
# suspected cause of the intermittent LNK1235 on gw_engines.lib at -j16). The
# linker still writes one PDB per executable. It is also what compiler caches
# (sccache/ccache) require. Must be set before any target is created (CMP0141).
if(MSVC AND NOT DEFINED CMAKE_MSVC_DEBUG_INFORMATION_FORMAT)
    set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
endif()
# Ninja: cap concurrent link/archive steps; dozens of test executables link
# against the same 20-90 MB static libraries at once otherwise.
set(GW_LINK_JOBS 8 CACHE STRING "Maximum concurrent link steps with Ninja (0 = no limit)")
if(GW_LINK_JOBS GREATER 0 AND CMAKE_GENERATOR MATCHES "Ninja")
    set_property(GLOBAL APPEND PROPERTY JOB_POOLS gw_link=${GW_LINK_JOBS})
    set(CMAKE_JOB_POOL_LINK gw_link)
endif()
# MSVC link.exe intermittently reports LNK1235 on a valid, unchanged static
# library when the machine is under heavy parallel load (several -j builds at
# once; E45). No second writer or missing ordering exists in build.ninja
# (checked by the gw_build_graph test), so executable/shared links run through
# a launcher that retries that one error (cmake/gw_link_retry.cmake).
option(GW_LINK_RETRY "Retry MSVC links that fail with LNK1235 (E45)" ON)
if(MSVC AND GW_LINK_RETRY AND CMAKE_GENERATOR MATCHES "Ninja|Makefiles")
    set(CMAKE_CXX_LINKER_LAUNCHER
        "${CMAKE_COMMAND};-P;${CMAKE_CURRENT_LIST_DIR}/gw_link_retry.cmake;--")
endif()

# ---- flag targets ------------------------------------------------------------
add_library(gw_common_flags INTERFACE)
target_compile_features(gw_common_flags INTERFACE cxx_std_23)
if(MSVC)
    target_compile_options(gw_common_flags INTERFACE
        /permissive- /utf-8 /Zc:__cplusplus /Zc:preprocessor /EHsc /bigobj
        $<$<CONFIG:Release,RelWithDebInfo>:/Gy /Gw>)
    target_compile_definitions(gw_common_flags INTERFACE
        NOMINMAX WIN32_LEAN_AND_MEAN _USE_MATH_DEFINES _CRT_SECURE_NO_WARNINGS
        _SILENCE_ALL_CXX23_DEPRECATION_WARNINGS)
endif()

add_library(gw_build_flags INTERFACE)
target_link_libraries(gw_build_flags INTERFACE gw_common_flags)
if(MSVC)
    target_compile_options(gw_build_flags INTERFACE /W4
        $<$<BOOL:${GW_WARNINGS_AS_ERRORS}>:/WX>)
else()
    target_compile_options(gw_build_flags INTERFACE
        -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
        -Wnon-virtual-dtor -Wold-style-cast -Woverloaded-virtual
        # Aggregates are initialised with their leading members only, the rest
        # keep their defaults (Dependency{id, rev}, Structure{type, sill, range}).
        # MSVC /W4 accepts the idiom; GCC -Wextra flags every such site.
        -Wno-missing-field-initializers
        # GCC's flow analysis reports std::optional<std::string> members of
        # moved aggregates as maybe-uninitialized at -O2 (false positives);
        # kept visible as a warning, not an error.
        $<$<CXX_COMPILER_ID:GNU>:-Wno-error=maybe-uninitialized>
        $<$<BOOL:${GW_WARNINGS_AS_ERRORS}>:-Werror>)
endif()
add_library(GW::BuildFlags ALIAS gw_build_flags)

add_library(gw_imported_flags INTERFACE)
target_link_libraries(gw_imported_flags INTERFACE gw_common_flags)
if(MSVC)
    target_compile_options(gw_imported_flags INTERFACE /W3
        /wd4100 /wd4127 /wd4244 /wd4267 /wd4305 /wd4996)
else()
    target_compile_options(gw_imported_flags INTERFACE -Wall -Wno-unused-parameter)
endif()
add_library(GW::ImportedFlags ALIAS gw_imported_flags)
# Imported Gridding Studio CMakeLists link GS::BuildFlags.
add_library(GS::BuildFlags ALIAS gw_imported_flags)

# ---- test registration (shared by both helper families) ------------------------
include(CTest)
set(GW_TEST_ENV "OMP_NUM_THREADS=1")

# Runtime DLL directories of the build tree's executables (Windows): Qt's bin
# (Qt6Core/Gui/Widgets/Charts/Svg/Test) and the vcpkg bin. Tests get them
# prepended to PATH (catch_discover_tests DL_PATHS, gw_add_qt_test, and
# gw_apply_test_runtime_env() for every other add_test), so no test depends on
# the caller's PATH; a missing DLL would otherwise stop the run with a modal
# "... was not found" loader dialog (or exit 0xC0000135 under SetErrorMode).
function(gw_runtime_dll_dirs out)
    set(_dirs "")
    if(WIN32)
        if(TARGET Qt6::Core)
            get_target_property(_qtcore Qt6::Core IMPORTED_LOCATION_RELEASE)
            if(NOT _qtcore)
                get_target_property(_qtcore Qt6::Core LOCATION)
            endif()
            if(_qtcore)
                get_filename_component(_qtbin "${_qtcore}" DIRECTORY)
                list(APPEND _dirs "${_qtbin}")
            endif()
        endif()
        if(VCPKG_INSTALLED_DIR AND VCPKG_TARGET_TRIPLET AND IS_DIRECTORY "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin")
            list(APPEND _dirs "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin")
        endif()
    endif()
    set(${out} "${_dirs}" PARENT_SCOPE)
endfunction()

function(_gw_test_path_env out)
    gw_runtime_dll_dirs(_dirs)
    set(_mods "")
    foreach(_d IN LISTS _dirs)
        list(APPEND _mods "PATH=path_list_prepend:${_d}")
    endforeach()
    set(${out} "${_mods}" PARENT_SCOPE)
endfunction()

# Called once at the end of the top-level CMakeLists: prepends the runtime DLL
# directories to PATH for every test registered with add_test in any directory
# (imported test CMakeLists and tests/apps included). Discovered Catch2 tests
# get the same through DL_PATHS.
function(gw_apply_test_runtime_env)
    _gw_test_path_env(_mods)
    if(NOT _mods)
        return()
    endif()
    set(_todo "${CMAKE_SOURCE_DIR}")
    while(_todo)
        list(POP_FRONT _todo _dir)
        get_property(_tests DIRECTORY "${_dir}" PROPERTY TESTS)
        foreach(_t IN LISTS _tests)
            foreach(_m IN LISTS _mods)
                set_property(TEST "${_t}" DIRECTORY "${_dir}" APPEND PROPERTY ENVIRONMENT_MODIFICATION "${_m}")
            endforeach()
        endforeach()
        get_property(_subs DIRECTORY "${_dir}" PROPERTY SUBDIRECTORIES)
        list(APPEND _todo ${_subs})
    endwhile()
endfunction()

function(_gw_register_catch2 name workdir labels)
    if(NOT COMMAND catch_discover_tests)
        include(Catch OPTIONAL)
    endif()
    if(COMMAND catch_discover_tests)
        gw_runtime_dll_dirs(_dl)
        catch_discover_tests(${name}
            TEST_PREFIX "${name}:"
            DL_PATHS ${_dl}
            TEST_LIST ${name}_TESTS
            PROPERTIES ENVIRONMENT "${GW_TEST_ENV}" SKIP_RETURN_CODE 4
            WORKING_DIRECTORY "${workdir}"
            DISCOVERY_MODE PRE_TEST)
        if(labels)
            # Labels are applied from a separate include file: passing a ;-list
            # through catch_discover_tests(PROPERTIES) flattens it (see the
            # Gridding Studio helper this replaces).
            set(_f "${CMAKE_CURRENT_BINARY_DIR}/${name}_labels.cmake")
            file(WRITE "${_f}"
                "string(ASCII 2 _o)\nstring(ASCII 3 _c)\n"
                "foreach(_t IN LISTS ${name}_TESTS)\n"
                "  string(REPLACE \"\${_o}\" \"[\" _t \"\${_t}\")\n"
                "  string(REPLACE \"\${_c}\" \"]\" _t \"\${_t}\")\n"
                "  set_tests_properties(\"\${_t}\" PROPERTIES LABELS \"${labels}\")\n"
                "endforeach()\n")
            set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${_f}")
        endif()
    else()
        add_test(NAME ${name} COMMAND ${name} WORKING_DIRECTORY "${workdir}")
        set_tests_properties(${name} PROPERTIES ENVIRONMENT "${GW_TEST_ENV}" SKIP_RETURN_CODE 4)
        if(labels)
            set_tests_properties(${name} PROPERTIES LABELS "${labels}")
        endif()
    endif()
endfunction()

# ---- new-code helpers ------------------------------------------------------------
function(gw_add_library name)
    cmake_parse_arguments(ARG "" "" "SOURCES;HEADERS;DEPS;PRIVATE_DEPS" ${ARGN})
    if(ARG_SOURCES)
        add_library(${name} STATIC ${ARG_SOURCES} ${ARG_HEADERS})
        target_link_libraries(${name} PRIVATE GW::BuildFlags)
        target_link_libraries(${name} PUBLIC gw_common_flags ${ARG_DEPS})
        target_include_directories(${name} PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
        target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    else()  # header-only (contracts with stub implementation)
        add_library(${name} INTERFACE ${ARG_HEADERS})
        target_link_libraries(${name} INTERFACE gw_common_flags ${ARG_DEPS})
        target_include_directories(${name} INTERFACE
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
    endif()
    if(ARG_PRIVATE_DEPS)
        target_link_libraries(${name} PRIVATE ${ARG_PRIVATE_DEPS})
    endif()
    add_library(GW::${name} ALIAS ${name})
endfunction()

function(gw_add_catch2_test name)
    cmake_parse_arguments(ARG "STRESS" "WORKING_DIRECTORY" "SOURCES;DEPS;LABELS" ${ARGN})
    if(ARG_STRESS)
        list(APPEND ARG_LABELS stress)
    endif()
    if(NOT TARGET Catch2::Catch2WithMain)
        message(STATUS "[gw] Catch2 not found — skipping ${name}")
        return()
    endif()
    if(NOT ARG_WORKING_DIRECTORY)
        set(ARG_WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
    add_executable(${name} ${ARG_SOURCES})
    target_link_libraries(${name} PRIVATE GW::BuildFlags ${ARG_DEPS} Catch2::Catch2WithMain)
    _gw_register_catch2(${name} "${ARG_WORKING_DIRECTORY}" "${ARG_LABELS}")
endfunction()

function(gw_add_qt_test name)
    cmake_parse_arguments(ARG "STRESS" "WORKING_DIRECTORY" "SOURCES;DEPS;LABELS" ${ARGN})
    if(ARG_STRESS)
        list(APPEND ARG_LABELS stress)
    endif()
    if(NOT TARGET Qt6::Test)
        message(STATUS "[gw] Qt6::Test not found — skipping ${name}")
        return()
    endif()
    if(NOT ARG_WORKING_DIRECTORY)
        set(ARG_WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
    add_executable(${name} ${ARG_SOURCES})
    set_target_properties(${name} PROPERTIES AUTOMOC ON)
    target_link_libraries(${name} PRIVATE GW::ImportedFlags ${ARG_DEPS} Qt6::Test)
    add_test(NAME ${name} COMMAND ${name} WORKING_DIRECTORY "${ARG_WORKING_DIRECTORY}")
    set_tests_properties(${name} PROPERTIES
        ENVIRONMENT "${GW_TEST_ENV};QT_QPA_PLATFORM=offscreen")
    if(ARG_LABELS)
        set_tests_properties(${name} PROPERTIES LABELS "${ARG_LABELS}")
    endif()
endfunction()

# ---- compatibility for imported Gridding Studio CMakeLists -------------------------
function(gs_add_library name)
    cmake_parse_arguments(ARG "RUNTIME" "OUTPUT_NAME;SCOPE" "SOURCES;HEADERS;DEPS" ${ARGN})
    add_library(${name} STATIC ${ARG_SOURCES} ${ARG_HEADERS})
    if(ARG_OUTPUT_NAME)
        set_target_properties(${name} PROPERTIES OUTPUT_NAME "${ARG_OUTPUT_NAME}")
    endif()
    target_link_libraries(${name} PRIVATE GW::ImportedFlags)
    target_link_libraries(${name} PUBLIC gw_common_flags)
    if(ARG_DEPS)
        if(ARG_SCOPE STREQUAL "PRIVATE")
            target_link_libraries(${name} PRIVATE ${ARG_DEPS})
        else()
            target_link_libraries(${name} PUBLIC ${ARG_DEPS})
        endif()
    endif()
    target_include_directories(${name} PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
endfunction()

function(gs_add_catch2_test name)
    cmake_parse_arguments(ARG "" "WORKING_DIRECTORY" "SOURCES;DEPS;LABELS" ${ARGN})
    if(NOT ARG_WORKING_DIRECTORY)
        set(ARG_WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
    add_executable(${name} ${ARG_SOURCES})
    target_link_libraries(${name} PRIVATE GW::ImportedFlags ${ARG_DEPS})
    _gw_register_catch2(${name} "${ARG_WORKING_DIRECTORY}" "${ARG_LABELS};imported")
endfunction()

function(gs_discover_catch2_tests name)
    cmake_parse_arguments(ARG "" "WORKING_DIRECTORY" "LABELS" ${ARGN})
    if(NOT ARG_WORKING_DIRECTORY)
        set(ARG_WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
    _gw_register_catch2(${name} "${ARG_WORKING_DIRECTORY}" "${ARG_LABELS};imported")
endfunction()

# gw_add_optional_subdirectory(<dir>): directories are pre-registered by the
# skeleton and only built once a workstream has added their CMakeLists.txt.
function(gw_add_optional_subdirectory dir)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${dir}/CMakeLists.txt")
        add_subdirectory(${dir})
    endif()
endfunction()
