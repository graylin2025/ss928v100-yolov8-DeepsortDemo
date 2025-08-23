mkdir -p build
cd build
cmake -DCMAKE_TOOLCHAIN_FILE=../toolchains/ss928v100.cmake \
      -DCMAKE_INSTALL_PREFIX=install \
      -DCMAKE_BUILD_TYPE=Release \
      `cat ../options.txt` \
      -DBUILD_opencv_world=OFF ..
make -j8
make install