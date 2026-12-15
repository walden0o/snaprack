# Runs inside CPack after the install tree has been staged and before the
# package is produced (see CPACK_PRE_BUILD_SCRIPTS). The bundled libraries
# (Qt-Color-Widgets, KDSingleApplication) install headers, archives and
# CMake/pkg-config files for developers linking against them, but SnapRack
# links them statically and never needs any of them at runtime, so they are
# dropped here and do not end up in the packages.
file(
  GLOB_RECURSE _staged_paths
  LIST_DIRECTORIES true
  "${CPACK_TEMPORARY_DIRECTORY}/*")
foreach(_path IN LISTS _staged_paths)
  file(RELATIVE_PATH _rel "${CPACK_TEMPORARY_DIRECTORY}" "${_path}")
  if(_rel MATCHES "QtColorWidgets|KDSingleApplication|kdsingleapplication")
    file(REMOVE_RECURSE "${_path}")
  endif()
endforeach()

# Drop the directories that are left empty (include/, lib/cmake/, ...).
file(
  GLOB_RECURSE _staged_dirs
  LIST_DIRECTORIES true
  "${CPACK_TEMPORARY_DIRECTORY}/*")
list(SORT _staged_dirs COMPARE STRING ORDER DESCENDING)
foreach(_dir IN LISTS _staged_dirs)
  if(IS_DIRECTORY "${_dir}")
    file(GLOB _children "${_dir}/*")
    if(NOT _children)
      file(REMOVE_RECURSE "${_dir}")
    endif()
  endif()
endforeach()
