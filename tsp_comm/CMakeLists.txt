cmake_minimum_required(VERSION 3.15)
project(tsp_comm CXX)

set(CMAKE_BUILD_TYPE Debug)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(CMAKE_VERBOSE_MAKEFILE ON)

# 默认目标架构为 x64
if(NOT DEFINED TARGET_ARCH)
    set(TARGET_ARCH x64)
endif()
message(STATUS "Target architecture: ${TARGET_ARCH}")

# 必须先执行 source ../J6M_SDK/D4L_build_202509252140_9581b48d/make/env.sh
set(ME_SDK $ENV{SDKDIR})
message("ME_SDK : ${ME_SDK}")

# -----------------------------
# 交叉编译工具链（仅 ARM64）
# -----------------------------
if(TARGET_ARCH STREQUAL "arm64")
    if(NOT DEFINED ME_SDK)
        message(FATAL_ERROR "Please set -DME_SDK=/path/to/J6M_SDK when building for ARM64")
    endif()

    include(${ME_SDK}/make/toolchain.cmake)

    set(CMAKE_SYSTEM_NAME Linux)
    set(CMAKE_SYSTEM_PROCESSOR aarch64)
    set(CMAKE_C_COMPILER ${TOOLCHAIN_PATH}/aarch64-none-linux-gnu-gcc)
    set(CMAKE_CXX_COMPILER ${TOOLCHAIN_PATH}/aarch64-none-linux-gnu-g++)
    set(CMAKE_SYSROOT ${SYSROOT})
    set(CMAKE_FIND_ROOT_PATH ${SYSROOT})

    # SDK 内 include/link 目录
    include_directories(${SYSROOT_HOBOT_SDK_INCLUDE_DIR} ${SYSROOT_MINIEYE_SDK_INCLUDE_DIR} ${MINIEYE_SDK_INCLUDE_DIR})
    link_directories(${SYSROOT_HOBOT_SDK_LIBRARY} ${SYSROOT_MINIEYE_SDK_LIBRARY} ${MINIEYE_SDK_LIBRARY})
endif()


# --------------------------------------------
# 1. 生成 IDL 文件对应的代码
# --------------------------------------------
#set(IDL_FILE ${CMAKE_CURRENT_SOURCE_DIR}/idl/MapConfig.idl)
#set(GENERATED_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
#set(NDDSHOME $ENV{NDDSHOME})

# 添加头文件搜索路径
#include_directories(
#    ${NDDSHOME}/include/
#    ${NDDSHOME}/include/ndds
#    ${NDDSHOME}/include//ndds/hpp
#    ${NDDSHOME}/include/ndds/core
#    ${NDDSHOME}/include/ndds/core/ddsc
#    ${NDDSHOME}/include/ndds/core/ddscxx
#)

# 调用 rtiddsgen 工具生成 C++11 接口
#add_custom_command(
#    OUTPUT ${GENERATED_DIR}/MapConfig.cxx ${GENERATED_DIR}/MapConfig.hpp
#    COMMAND ${NDDSHOME}/bin/rtiddsgen
#        -language C++11
#        -namespace
#        -d ${GENERATED_DIR}
#        ${IDL_FILE}
#    DEPENDS ${IDL_FILE}
#    COMMENT "Running rtiddsgen on ${IDL_FILE}"
#)

# --------------------------------------------
# 2. 包含生成的代码目录
# --------------------------------------------
#include_directories(${GENERATED_DIR})



# -----------------------------
# 查找 Python
# -----------------------------
if(TARGET_ARCH STREQUAL "x64")
    find_package(Python3 COMPONENTS Development REQUIRED)
    set(PYTHON_INCLUDE_DIR ${Python3_INCLUDE_DIRS})
    set(PYTHON_LIBRARY ${Python3_LIBRARIES})
elseif(TARGET_ARCH STREQUAL "arm64")
    set(PYTHON_INCLUDE_DIR ${CMAKE_SOURCE_DIR}/sdk-aarch64-linux-gnu/include/python3.11)
    set(PYTHON_LIBRARY ${CMAKE_SOURCE_DIR}/sdk-aarch64-linux-gnu/lib/libpython3.11.so.1.0)
endif()
message(STATUS "Python include: ${PYTHON_INCLUDE_DIR}")
message(STATUS "Python lib: ${PYTHON_LIBRARY}")

# -----------------------------
# 查找 pybind11
# -----------------------------
if(TARGET_ARCH STREQUAL "arm64")
    set(PYBIND11_INCLUDE_DIR ${CMAKE_SOURCE_DIR}/sdk-aarch64-linux-gnu/include/pybind11/pybind11/include)
else()
    find_path(PYBIND11_INCLUDE_DIR pybind11/pybind11.h)
endif()
if(NOT PYBIND11_INCLUDE_DIR)
    message(FATAL_ERROR "Please set PYBIND11_INCLUDE_DIR to your pybind11 include path")
endif()
message(STATUS "Pybind11 include: ${PYBIND11_INCLUDE_DIR}")


set(HOST_PYTHON /opt/python3.11-x86_64/bin/python3.11)
# -----------------------------
# Nuitka 生成的 Python .so
# -----------------------------
set(NUITKA_OUTPUT_DIR ${CMAKE_BINARY_DIR}/nuitka_so)
file(MAKE_DIRECTORY ${NUITKA_OUTPUT_DIR})


# 定义生成的 .so 名称
set(MAP_DOWNLOADER_SO ${NUITKA_OUTPUT_DIR}/map_config_file_downloader.*.so)
set(MAP_DOWNLOADER_SO_RENAMED ${NUITKA_OUTPUT_DIR}/map_config_file_downloader.cpython-311-aarch64-linux-gnu.so)


# 自定义命令：先用 Nuitka 生成 .so
# 需要安装
# /opt/python3.11-x86_64/bin/python3.11 -m pip install --user nuitka
# /opt/python3.11-x86_64/bin/python3.11 -m pip install --user  requests

# 定义生成的 .so 名称
set(MAP_DOWNLOADER_SO ${NUITKA_OUTPUT_DIR}/map_config_file_downloader.*.so)
set(MAP_DOWNLOADER_SO_RENAMED ${NUITKA_OUTPUT_DIR}/map_config_file_downloader.cpython-311-aarch64-linux-gnu.so)

# 定义一个单线程的 JOB POOL
set_property(GLOBAL PROPERTY JOB_POOLS nuitka_pool=1)
add_custom_command(
    OUTPUT ${MAP_DOWNLOADER_SO}
    COMMAND ${HOST_PYTHON} -m nuitka
            --module
            --output-dir=${NUITKA_OUTPUT_DIR}
            --include-module=tsp_api_client
            --include-package=requests
            --include-package=urllib3
            --include-package=certifi
            --include-package=idna
            --include-package=charset_normalizer
            --include-package=json
            --include-package=http
            --include-package=http.client
            --include-package=ssl
            --include-package=encodings
            --include-package=email
            --include-package=email.mime
            --include-package=socket
            #--include-data-file=${CMAKE_SOURCE_DIR}/sdk-aarch64-linux-gnu/site-packages/certifi/cacert.pem=certifi/cacert.pem
            --follow-import-to=tsp_api_client
            --follow-import-to=glog_bridge
            --nofollow-import-to=numpy
            ${CMAKE_SOURCE_DIR}/map_config_file_downloader.py
    DEPENDS
        ${CMAKE_SOURCE_DIR}/map_config_file_downloader.py
        ${CMAKE_SOURCE_DIR}/tsp_api_client.py
    JOB_POOL nuitka_pool
    COMMENT "Generating Python shared object with Nuitka..."
)
add_custom_target(generate_nuitka_so ALL
    DEPENDS ${MAP_DOWNLOADER_SO}
)

# 使用 shell 命令直接改名
add_custom_target(rename_nuitka_so ALL
    COMMAND /bin/bash -c "cp ${NUITKA_OUTPUT_DIR}/map_config_file_downloader.*.so ${MAP_DOWNLOADER_SO_RENAMED} || true"
    COMMENT "Renaming Nuitka .so to ARM64 naming"
    DEPENDS generate_nuitka_so
)

# -----------------------------
# 动态库
# -----------------------------
include_directories(${PYTHON_INCLUDE_DIR} ${PYBIND11_INCLUDE_DIR})
add_library(map_config_downloader 
    SHARED 
    map_config_file_downloader.cc 
)
add_dependencies(map_config_downloader rename_nuitka_so)
target_link_libraries(map_config_downloader
    PRIVATE
    #${NDDSHOME}/lib/armv8Linux4gcc7.3.0/libnddscpp2.so
    #${NDDSHOME}/lib/armv8Linux4gcc7.3.0/libnddsc.so
    #${NDDSHOME}/lib/armv8Linux4gcc7.3.0/libnddscore.so
    #${NDDSHOME}/lib/armv8Linux4gcc7.3.0/libnddsmetp.so
    #${NDDSHOME}/lib/armv8Linux4gcc7.3.0/libnddstransporttcp.so
    #${NDDSHOME}/lib/armv8Linux4gcc7.3.0/librtimonitoring.so
    pthread
    minieye_sysinfo
    nnmsg
    ${PYTHON_LIBRARY}
)
target_compile_options(map_config_downloader PRIVATE -Wno-attributes)

# 设置 RPATH
set_target_properties(map_config_downloader PROPERTIES
    INSTALL_RPATH "$ORIGIN"
    BUILD_WITH_INSTALL_RPATH TRUE
)

# -----------------------------
# 测试程序
# -----------------------------
add_executable(odd_blacklist_downloader 
    odd_blacklist_downloader.cc
    logging.h
    #map_config_file_downloader.cc
)
#add_dependencies(odd_blacklist_downloader generate_nuitka_so)
target_link_libraries(odd_blacklist_downloader 
    PRIVATE 
    pthread
    minieye_sysinfo
    nnmsg
    glog
    map_config_downloader
    ${PYTHON_LIBRARY}
)

if(TARGET_ARCH STREQUAL "arm64")
    target_compile_options(odd_blacklist_downloader PRIVATE -fPIE)
    set_target_properties(odd_blacklist_downloader PROPERTIES LINK_FLAGS "-pie")
endif()









# -----------------------------
# RTI Connext DDS IDL 生成
# -----------------------------
set(NDDSHOME $ENV{NDDSHOME})
if(NOT NDDSHOME)
    message(FATAL_ERROR "Please set NDDSHOME environment variable")
endif()

set(DDS_LIB_DIR ${NDDSHOME}/lib/armv8Linux4gcc7.3.0)
set(IDL_FILE ${CMAKE_CURRENT_SOURCE_DIR}/idl/log_upload.idl)
set(GENERATED_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${GENERATED_DIR})

# 自定义 target，调用 rtiddsgen 生成代码
add_custom_target(generate_dds_code ALL
    COMMAND ${NDDSHOME}/bin/rtiddsgen
            -language C++11
            #-replace
            #-example armv8Linux4gcc7.3.0
            -d ${GENERATED_DIR}
            ${IDL_FILE}
    DEPENDS ${IDL_FILE}
    COMMENT "Running rtiddsgen on ${IDL_FILE}"
)

file(GLOB IDL_GENERATED_SRC
    "${GENERATED_DIR}/*.cxx"
    "${GENERATED_DIR}/*.h"
)





# 必须定义宏，否则 osapi_socket.h 会报 "Need to port"
# 必须定义 architecture，否则 osapi_socket.h 报 "Need to port"
add_compile_definitions(
    RTI_UNIX
    RTI_LINUX
    RTI_64BIT
)


# Include
include_directories(
    ${NDDSHOME}/include/ndds/hpp
    ${NDDSHOME}/include/ndds
    ${NDDSHOME}/include
    ${NDDSHOME}/include/ndds/core
    ${NDDSHOME}/include/rti
    ${NDDSHOME}/include/dds
    ${GENERATED_DIR}  # 你的 IDL 生成代码目录
)

# Link
link_directories(${DDS_LIB_DIR})


# -----------------------------
# 编译 log_upload.cc + DDS 生成代码
# -----------------------------
add_executable(log_uploader
    log_upload.cc
    ${IDL_GENERATED_SRC}
)
add_dependencies(log_uploader
    generate_dds_code
)
target_compile_options(log_uploader PRIVATE ${RTI_TARGET_COMPILE_OPTS})
target_compile_definitions(log_uploader PRIVATE ${RTI_COMPILE_DEFINES})
target_link_libraries(log_uploader
    PRIVATE
    ${DDS_LIB_DIR}/libnddscpp2.so
    ${DDS_LIB_DIR}/libnddsc.so
    ${DDS_LIB_DIR}/libnddscore.so
    ${DDS_LIB_DIR}/libnddsc.so
    ${DDS_LIB_DIR}/libnddsmetp.so
    ${DDS_LIB_DIR}/libnddstransporttcp.so
    ${DDS_LIB_DIR}/librtimonitoring.so
    pthread
    glog
)



target_compile_options(log_uploader PRIVATE -Wno-attributes)
if(TARGET_ARCH STREQUAL "arm64")
    target_compile_options(log_uploader PRIVATE -fPIE)
    set_target_properties(log_uploader PROPERTIES LINK_FLAGS "-pie")
endif()
