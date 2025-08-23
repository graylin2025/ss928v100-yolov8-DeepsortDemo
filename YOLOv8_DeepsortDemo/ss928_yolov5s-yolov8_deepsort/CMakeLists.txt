cmake_minimum_required(VERSION 3.5)
PROJECT(ss928_yolov5)

# 包含其他 cmake 配置文件
include(${CMAKE_SOURCE_DIR}/cmake/ss928.cmake)
include(${CMAKE_SOURCE_DIR}/cmake/cmakebase.cmake)
include(${CMAKE_SOURCE_DIR}/cmake/project.cmake)
include(GNUInstallDirs) # 引入标准安装目录变量

# ------------------------------------------------------------------
#                    显示编译信息
# ------------------------------------------------------------------
message(STATUS "============================================================")
message(STATUS "Project Name: ${PROJECT_NAME}")
message(STATUS "CMAKE_CXX_COMPILER: ${CMAKE_CXX_COMPILER}")
message(STATUS "CMAKE_C_COMPILER: ${CMAKE_C_COMPILER}")
message(STATUS "CMAKE_CXX_FLAGS: ${CMAKE_CXX_FLAGS}")
message(STATUS "CMAKE_C_FLAGS: ${CMAKE_C_FLAGS}")
message(STATUS "============================================================")


# ------------------------------------------------------------------
#                    头文件和库目录
# ------------------------------------------------------------------
# 添加头文件搜索路径
set(INCLUDE_DIRS
    ${CMAKE_SOURCE_DIR}/ss928sdk/common/
    ${CMAKE_SOURCE_DIR}/ss928sdk/common/audio/adp
    ${CMAKE_SOURCE_DIR}/ss928sdk/include/
    ${CMAKE_SOURCE_DIR}/ss928sdk/include/npu
    ${CMAKE_SOURCE_DIR}/ss928sdk/include/svp_npu
    ${CMAKE_SOURCE_DIR}/svp/
    ${CMAKE_SOURCE_DIR}/svp/common/
    ${CMAKE_SOURCE_DIR}/svp/npu/include/
    ${CMAKE_SOURCE_DIR}/svp/npu/sample_svp_npu/
    ${CMAKE_SOURCE_DIR}/thridpart/ncnn/include
    ${CMAKE_SOURCE_DIR}/thridpart/eigen3
    ${CMAKE_SOURCE_DIR}/svp/tracker/deepsort/include
    ${CMAKE_SOURCE_DIR}/svp/tracker/inc
)
INCLUDE_DIRECTORIES(${INCLUDE_DIRS})
message(STATUS "Include Directories: ${INCLUDE_DIRS}")

# 添加链接库搜索路径
set(LINK_DIRS
    ${CMAKE_SOURCE_DIR}/ss928sdk/lib/
    ${CMAKE_SOURCE_DIR}/ss928sdk/lib/npu/
    ${CMAKE_SOURCE_DIR}/ss928sdk/lib/svp_npu
    ${CMAKE_SOURCE_DIR}/thridpart/ncnn/lib
)
LINK_DIRECTORIES(${LINK_DIRS})
message(STATUS "Link Directories: ${LINK_DIRS}")

# 包含 libui 的 cmake
include(${CMAKE_SOURCE_DIR}/thridpart/libui/libui.cmake)

# ------------------------------------------------------------------
#                    源文件列表
# ------------------------------------------------------------------
# 使用 file(GLOB ...) 收集源文件，比 aux_source_directory 更明确
file(GLOB SOCSDKCOMMON_SRCS
    "${CMAKE_SOURCE_DIR}/ss928sdk/common/*.c"
    "${CMAKE_SOURCE_DIR}/ss928sdk/common/audio/adp/*.c"
)
file(GLOB SVP_COMMON_SRCS
    "${CMAKE_SOURCE_DIR}/svp/common/*.c"
)

# 将公共库的源文件合并到一个列表
set(COMMON_LIB_SRCS ${SOCSDKCOMMON_SRCS} ${SVP_COMMON_SRCS})
message(STATUS "Common Library Sources: ${COMMON_LIB_SRCS}")

# 主程序源文件
file(GLOB MAIN_APP_SRCS
    "${CMAKE_SOURCE_DIR}/svp/npu/sample_svp_npu/*.c"
    "${CMAKE_SOURCE_DIR}/svp/npu/*.cpp"
    "${CMAKE_SOURCE_DIR}/svp/npu/*.c"
    "${CMAKE_SOURCE_DIR}/svp/tracker/deepsort/src/*.cpp"
    "${CMAKE_SOURCE_DIR}/svp/*.cpp"
    "${CMAKE_SOURCE_DIR}/sample/*.c"
)
message(STATUS "Main App Sources: ${MAIN_APP_SRCS}")


# ------------------------------------------------------------------
#                    编译目标
# ------------------------------------------------------------------
# 1. 添加一个静态库用于存放公共代码
add_library(ss928_common_lib STATIC ${COMMON_LIB_SRCS})
message(STATUS "Target created: ss928_common_lib (STATIC LIBRARY)")

# 2. 添加主程序可执行文件
add_executable(${PROJECT_NAME} ${MAIN_APP_SRCS} ${DIR_LITTLE_SRC})
message(STATUS "Target created: ${PROJECT_NAME} (EXECUTABLE)")

# 3. 链接所有需要的库
target_link_libraries(${PROJECT_NAME}
    PRIVATE
    ss928_common_lib
    ${SOC_LIBS}
    ${SYSTEM_LINK_LIB}
    libncnn.a
    lvgl
)
message(STATUS "Linking libraries to ${PROJECT_NAME}: ss928_common_lib; ${SOC_LIBS}; ${SYSTEM_LINK_LIB}; libncnn.a; lvgl")


# ==================================================================
#                    安装规则 (替代 add_custom_command)
# ==================================================================
# 设置安装目标根目录，所有文件都将安装到 output/${PROJECT_NAME}/install 目录下
set(CMAKE_INSTALL_PREFIX "${CMAKE_SOURCE_DIR}/output/${PROJECT_NAME}/install")

# 1. 安装可执行文件到 bin 目录
install(TARGETS ${PROJECT_NAME}
    RUNTIME DESTINATION "bin"
)

# 2. 安装所有需要的 .so 库文件到 lib 目录
install(DIRECTORY ${CMAKE_SOURCE_DIR}/ss928sdk/lib/
    DESTINATION "lib"
)
install(DIRECTORY ${CMAKE_SOURCE_DIR}/thridpart/ncnn/lib/
    DESTINATION "lib"
)

# 3. 安装模型、脚本和其他资源文件到 bin 目录，方便执行
install(FILES
    ${CMAKE_SOURCE_DIR}/doc/atc/yolov8n.om
    ${CMAKE_SOURCE_DIR}/doc/atc/feature.om
    ${CMAKE_SOURCE_DIR}/doc/rundemo.sh
    DESTINATION "bin"
)

# 4. 安装视频源文件
install(FILES
    ${CMAKE_SOURCE_DIR}/doc/source_file/3840x2160_8bit.h264
    DESTINATION "bin/source_file"
)

message(STATUS "Install path set to: ${CMAKE_INSTALL_PREFIX}")
message(STATUS "Run 'make install' to deploy files.")
message(STATUS "============================================================")

