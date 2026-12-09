# dubxgpu.dll: optional GPU part of the DUB decoders (OpenCL, loaded at run time).
# Needs only the OpenCL headers at build time (MSYS2: mingw-w64-ucrt-x86_64-opencl-headers);
# it links against nothing but the C runtime.  Without the headers it is left out and
# the decoders run on the CPU only.
cmake_minimum_required (VERSION 3.16)
if (NOT DEFINED PROJECT_NAME)
  project (dubxgpu C)
endif ()
find_path (DUBXGPU_CL_INCLUDE CL/cl.h)
if (NOT DUBXGPU_CL_INCLUDE)
  message (WARNING "dubxgpu: OpenCL headers not found - GPU decoding is left out of this build")
  return ()
endif ()
set (_k "${CMAKE_CURRENT_BINARY_DIR}/dubxgpu_kernels.h")
add_custom_command (OUTPUT ${_k}
  COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_CURRENT_SOURCE_DIR}/dubxgpu_kernels.cl -DOUT=${_k}
          -P ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/dubxgpu_kernels.cl ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake)
add_library (dubxgpu SHARED dubxgpu.c ${_k})
target_include_directories (dubxgpu PRIVATE ${DUBXGPU_CL_INCLUDE} ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties (dubxgpu PROPERTIES PREFIX "" C_STANDARD 99)
if (WIN32)
  # next to jt9.exe and dubwide.exe in the build tree, so that tests find it; static C runtime parts
  set_target_properties (dubxgpu PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
  target_link_options (dubxgpu PRIVATE -static-libgcc)
else ()
  set_target_properties (dubxgpu PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
  target_link_libraries (dubxgpu PRIVATE ${CMAKE_DL_LIBS} pthread)
endif ()
if (DEFINED CMAKE_INSTALL_BINDIR)
  install (TARGETS dubxgpu
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT runtime
    LIBRARY DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT runtime)
endif ()
