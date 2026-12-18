# Set a default build type if none was specified
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  message(STATUS "Setting build type to 'RelWithDebInfo' as none was specified.")
  set(CMAKE_BUILD_TYPE
      RelWithDebInfo
      CACHE STRING "Choose the type of build." FORCE)
  # Set the possible values of build type for cmake-gui, ccmake
  set_property(
    CACHE CMAKE_BUILD_TYPE
    PROPERTY STRINGS
             "Debug"
             "Release"
             "MinSizeRel"
             "RelWithDebInfo")
endif()

# Generate compile_commands.json to make it easier to work with clang based tools
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(ENABLE_IPO "Enable Interprocedural Optimization, aka Link Time Optimization (LTO)" ON)

if(ENABLE_IPO)
  include(CheckIPOSupported)
  check_ipo_supported(
    RESULT
    result
    OUTPUT
    output)
  if(result)
    # Optimized configurations only: Debug stays fast to build and debuggable.
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_MINSIZEREL TRUE)
  else()
    message(WARNING "IPO is not supported, building without LTO: ${output}")
  endif()
endif()

# Size first: a screenshot tool spends its life idle, and the package is
# downloaded by users. Optimize Release for size, let the linker drop unused
# code, and strip the executable at link time (ELF; kept separate from LTO
# because some linkers dislike LTO together with -s).
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  add_compile_options(
    $<$<CONFIG:Release>:-Os>
    $<$<CONFIG:Release>:-ffunction-sections>
    $<$<CONFIG:Release>:-fdata-sections>
    $<$<CONFIG:MinSizeRel>:-ffunction-sections>
    $<$<CONFIG:MinSizeRel>:-fdata-sections>)
  if(APPLE)
    add_link_options($<$<CONFIG:Release>:-Wl,-dead_strip>
                     $<$<CONFIG:MinSizeRel>:-Wl,-dead_strip>)
  elseif(UNIX)
    add_link_options($<$<CONFIG:Release>:-Wl,--gc-sections>
                     $<$<CONFIG:Release>:-Wl,-s>
                     $<$<CONFIG:MinSizeRel>:-Wl,--gc-sections>
                     $<$<CONFIG:MinSizeRel>:-Wl,-s>)
  endif()
elseif(MSVC)
  # /O1 optimizes for size, /Gy + /Gw + /OPT:ICF let the linker fold and
  # discard unused code and data.
  add_compile_options($<$<CONFIG:Release>:/O1>
                      $<$<CONFIG:Release>:/Gy>
                      $<$<CONFIG:Release>:/Gw>)
  add_link_options($<$<CONFIG:Release>:/OPT:REF>
                   $<$<CONFIG:Release>:/OPT:ICF>)
endif()
