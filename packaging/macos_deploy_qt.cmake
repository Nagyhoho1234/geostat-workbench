# macos_deploy_qt.cmake — run at install time on macOS (cmake/gw_install.cmake).
#
# Makes the installed GeostatWorkbench.app self-contained for Qt, the way
# qt_deploy_runtime_dependencies does on Linux, without macdeployqt: macdeployqt
# copies every non-system library, which would pull Homebrew's GDAL with its
# whole dependency tree (some of it GPL) into the bundle. Here only Qt moves
# into the bundle; GDAL, PROJ, GEOS, libzip, HDF5, GMP and the GNU Fortran
# runtime stay with Homebrew (/opt/homebrew), as the system packages do on
# Linux (docs/dev/macos.md, packaging/README.macos.txt).
#
#   Contents/MacOS/GeostatWorkbench, gwb      rpath @executable_path/../Frameworks
#   Contents/Frameworks/Qt*.framework         the Qt frameworks the executables
#                                             and plugins load (no headers)
#   Contents/PlugIns/<dir>/*.dylib            platforms (cocoa, offscreen), styles,
#                                             imageformats, iconengines
#   Contents/Resources/qt.conf                Plugins = PlugIns
#
# Every Mach-O file that is changed gets a new ad-hoc signature (arm64 does not
# run binaries with a broken signature). The bundle itself is not signed or
# notarized.
#
# Inputs: GW_BUNDLE (absolute path of the installed .app), GW_QT_DIR (Qt prefix),
#         GW_QT_PLUGINS (list of <dir>/<file> under <Qt>/plugins),
#         GW_EXECUTABLES (file names in Contents/MacOS).
cmake_minimum_required(VERSION 3.28)

set(_contents "${GW_BUNDLE}/Contents")
set(_fw "${_contents}/Frameworks")
set(_pi "${_contents}/PlugIns")
file(MAKE_DIRECTORY "${_fw}" "${_pi}" "${_contents}/Resources")

function(_gw_adhoc_sign f)
    execute_process(COMMAND codesign --force --sign - "${f}" RESULT_VARIABLE rc OUTPUT_QUIET ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "[gw] codesign ${f}: ${err}")
    endif()
endfunction()

function(_gw_rpaths f out)
    execute_process(COMMAND otool -l "${f}" OUTPUT_VARIABLE txt)
    string(REGEX MATCHALL "path [^\n]+ \\(offset" m "${txt}")
    set(r "")
    foreach(x IN LISTS m)
        string(REGEX REPLACE "^path (.+) \\(offset$" "\\1" x "${x}")
        list(APPEND r "${x}")
    endforeach()
    set(${out} "${r}" PARENT_SCOPE)
endfunction()

# Qt frameworks a Mach-O file links (install names @rpath/QtX.framework/...).
function(_gw_qt_deps f out)
    execute_process(COMMAND otool -L "${f}" OUTPUT_VARIABLE txt)
    string(REGEX MATCHALL "@rpath/Qt[A-Za-z0-9]+\\.framework" m "${txt}")
    set(r "")
    foreach(x IN LISTS m)
        string(REGEX REPLACE "^@rpath/(Qt[A-Za-z0-9]+)\\.framework$" "\\1" x "${x}")
        list(APPEND r "${x}")
    endforeach()
    list(REMOVE_DUPLICATES r)
    set(${out} "${r}" PARENT_SCOPE)
endfunction()

# ---- plugins ---------------------------------------------------------------------
set(_roots "")
foreach(_e IN LISTS GW_EXECUTABLES)
    list(APPEND _roots "${_contents}/MacOS/${_e}")
endforeach()
foreach(_p IN LISTS GW_QT_PLUGINS)
    set(_src "${GW_QT_DIR}/plugins/${_p}")
    if(NOT EXISTS "${_src}")
        message(WARNING "[gw] Qt plugin ${_p} not found in ${GW_QT_DIR}/plugins")
        continue()
    endif()
    get_filename_component(_d "${_p}" DIRECTORY)
    file(MAKE_DIRECTORY "${_pi}/${_d}")
    file(COPY_FILE "${_src}" "${_pi}/${_p}")
    set(_dst "${_pi}/${_p}")
    # Qt's plugins look for the frameworks in @loader_path/../../lib.
    _gw_rpaths("${_dst}" _rp)
    if(NOT "@loader_path/../../Frameworks" IN_LIST _rp)
        execute_process(COMMAND install_name_tool -add_rpath "@loader_path/../../Frameworks" "${_dst}"
                        RESULT_VARIABLE rc ERROR_VARIABLE err)
        if(NOT rc EQUAL 0)
            message(FATAL_ERROR "[gw] install_name_tool ${_dst}: ${err}")
        endif()
    endif()
    _gw_adhoc_sign("${_dst}")
    list(APPEND _roots "${_dst}")
endforeach()

# ---- frameworks: closure over @rpath/Qt*.framework ----------------------------------
set(_todo "")
foreach(_r IN LISTS _roots)
    _gw_qt_deps("${_r}" _d)
    list(APPEND _todo ${_d})
endforeach()
set(_done "")
while(_todo)
    list(POP_FRONT _todo _m)
    if(_m IN_LIST _done)
        continue()
    endif()
    list(APPEND _done "${_m}")
    set(_src "${GW_QT_DIR}/lib/${_m}.framework")
    if(NOT IS_DIRECTORY "${_src}")
        message(FATAL_ERROR "[gw] ${_m}.framework not found in ${GW_QT_DIR}/lib")
    endif()
    file(REMOVE_RECURSE "${_fw}/${_m}.framework")
    # Symlinks (Versions/Current, the top-level aliases) are copied as links.
    file(COPY "${_src}" DESTINATION "${_fw}"
         PATTERN "Headers" EXCLUDE
         PATTERN "*.prl" EXCLUDE
         PATTERN "*_debug*" EXCLUDE)
    _gw_qt_deps("${_src}/Versions/A/${_m}" _d)
    list(APPEND _todo ${_d})
endwhile()
list(SORT _done)
list(JOIN _done ", " _dl)
message(STATUS "[gw] Qt frameworks in the bundle: ${_dl}")

# ---- executables: the build's Qt directory out of the rpath ------------------------
foreach(_e IN LISTS GW_EXECUTABLES)
    set(_f "${_contents}/MacOS/${_e}")
    _gw_rpaths("${_f}" _rp)
    foreach(_x IN LISTS _rp)
        if(NOT _x STREQUAL "@executable_path/../Frameworks")
            execute_process(COMMAND install_name_tool -delete_rpath "${_x}" "${_f}")
        endif()
    endforeach()
    if(NOT "@executable_path/../Frameworks" IN_LIST _rp)
        execute_process(COMMAND install_name_tool -add_rpath "@executable_path/../Frameworks" "${_f}")
    endif()
    _gw_adhoc_sign("${_f}")
endforeach()

file(WRITE "${_contents}/Resources/qt.conf" "[Paths]\nPlugins = PlugIns\n")
