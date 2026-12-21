# Generates version.h from the version in AppxManifest.xml, for the exe's version info.
set(NEWPILOT_MANIFEST "${CMAKE_CURRENT_LIST_DIR}/AppxManifest.xml")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${NEWPILOT_MANIFEST}")
file(READ "${NEWPILOT_MANIFEST}" NEWPILOT_MANIFEST_TEXT)
if (NOT NEWPILOT_MANIFEST_TEXT MATCHES "<Identity[^>]* Version=\"([0-9]+)\\.([0-9]+)\\.([0-9]+)\\.([0-9]+)\"")
    message(FATAL_ERROR "No version found in ${NEWPILOT_MANIFEST}")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/generated/version.h"
    "#define NP_VERSION_NUMBERS ${CMAKE_MATCH_1},${CMAKE_MATCH_2},${CMAKE_MATCH_3},${CMAKE_MATCH_4}\n"
    "#define NP_VERSION_STRING \"${CMAKE_MATCH_1}.${CMAKE_MATCH_2}.${CMAKE_MATCH_3}.${CMAKE_MATCH_4}\"\n")
