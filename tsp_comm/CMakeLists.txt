cmake_minimum_required(VERSION 3.15)
project(tsp_comm CXX)

set(CMAKE_BUILD_TYPE Debug)
#set(CMAKE_BUILD_TYPE Release)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_VERBOSE_MAKEFILE ON)

# 默认目标架构为 x64
if(NOT DEFINED TARGET_ARCH)
    set(TARGET_ARCH arm64)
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

# -----------------------------
# 包含python头文件
# -----------------------------
include_directories(${PYTHON_INCLUDE_DIR} ${PYBIND11_INCLUDE_DIR})

# 自定义命令：先用 Nuitka 生成 .so
# 需要安装
# /opt/python3.11-x86_64/bin/python3.11 -m pip install --user nuitka
# /opt/python3.11-x86_64/bin/python3.11 -m pip install --user  requests


##########################################odd_map_config_download compile  begin #####################################################
# 定义生成的 .so 名称
set(MAP_DOWNLOADER_SO ${NUITKA_OUTPUT_DIR}/map_config_file_downloader.cpython-311-x86_64-linux-gnu.so)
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
add_custom_target(map_config_download_generate_nuitka_so ALL
    DEPENDS ${MAP_DOWNLOADER_SO}
)

# 使用 shell 命令直接改名
add_custom_target(rename_map_config_download_nuitka_so ALL
    COMMAND /bin/bash -c "cp ${MAP_DOWNLOADER_SO} ${MAP_DOWNLOADER_SO_RENAMED} || true"
    COMMENT "Renaming Nuitka .so to ARM64 naming"
    DEPENDS map_config_download_generate_nuitka_so
)

# -----------------------------
# 生成odd_blacklist_downloader 程序
# -----------------------------
add_executable(odd_blacklist_downloader 
    odd_blacklist_downloader.cc
    logging.h
    map_config_file_downloader.cc
)
add_dependencies(odd_blacklist_downloader rename_map_config_download_nuitka_so)

#add_dependencies(odd_blacklist_downloader generate_nuitka_so)
target_link_libraries(odd_blacklist_downloader 
    PRIVATE 
    pthread
    minieye_sysinfo
    nnmsg
    glog
    ${PYTHON_LIBRARY}
)

if(TARGET_ARCH STREQUAL "arm64")
    target_compile_options(odd_blacklist_downloader PRIVATE -fPIE)
    set_target_properties(odd_blacklist_downloader PROPERTIES LINK_FLAGS "-pie")
endif()




##########################################log_upload compile begin #####################################################

# 定义生成的 .so 名称
set(LOG_UPLOAD_SO ${NUITKA_OUTPUT_DIR}/log_uploader_impl.cpython-311-x86_64-linux-gnu.so)
set(LOG_UPLOAD_SO_RENAMED ${NUITKA_OUTPUT_DIR}/log_uploader_impl.cpython-311-aarch64-linux-gnu.so)

# 定义一个单线程的 JOB POOL
set_property(GLOBAL PROPERTY JOB_POOLS nuitka_pool=1)
add_custom_command(
    OUTPUT ${LOG_UPLOAD_SO}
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
            #--include-package=psutil
            #--include-package=pytz
            #--include-package-data=pytz=zoneinfo
            #--include-data-dir=${CMAKE_SOURCE_DIR}/sdk-aarch64-linux-gnu/site-packages/pytz/zoneinfo=zoneinfo
            --include-data-files=${CMAKE_SOURCE_DIR}/sdk-aarch64-linux-gnu/site-packages/certifi/cacert.pem=certifi/cacert.pem
            #--plugin-enable=pylint-warnings
            --follow-import-to=tsp_api_client
            --follow-import-to=glog_bridge
            #--follow-import-to=pytz
            --nofollow-import-to=numpy
            #--experimental=python-threads
            ${CMAKE_SOURCE_DIR}/log_uploader_impl.py
    DEPENDS
        ${CMAKE_SOURCE_DIR}/log_uploader_impl.py
        ${CMAKE_SOURCE_DIR}/tsp_api_client.py
    JOB_POOL nuitka_pool
    COMMENT "Generating Python shared object with Nuitka..."
)
add_custom_target(generate_nuitka_log_upload_so ALL
    DEPENDS ${LOG_UPLOAD_SO}
)

# 使用 shell 命令直接改名
add_custom_target(rename_nuitka_log_upload_so ALL
    COMMAND /bin/bash -c "cp ${LOG_UPLOAD_SO} ${LOG_UPLOAD_SO_RENAMED} || true"
    COMMENT "Renaming Nuitka .so to ARM64 naming"
    DEPENDS generate_nuitka_log_upload_so
)


# -----------------------------
# RTI Connext DDS IDL 生成
# -----------------------------
set(NDDSHOME $ENV{NDDSHOME})
if(NOT NDDSHOME)
    message(FATAL_ERROR "Please set NDDSHOME environment variable")
endif()

#list(APPEND CMAKE_MODULE_PATH "${NDDSHOME}/resource/cmake")
#find_package(RTIConnextDDS REQUIRED COMPONENTS core)


set(DDS_LIB_DIR ${NDDSHOME}/lib/armv8Linux4gcc7.3.0)
set(GENERATED_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${GENERATED_DIR})
#set(IDL_FILES ${CMAKE_CURRENT_SOURCE_DIR}/idl/log_upload.idl)
# 自动搜索 idl 目录下的所有 .idl 文件
file(GLOB IDL_FILES "${CMAKE_CURRENT_SOURCE_DIR}/idl/*.idl")
# 必须检查，否则无文件时会导致生成命令失败
if(IDL_FILES STREQUAL "")
    message(FATAL_ERROR "No IDL files found in ${CMAKE_CURRENT_SOURCE_DIR}/idl")
endif()

message(STATUS "Found IDL files: ${IDL_FILES}")


# -------------------------------
# 根据 IDL 文件自动生成 GENERATED_SRC
# -------------------------------
set(GENERATED_SRC "")
foreach(idl ${IDL_FILES})
    # 提取文件名不带路径与扩展名，例如 "log_upload"
    get_filename_component(idl_name ${idl} NAME_WE)

    # 对 RTI Connext DDS，每个 IDL 会生成以下四个文件：
    #   <name>.cxx
    #   <name>.hpp
    #   <name>Plugin.cxx
    #   <name>Plugin.hpp

    list(APPEND GENERATED_SRC
        "${GENERATED_DIR}/${idl_name}.cxx"
        "${GENERATED_DIR}/${idl_name}.hpp"
        "${GENERATED_DIR}/${idl_name}Plugin.cxx"
        "${GENERATED_DIR}/${idl_name}Plugin.hpp"
    )
endforeach()

message(STATUS "Auto-generated GENERATED_SRC = ${GENERATED_SRC}")

add_custom_command(
    OUTPUT ${GENERATED_SRC}
    COMMAND rtiddsgen -language C++11 -replace -d ${GENERATED_DIR} ${IDL_FILES}
    DEPENDS ${IDL_FILES}
    VERBATIM
    USES_TERMINAL
)

add_library(dds_generated OBJECT ${GENERATED_SRC})

# 必须定义宏，否则 osapi_socket.h 会报 "Need to port"
# 必须定义 architecture，否则 osapi_socket.h 报 "Need to port"
add_compile_definitions(
    RTI_UNIX
    RTI_LINUX
    RTI_64BIT
    RTI_CPP2_API
    RTI_GCC4
)


# Include
include_directories(
    ${NDDSHOME}/include
    ${NDDSHOME}/include/ndds
    ${NDDSHOME}/include/ndds/hpp
    ${GENERATED_DIR}  # 你的 IDL 生成代码目录
)


# Link
link_directories(${DDS_LIB_DIR})


# -----------------------------
# 编译 log_upload.cc + DDS 生成代码
# -----------------------------
# 生成  log_uploader 程序
# -----------------------------
# -----------------------------
add_executable(log_uploader
    log_upload.cc
    log_upload_dds_subscriber_manager.cc
    log_upload_manager.cc
    ${IDL_GENERATED_SRC}
)

add_dependencies(log_uploader
    dds_generated
    rename_nuitka_log_upload_so
)

target_link_libraries(log_uploader
    PRIVATE
     $<TARGET_OBJECTS:dds_generated>
    ${DDS_LIB_DIR}/libnddscpp2.so
    ${DDS_LIB_DIR}/libnddsc.so
    ${DDS_LIB_DIR}/libnddscore.so
    ${DDS_LIB_DIR}/libnddsmetp.so
    ${DDS_LIB_DIR}/libnddstransporttcp.so
    ${DDS_LIB_DIR}/librtimonitoring.so
    TboxCtrl
    minieye_sysinfo
    nnmsg
    pthread
    glog
    ${PYTHON_LIBRARY}
)

target_compile_options(log_uploader PRIVATE -Wno-attributes -fpermissive )
if(TARGET_ARCH STREQUAL "arm64")
    target_compile_options(log_uploader PRIVATE -fPIE)
    set_target_properties(log_uploader PROPERTIES LINK_FLAGS "-pie")
endif()

############################################calibration_param_upload_download#################################################################
# 定义生成的 .so 名称
set(CALLIBRATION_PARAMETER_SO ${NUITKA_OUTPUT_DIR}/tsp_client_callibration_api.cpython-311-x86_64-linux-gnu.so)
set(CALLIBRATION_PARAMETER_SO_RENAMED ${NUITKA_OUTPUT_DIR}/tsp_client_callibration_api.cpython-311-aarch64-linux-gnu.so)

# 定义一个单线程的 JOB POOL
set_property(GLOBAL PROPERTY JOB_POOLS nuitka_pool=1)
add_custom_command(
    OUTPUT ${CALLIBRATION_PARAMETER_SO}
    COMMAND ${HOST_PYTHON} -m nuitka
            --module
            --output-dir=${NUITKA_OUTPUT_DIR}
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
            --follow-import-to=glog_bridge
            --nofollow-import-to=numpy
            ${CMAKE_SOURCE_DIR}/tsp_client_callibration_api.py
    JOB_POOL nuitka_pool
    COMMENT "Generating Python shared object with Nuitka..."
)
add_custom_target(callibration_parameter_upload_download_generate_nuitka_so ALL
    DEPENDS ${CALLIBRATION_PARAMETER_SO}
)

# 使用 shell 命令直接改名
add_custom_target(rename_callibration_parameter_upload_download_generate_nuitka_so ALL
    COMMAND /bin/bash -c "cp ${CALLIBRATION_PARAMETER_SO} ${CALLIBRATION_PARAMETER_SO_RENAMED} || true"
    COMMENT "Renaming Nuitka .so to ARM64 naming"
    DEPENDS callibration_parameter_upload_download_generate_nuitka_so
)

add_library(callibration_parameter_upload_download
    SHARED
    calibration_param_upload_download_interface.cc
    calibration_param_upload_download.cc
)

add_dependencies(callibration_parameter_upload_download
    rename_callibration_parameter_upload_download_generate_nuitka_so
)

target_link_libraries(callibration_parameter_upload_download
    PRIVATE
    minieye_sysinfo
    nnmsg
    pthread
    glog
    ${PYTHON_LIBRARY}
)

add_executable(callibration_para_test
    callibration_para_test.cc
)
add_dependencies(callibration_para_test
    callibration_parameter_upload_download
)
target_link_libraries(callibration_para_test
    PRIVATE
    callibration_parameter_upload_download
    minieye_sysinfo
    nnmsg
    pthread
    glog
    ${PYTHON_LIBRARY}
)

############################################pub_test#################################################################
add_executable(pub_test
    pub_test.cc
    ${IDL_GENERATED_SRC}
)

add_dependencies(pub_test
    dds_generated
)

target_link_libraries(pub_test
    PRIVATE
     $<TARGET_OBJECTS:dds_generated>
    ${DDS_LIB_DIR}/libnddscpp2.so
    ${DDS_LIB_DIR}/libnddsc.so
    ${DDS_LIB_DIR}/libnddscore.so
    ${DDS_LIB_DIR}/libnddsmetp.so
    ${DDS_LIB_DIR}/libnddstransporttcp.so
    ${DDS_LIB_DIR}/librtimonitoring.so
    TboxCtrl
    minieye_sysinfo
    nnmsg
    pthread
    glog
    ${PYTHON_LIBRARY}
)

target_compile_options(log_uploader PRIVATE -Wno-attributes -fpermissive )
if(TARGET_ARCH STREQUAL "arm64")
    target_compile_options(log_uploader PRIVATE -fPIE)
    set_target_properties(log_uploader PROPERTIES LINK_FLAGS "-pie")
endif()