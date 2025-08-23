#!/bin/sh


source $HOME/Ascend/ascend-toolkit/latest/x86_64-linux/bin/setenv.bash
atc --model=$1 --framework=5 --output=$1 --soc_version="OPTG" --output_type=FP32 --insert_op_conf=./op.cfg
