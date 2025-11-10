# aarch64 交叉编译工具链
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

# 指定交叉编译器
set(CMAKE_C_COMPILER   /usr/bin/aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER /usr/bin/aarch64-linux-gnu-g++)

# 指定 sysroot（如果有特定 sysroot，可设置）
# set(CMAKE_SYSROOT /path/to/sysroot)

# 查找 Python 的路径
set(PYTHON_INCLUDE_DIR /usr/include/aarch64-linux-gnu/python3.8)
set(PYTHON_LIBRARY     /usr/lib/aarch64-linux-gnu/libpython3.8.so)
