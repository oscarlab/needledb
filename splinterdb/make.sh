#!/bin/bash

make clean
make CC="gcc -Wno-error=attributes" LD=gcc AR=gcc-ar BUILD_MODE=release


#make run-tests
#sudo make install


