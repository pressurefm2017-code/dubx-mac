add_executable (wsjtx-launch-user WIN32 launch-user.c)
target_link_libraries (wsjtx-launch-user PRIVATE ole32 oleaut32 uuid shell32)
set_target_properties (wsjtx-launch-user PROPERTIES OUTPUT_NAME dubx-launch-user)

file (GENERATE
  OUTPUT "${PROJECT_BINARY_DIR}/NSIS-launcher-$<CONFIG>.cmake"
  CONTENT "set(WSJTX_NSIS_LAUNCHER \"$<TARGET_FILE:wsjtx-launch-user>\")\n")
