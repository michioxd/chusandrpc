build:
    cmake -S . -B build -A Win32 -DSTATIC_MSVC_RUNTIME=ON
    cmake --build build --config Release