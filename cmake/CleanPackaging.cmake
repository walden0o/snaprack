# Runs inside CPack after the install tree has been staged and before the
# package is produced (see CPACK_PRE_BUILD_SCRIPTS). The bundled
# Qt-Color-Widgets target installs its headers, archives and CMake/pkg-config
# files for developers linking against it, but SnapRack links it statically
# and never needs any of them at runtime, so they are dropped here and do not
# end up in the packages.
file(
  GLOB_RECURSE _qtcolor_paths
  "${CPACK_TEMPORARY_DIRECTORY}/*QtColorWidgets*")
foreach(_path IN LISTS _qtcolor_paths)
  file(REMOVE_RECURSE "${_path}")
endforeach()
