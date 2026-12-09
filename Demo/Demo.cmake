# DUBX demo mode: a synthetic band for every mode instead of the radio.
# Included from the top-level CMakeLists.txt after the wsjtx target is defined:
#   include (Demo/Demo.cmake)
# The renderers it calls (demo_slot_render, demo_jtty_render) are in
# lib/streaming_encode.f90, part of the common Fortran library.

set (dubx_demo_CXXSRCS
  Demo/DemoSignalGenerator.cpp
  Demo/DemoTraffic.cpp
  Demo/DemoIqSynth.cpp
  Demo/DemoController.cpp
  Audio/DemoAudioInput.cpp
  Audio/DemoSwitchAudioInput.cpp
  Audio/DemoNullOutput.cpp
  widgets/mainwindow_demo.cpp
  )
target_sources (wsjtx PRIVATE ${dubx_demo_CXXSRCS})
