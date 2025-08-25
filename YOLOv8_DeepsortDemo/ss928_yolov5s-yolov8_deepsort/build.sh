#!/bin/sh

# 脚本出错时立即退出
set -e

# 创建 build 目录（如果不存在）
echo "---- Creating build directory ----"
mkdir -p build/

# 进入 build 目录
cd build/

# 运行 cmake 配置项目
echo "---- Running CMake ----"
cmake ..

# 使用 8 个核心进行编译
echo "---- Building project (make -j8) ----"
make -j8

# 执行安装步骤
echo "---- Installing project (make install) ----"
make install

# 返回上一级目录
#popd
cd ..

echo "---- Build and install complete! ----"
echo "You can find the output files in the 'output/ss928_yolov5/install' directory."

