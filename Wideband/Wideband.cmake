# DUB wideband mode (dub39): I/Q receiver and decoder processes.
# Included from the top-level CMakeLists.txt after the wsjtx target is defined:
#   include (Wideband/Wideband.cmake)

set (dubx_wideband_CXXSRCS
  Wideband/WidebandSegments.cpp
  Wideband/WidebandIqSource.cpp
  Wideband/WidebandDecoder.cpp
  Wideband/WidebandMode.cpp Wideband/WidebandPanel.cpp widgets/mainwindow_wideband.cpp
  )
target_sources (wsjtx PRIVATE ${dubx_wideband_CXXSRCS})
target_compile_definitions (wsjtx PRIVATE DUBX_WIDEBAND_PORTAUDIO)
target_link_libraries (wsjtx Portaudio::Portaudio Qt5::WebSockets)
add_dependencies (wsjtx dubwide)

# The decoder process: the ordinary DUB decoder on one 12 kHz slice at a time
add_executable (dubwide
  Wideband/dubwide_main.cpp
  lib/dub/wide/dubwide_decode.f90
  ${jt9_VERSION_RESOURCES}
  )
target_include_directories (dubwide PRIVATE ${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/Wideband ${FFTW3_INCLUDE_DIRS})
set_target_properties (dubwide PROPERTIES
  LINKER_LANGUAGE CXX
  Fortran_MODULE_DIRECTORY ${CMAKE_BINARY_DIR}/fortran_modules_dubwide)
wsjt_link_common_fortran (dubwide)
if (WIN32)
  # the DUB decoder needs the stack jt9 has
  set_property (TARGET dubwide APPEND_STRING PROPERTY LINK_FLAGS " -Wl,--stack,16777216")
endif ()
target_link_libraries (dubwide PRIVATE Qt5::Core ${FFTW3_LIBRARIES})
string (FIND "${FFTW3_LIBRARIES}" "threads" _dubwide_fftw_threads)
if (_dubwide_fftw_threads GREATER -1)
  target_compile_definitions (dubwide PRIVATE DUBWIDE_FFTW_THREADS)
endif ()

install (TARGETS dubwide
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT runtime
  BUNDLE DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT runtime
  )
