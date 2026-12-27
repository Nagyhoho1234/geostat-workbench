# GSLIB programs (gslib-reborn snapshot) as a standalone Fortran project.
#
# Builds the 38 library routines into a static library and the 49 programs of
# gslib-reborn's build_all.sh / build_all.bat as separate executables in one
# output directory, and writes gslib_build.json (compiler, flags, source
# commit) next to them. See README.md in this directory.
#
#   cmake -S third_party/gslib -B <build> -G Ninja -DCMAKE_BUILD_TYPE=Release
#   cmake --build <build> -j 10
#
# Supported compilers: Intel ifx (Windows, Linux) and GNU gfortran (macOS).
cmake_minimum_required(VERSION 3.25)

# Static, multithreaded Intel runtime on Windows (/libs:static /threads).
# Must be set before project() so that CMake's own runtime selection agrees.
if(NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
endif()

project(gslib LANGUAGES Fortran)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(GSLIB_OPENMP "Compile the OpenMP directives (off: serial programs, as validated)" OFF)
# sisim_lm reads its prior-mean grid into an unallocated array (see
# README.md, "sisim_lm"); with gfortran it crashes in readparm. Excluded by
# default for gfortran (the macOS build).
if(CMAKE_Fortran_COMPILER_ID STREQUAL "GNU")
  set(_gslib_exclude_default "sisim_lm")
else()
  set(_gslib_exclude_default "")
endif()
set(GSLIB_EXCLUDE "${_gslib_exclude_default}" CACHE STRING
    "Semicolon-separated list of programs not to build (default: sisim_lm with gfortran)")
set(GSLIB_OUTPUT_DIR "${CMAKE_BINARY_DIR}/bin" CACHE PATH
    "Directory that receives all GSLIB executables and gslib_build.json")
set(GSLIB_STACK_RESERVE "17179869184" CACHE STRING
    "Windows stack reserve in bytes (build_all.bat: /F17179869184 = 16 GiB)")
set(GSLIB_EXTRA_FLAGS "" CACHE STRING "Extra Fortran flags appended to the defaults")

# ---------------------------------------------------------------------------
# Flags. CMake's per-configuration defaults are replaced so that the flags in
# gslib_build.json are exactly the flags used.
# ---------------------------------------------------------------------------
foreach(_cfg RELEASE RELWITHDEBINFO MINSIZEREL DEBUG)
  set(CMAKE_Fortran_FLAGS_${_cfg} "")
endforeach()
set(CMAKE_Fortran_FLAGS "")

set(GSLIB_FFLAGS "")
set(GSLIB_LDFLAGS "")
set(_id "${CMAKE_Fortran_COMPILER_ID}")
if(_id STREQUAL "IntelLLVM" OR _id STREQUAL "Intel")
  if(WIN32)
    # build_all.bat: /O2 /heap-arrays0 /F17179869184; /libs:static and
    # /threads come from CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded above.
    list(APPEND GSLIB_FFLAGS /nologo /O2 /heap-arrays0)
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
      set(GSLIB_FFLAGS /nologo /Od /Zi /heap-arrays0 /traceback /check:bounds)
    endif()
    if(GSLIB_STACK_RESERVE)
      list(APPEND GSLIB_LDFLAGS "LINKER:/STACK:${GSLIB_STACK_RESERVE}")
    endif()
  else()
    # build_all.sh: -O2 -heap-arrays 0; -static-intel: no Intel .so needed.
    list(APPEND GSLIB_FFLAGS -O2 -heap-arrays 0)
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
      set(GSLIB_FFLAGS -O0 -g -heap-arrays 0 -traceback -check bounds)
    endif()
    list(APPEND GSLIB_LDFLAGS -static-intel)
  endif()
elseif(_id STREQUAL "GNU")
  # FUSION_PLAN appendix A probe: -O2 -std=legacy. -std=legacy accepts the
  # F77 extensions GSLIB uses (argument mismatch, real DO variables,
  # Hollerith, ...). -w silences the flood of legacy warnings.
  list(APPEND GSLIB_FFLAGS -O2 -std=legacy -w)
  if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(GSLIB_FFLAGS -O0 -g -std=legacy -w -fcheck=bounds -fbacktrace)
  endif()
else()
  message(WARNING "GSLIB: untested Fortran compiler '${_id}', no default flags")
endif()
if(GSLIB_EXTRA_FLAGS)
  separate_arguments(_extra NATIVE_COMMAND "${GSLIB_EXTRA_FLAGS}")
  list(APPEND GSLIB_FFLAGS ${_extra})
endif()

if(GSLIB_OPENMP)
  find_package(OpenMP REQUIRED COMPONENTS Fortran)
endif()

# ---------------------------------------------------------------------------
# Library: the 38 routines of gslib/ (build_all.bat / build_all.sh list).
# ---------------------------------------------------------------------------
set(GSLIB_LIB_SOURCES
  acorni backtr beyond blue chknam chktitle cova3 dlocate dpowint dsortem
  gauinv gcum getindx getz green hexa ksol ktsol locate nscore numtext ordrel
  picksupr powint psfill psline pstext rand red resc scal setrot setsupr
  sortem sqdist srchsupr strlen srchsuprsisim)
list(TRANSFORM GSLIB_LIB_SOURCES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/gslib/")
list(TRANSFORM GSLIB_LIB_SOURCES APPEND ".f")

function(gslib_apply_flags tgt)
  target_compile_options(${tgt} PRIVATE ${GSLIB_FFLAGS})
  if(GSLIB_OPENMP)
    target_link_libraries(${tgt} PRIVATE OpenMP::OpenMP_Fortran)
  endif()
  set_target_properties(${tgt} PROPERTIES
    Fortran_MODULE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/mod/${tgt}")
endfunction()

add_library(gslib_core STATIC ${GSLIB_LIB_SOURCES})
gslib_apply_flags(gslib_core)
set_target_properties(gslib_core PROPERTIES OUTPUT_NAME gs)

# ---------------------------------------------------------------------------
# Programs: name | directory | sources (from build_all.sh, same order).
# ---------------------------------------------------------------------------
set(GSLIB_PROGRAMS
  "kt3d|kt3d|kt3d.f"
  "kb2d|kb2d|kb2d.f"
  "ik3d|ik3d|ik3d.f"
  "dual3d|dual3d|dual.f"
  "cokb3d|cokb3d|newcokb3d.f"
  "newcokb3d|newcokb3d|newcokb3d.f"
  "sgsim|sgsim|sgsim.f"
  "sgsim_fc|sgsim_fc|sgsim_fc.f"
  "sisim|sisim|sisim.f"
  "sisim_gs|sisim_gs|sisim_gs.f"
  "sisim_lm|sisim_lm|sisim_lm.f"
  "dssim|dssim|dssim.f"
  "lusim|lusim|lusim.f"
  "gtsim|gtsim|gtsim.f"
  "pfsim|pfsim|pfsim.f"
  "sasim|sasim|sasim.f"
  "ellipsim|ellipsim|ellipsim.f"
  "fluvsim|fluvsim|fluvsim.f"
  "iksim|iksim|iksim_mod.f90,iksim.f,trans.f,postik.f,pfsimfft.f"
  "anneal|anneal|anneal_mod.f90,anneal.f"
  "backtr|backtr|backtr.f"
  "backtr2|backtr|backtr2.f"
  "nscore|nscore|nscore.f"
  "trans|trans|trans.f"
  "histsmth|histsmth|histsmth.f"
  "bicalib|bicalib|bicalib.f"
  "bigaus|bigaus|bigaus.f"
  "gamv|gamv|gamv.f"
  "gam|gam|gam.f"
  "varmap|varmap|varmap.f"
  "newvarmap|newvarmap|newvarmap.f"
  "vmodel|vmodel|vmodel.f"
  "declus|declus|declus.f"
  "postik|postik|postik.f"
  "postsim|postsim|postsim.f"
  "postsim2|postsim|postsim2.f"
  "addcoord|addcoord|addcoord.f"
  "addcoord2|addcoord|addcoord2.f"
  "rotcoord|rotcoord|rotcoord.f"
  "scatsmth|scatsmth|scatsmth.f"
  "draw|draw|draw.f"
  "histplt|histplt|histplt.f"
  "probplt|probplt|probplt.f"
  "qpplt|qpplt|qpplt.f"
  "scatplt|scatplt|scatplt.f"
  "locmap|locmap|locmap.f"
  "pixelplt|pixelplt|pixelplt.f"
  "vargplt|vargplt|vargplt.f"
  "bivplt|bivplt|bivplt.f"
)
# Never built: sgsim/sgsim2.f, sgsim/sgsim2.inc (Statios, STATIOS-REFERENCE.md).

set(GSLIB_BUILT "")
set(GSLIB_SKIPPED "")
foreach(_entry IN LISTS GSLIB_PROGRAMS)
  string(REPLACE "|" ";" _f "${_entry}")
  list(GET _f 0 _name)
  list(GET _f 1 _dir)
  list(GET _f 2 _srcs)
  if(_name IN_LIST GSLIB_EXCLUDE)
    list(APPEND GSLIB_SKIPPED ${_name})
    continue()
  endif()
  string(REPLACE "," ";" _srcs "${_srcs}")
  list(TRANSFORM _srcs PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/${_dir}/")
  add_executable(${_name} ${_srcs})
  # include 'x.inc' is resolved in the program's own directory.
  target_include_directories(${_name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/${_dir}")
  target_link_libraries(${_name} PRIVATE gslib_core)
  target_link_options(${_name} PRIVATE ${GSLIB_LDFLAGS})
  gslib_apply_flags(${_name})
  set_target_properties(${_name} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${GSLIB_OUTPUT_DIR}"
    LINKER_LANGUAGE Fortran)
  list(APPEND GSLIB_BUILT ${_name})
endforeach()
foreach(_x IN LISTS GSLIB_EXCLUDE)
  if(NOT _x IN_LIST GSLIB_SKIPPED)
    message(WARNING "GSLIB_EXCLUDE: unknown program '${_x}'")
  endif()
endforeach()
list(LENGTH GSLIB_BUILT _nbuilt)
message(STATUS "GSLIB: ${_nbuilt} programs; excluded: ${GSLIB_SKIPPED}")

# ---------------------------------------------------------------------------
# gslib_build.json: compiler, flags and source commits of this build.
# ---------------------------------------------------------------------------
set(GSLIB_SOURCE_COMMIT "unknown")
set(_prov "${CMAKE_CURRENT_SOURCE_DIR}/../../PROVENANCE.json")
if(EXISTS "${_prov}")
  file(READ "${_prov}" _pj)
  string(JSON GSLIB_SOURCE_COMMIT ERROR_VARIABLE _err GET "${_pj}" sources gslib-reborn commit)
  if(_err)
    set(GSLIB_SOURCE_COMMIT "unknown")
  endif()
endif()
set(GSLIB_WORKBENCH_COMMIT "unknown")
find_package(Git QUIET)
if(Git_FOUND)
  execute_process(
    COMMAND "${GIT_EXECUTABLE}" -c safe.directory=* rev-parse HEAD
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE _wc OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE _rc ERROR_QUIET)
  if(_rc EQUAL 0)
    set(GSLIB_WORKBENCH_COMMIT "${_wc}")
    execute_process(
      COMMAND "${GIT_EXECUTABLE}" -c safe.directory=* status --porcelain -- .
      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
      OUTPUT_VARIABLE _dirty OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(_dirty)
      string(APPEND GSLIB_WORKBENCH_COMMIT "-dirty")
    endif()
  endif()
endif()

function(_gslib_json_list out)
  set(_s "")
  foreach(_v IN LISTS ARGN)
    string(REPLACE "\\" "\\\\" _v "${_v}")
    string(REPLACE "\"" "\\\"" _v "${_v}")
    if(_s)
      string(APPEND _s ", ")
    endif()
    string(APPEND _s "\"${_v}\"")
  endforeach()
  set(${out} "[${_s}]" PARENT_SCOPE)
endfunction()

set(_rt "")
if(WIN32 AND (_id STREQUAL "IntelLLVM" OR _id STREQUAL "Intel"))
  set(_rt "/libs:static;/threads")
endif()
_gslib_json_list(_j_fflags ${GSLIB_FFLAGS} ${_rt})
list(TRANSFORM GSLIB_LDFLAGS REPLACE "^LINKER:" "" OUTPUT_VARIABLE _ld_shown)
_gslib_json_list(_j_ldflags ${_ld_shown})
_gslib_json_list(_j_built ${GSLIB_BUILT})
_gslib_json_list(_j_skipped ${GSLIB_SKIPPED})
if(GSLIB_OPENMP)
  set(_j_omp "true")
  set(_j_ompflags "\"${OpenMP_Fortran_FLAGS}\"")
else()
  set(_j_omp "false")
  set(_j_ompflags "\"\"")
endif()
string(TIMESTAMP _when "%Y-%m-%dT%H:%M:%SZ" UTC)
cmake_path(GET CMAKE_Fortran_COMPILER FILENAME _fcname)

file(GENERATE OUTPUT "${GSLIB_OUTPUT_DIR}/gslib_build.json" CONTENT "{
  \"format\": \"gw-gslib-build\",
  \"version\": 1,
  \"source\": {
    \"name\": \"gslib-reborn\",
    \"url\": \"https://github.com/Nagyhoho1234/gslib-reborn\",
    \"commit\": \"${GSLIB_SOURCE_COMMIT}\",
    \"workbench_commit\": \"${GSLIB_WORKBENCH_COMMIT}\"
  },
  \"compiler\": {
    \"id\": \"${CMAKE_Fortran_COMPILER_ID}\",
    \"version\": \"${CMAKE_Fortran_COMPILER_VERSION}\",
    \"executable\": \"${_fcname}\"
  },
  \"system\": \"${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}\",
  \"build_type\": \"$<CONFIG>\",
  \"fflags\": ${_j_fflags},
  \"ldflags\": ${_j_ldflags},
  \"openmp\": ${_j_omp},
  \"openmp_flags\": ${_j_ompflags},
  \"programs\": ${_j_built},
  \"excluded\": ${_j_skipped},
  \"configured_utc\": \"${_when}\"
}
")

# ---------------------------------------------------------------------------
# Install: executables, build record and notices.
# ---------------------------------------------------------------------------
include(GNUInstallDirs)
install(TARGETS ${GSLIB_BUILT} RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES "${GSLIB_OUTPUT_DIR}/gslib_build.json"
              "${CMAKE_CURRENT_SOURCE_DIR}/NOTICE"
        DESTINATION "${CMAKE_INSTALL_BINDIR}")
