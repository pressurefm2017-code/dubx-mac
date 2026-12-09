# Turns dubxgpu_kernels.cl into dubxgpu_kernels.h (a C string), at build time.
file (READ "${IN}" src)
string (REPLACE "\\" "\\\\" src "${src}")
string (REPLACE "\"" "\\\"" src "${src}")
string (REPLACE "\n" "\\n\"\n\"" src "${src}")
file (WRITE "${OUT}" "/* generated from dubxgpu_kernels.cl */\nstatic const char dubxgpu_kernel_src[] =\n\"${src}\";\n")
